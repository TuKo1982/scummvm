/* ScummVM - Graphic Adventure Engine
 *
 * ScummVM is the legal property of its developers, whose names
 * are too numerous to list here. Please refer to the COPYRIGHT
 * file distributed with this source distribution.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

// AmigaOS 3.x (68k) version of the AmigaOS filesystem node: dos.library V37+
// (Lock/Examine/ExNext) instead of the OS4 ExamineObject/ExamineDir API.

#if defined(AMIGAOS3)

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "backends/fs/amigaos/amigaos-fs.h"
#include "backends/fs/amigaos/amigaos3-stream.h"
#include "backends/fs/stdiostream.h"
#include "common/debug.h"
#include "common/util.h"

#ifndef MAXPATHLEN
#define MAXPATHLEN 1024
#endif

static const char *lastPathComponent(const Common::String &str) {
	int pathOffset = str.size();

	if (pathOffset <= 0)
		return "";

	const char *p = str.c_str();

	while (pathOffset > 0 && (p[pathOffset - 1] == '/' || p[pathOffset - 1] == ':'))
		pathOffset--;
	while (pathOffset > 0 && (p[pathOffset - 1] != '/' && p[pathOffset - 1] != ':'))
		pathOffset--;
	return p + pathOffset;
}

// Examines a lock: returns false if Examine() failed.
static bool examineLock(BPTR lock, bool &isDir, uint32 &prot) {
	struct FileInfoBlock *fib = (struct FileInfoBlock *)AllocDosObject(DOS_FIB, NULL);
	if (!fib)
		return false;

	bool ok = false;
	if (Examine(lock, fib) != DOSFALSE) {
		// ST_SOFTLINK (3) and ST_LINKDIR (4) are positive too
		isDir = fib->fib_DirEntryType > 0;
		prot = fib->fib_Protection;
		ok = true;
	}

	FreeDosObject(DOS_FIB, fib);
	return ok;
}

static void addTrailingSlash(Common::String &path) {
	if (!path.empty() && path.lastChar() != '/' && path.lastChar() != ':')
		path += '/';
}

AmigaOSFilesystemNode::AmigaOSFilesystemNode() {
	_sDisplayName = "Available HDDs/Partitions";
	_bIsValid = true;
	_bIsDirectory = true;
	_sPath = "";
	_pFileLock = 0;
	// Protection is ignored for the root volume
	_nProt = 0;
}

AmigaOSFilesystemNode::AmigaOSFilesystemNode(const Common::String &p) {
	_sPath = p;
	_sDisplayName = ::lastPathComponent(_sPath);
	_pFileLock = 0;
	_bIsDirectory = false;
	_bIsValid = false;
	_nProt = 0;

	if (p.empty())
		return;

	BPTR lock = Lock((CONST_STRPTR)_sPath.c_str(), SHARED_LOCK);
	if (!lock)
		return;

	bool isDir = false;
	if (examineLock(lock, isDir, _nProt)) {
		if (isDir) {
			_bIsDirectory = true;
			_pFileLock = (BPTR)amigaos3TrackLock((long)lock);
			lock = 0;
			_bIsValid = true;
			addTrailingSlash(_sPath);
		} else {
			_bIsValid = true;
		}
	}

	if (lock)
		UnLock(lock);
}

AmigaOSFilesystemNode::AmigaOSFilesystemNode(BPTR pLock, const char *pDisplayName) {
	_pFileLock = 0;
	_bIsDirectory = false;
	_bIsValid = false;
	_nProt = 0;

	int bufSize = MAXPATHLEN;
	while (true) {
		char *n = new char[bufSize];
		if (NameFromLock(pLock, (STRPTR)n, bufSize) != DOSFALSE) {
			_sPath = n;
			_sDisplayName = pDisplayName ? pDisplayName : (const char *)FilePart((STRPTR)n);
			delete[] n;
			break;
		}

		delete[] n;
		if (IoErr() != ERROR_LINE_TOO_LONG) {
			debug(6, "NameFromLock() failed");
			return;
		}
		bufSize *= 2;
	}

	bool isDir = false;
	if (examineLock(pLock, isDir, _nProt)) {
		if (isDir) {
			_bIsDirectory = true;
			_pFileLock = (BPTR)amigaos3TrackLock((long)DupLock(pLock));
			_bIsValid = _pFileLock != 0;
			addTrailingSlash(_sPath);
		} else {
			_bIsValid = true;
		}
	}
}

// We need the custom copy constructor because of DupLock()
AmigaOSFilesystemNode::AmigaOSFilesystemNode(const AmigaOSFilesystemNode &node)
	: AbstractFSNode() {
	_sDisplayName = node._sDisplayName;
	_bIsValid = node._bIsValid;
	_bIsDirectory = node._bIsDirectory;
	_sPath = node._sPath;
	_pFileLock = node._pFileLock ? (BPTR)amigaos3TrackLock((long)DupLock(node._pFileLock)) : 0;
	_nProt = node._nProt;
}

AmigaOSFilesystemNode::~AmigaOSFilesystemNode() {
	if (_pFileLock)
		amigaos3UnLock((long)_pFileLock);
}

bool AmigaOSFilesystemNode::exists() const {
	if (_sPath.empty())
		return false;

	BPTR lock = Lock((CONST_STRPTR)_sPath.c_str(), SHARED_LOCK);
	if (lock) {
		UnLock(lock);
		return true;
	}

	return false;
}

AbstractFSNode *AmigaOSFilesystemNode::getChild(const Common::String &n) const {
	if (!_bIsDirectory)
		return nullptr;

	Common::String newPath(_sPath);
	addTrailingSlash(newPath);
	newPath += n;

	return new AmigaOSFilesystemNode(newPath);
}

bool AmigaOSFilesystemNode::getChildren(AbstractFSList &myList, ListMode mode, bool hidden) const {
	if (!_bIsValid || !_bIsDirectory)
		return false;

	if (isRootNode()) {
		myList = listVolumes();
		return true;
	}

	struct FileInfoBlock *fib = (struct FileInfoBlock *)AllocDosObject(DOS_FIB, NULL);
	if (!fib)
		return false;

	bool ok = false;
	if (Examine(_pFileLock, fib) != DOSFALSE) {
		while (ExNext(_pFileLock, fib) != DOSFALSE) {
			const bool isDir = fib->fib_DirEntryType > 0;

			if ((!isDir && mode == Common::FSNode::kListDirectoriesOnly) ||
				(isDir && mode == Common::FSNode::kListFilesOnly))
				continue;

			Common::String childPath(_sPath);
			addTrailingSlash(childPath);
			childPath += fib->fib_FileName;

			AmigaOSFilesystemNode *entry = new AmigaOSFilesystemNode();
			entry->_sPath = childPath;
			entry->_sDisplayName = fib->fib_FileName;
			entry->_nProt = fib->fib_Protection;
			entry->_bIsDirectory = isDir;
			entry->_bIsValid = true;
			entry->_pFileLock = 0;

			if (isDir) {
				// directory nodes keep a lock (used for listing and getParent())
				entry->_pFileLock = (BPTR)amigaos3TrackLock((long)Lock((CONST_STRPTR)childPath.c_str(), SHARED_LOCK));
				if (!entry->_pFileLock) {
					delete entry;
					continue;
				}
				addTrailingSlash(entry->_sPath);
			}

			myList.push_back(entry);
		}

		ok = (IoErr() == ERROR_NO_MORE_ENTRIES);
	}

	FreeDosObject(DOS_FIB, fib);
	return ok;
}

AbstractFSNode *AmigaOSFilesystemNode::getParent() const {
	if (isRootNode())
		return new AmigaOSFilesystemNode(*this);

	BPTR pLock = _pFileLock;
	if (!_bIsDirectory) {
		pLock = Lock((CONST_STRPTR)_sPath.c_str(), SHARED_LOCK);
		if (!pLock)
			return new AmigaOSFilesystemNode();
	}

	AmigaOSFilesystemNode *node;

	BPTR parentDir = ParentDir(pLock);
	if (parentDir) {
		node = new AmigaOSFilesystemNode(parentDir);
		UnLock(parentDir);
	} else {
		node = new AmigaOSFilesystemNode();
	}

	if (!_bIsDirectory)
		UnLock(pLock);

	return node;
}

bool AmigaOSFilesystemNode::isReadable() const {
	if (!_bIsValid)
		return false;

	// RWED protection bits are low-active
	return !(_nProt & FIBF_READ) || isRootNode();
}

bool AmigaOSFilesystemNode::isWritable() const {
	if (!_bIsValid)
		return false;

	return !(_nProt & FIBF_WRITE) && !isRootNode();
}

AbstractFSList AmigaOSFilesystemNode::listVolumes() const {
	AbstractFSList myList;

	const uint32 kLockFlags = LDF_READ | LDF_VOLUMES;
	char buffer[MAXPATHLEN];

	struct DosList *dosList = LockDosList(kLockFlags);
	if (!dosList)
		return myList;

	dosList = NextDosEntry(dosList, LDF_VOLUMES);
	while (dosList) {
		if (dosList->dol_Type == DLT_VOLUME && dosList->dol_Name && dosList->dol_Task) {
			// BSTR: length byte followed by the characters
			const unsigned char *bstr = (const unsigned char *)BADDR(dosList->dol_Name);
			int len = bstr[0];
			if (len > MAXPATHLEN - 2)
				len = MAXPATHLEN - 2;
			memcpy(buffer, bstr + 1, len);
			buffer[len] = ':';
			buffer[len + 1] = '\0';

			Common::String volName(buffer, len);

			// Lock() would show a requester for a volume not in a drive: only
			// list the volume, its node is resolved when the user enters it
			AmigaOSFilesystemNode *entry = new AmigaOSFilesystemNode();
			entry->_sPath = buffer;
			entry->_sDisplayName = volName;
			entry->_bIsDirectory = true;
			entry->_bIsValid = true;
			entry->_nProt = 0;
			entry->_pFileLock = 0;
			myList.push_back(entry);
		}
		dosList = NextDosEntry(dosList, LDF_VOLUMES);
	}

	UnLockDosList(kLockFlags);

	// the volume nodes need a lock: take them outside of the DosList lock
	for (AbstractFSList::iterator it = myList.begin(); it != myList.end(); ++it) {
		AmigaOSFilesystemNode *entry = (AmigaOSFilesystemNode *)*it;
		entry->_pFileLock = (BPTR)amigaos3TrackLock((long)Lock((CONST_STRPTR)entry->_sPath.c_str(), SHARED_LOCK));
		if (!entry->_pFileLock)
			entry->_bIsValid = false;
	}

	return myList;
}

Common::SeekableReadStream *AmigaOSFilesystemNode::createReadStream() {
	// not libnix stdio: its fseek() drops the buffer (see amigaos3-stream.h)
	return AmigaOS3DosReadStream::makeFromPath(getPath());
}

Common::SeekableWriteStream *AmigaOSFilesystemNode::createWriteStream(bool atomic) {
	return StdioStream::makeFromPath(getPath(), atomic ?
			StdioStream::WriteMode_WriteAtomic : StdioStream::WriteMode_Write);
}

bool AmigaOSFilesystemNode::createDirectory() {
	Common::String createPath = _sPath;
	if (createPath.lastChar() == '/')
		createPath = createPath.substr(0, createPath.size() - 1);

	BPTR dirLock = CreateDir((CONST_STRPTR)createPath.c_str());
	if (dirLock) {
		UnLock(dirLock);
		_bIsValid = true;
		_bIsDirectory = true;
		// a directory node keeps a lock
		if (!_pFileLock)
			_pFileLock = (BPTR)amigaos3TrackLock((long)Lock((CONST_STRPTR)createPath.c_str(), SHARED_LOCK));
		addTrailingSlash(_sPath);
	} else {
		debug(6, "createDirectory(): '%s' could not be created", createPath.c_str());
	}

	return _bIsValid && _bIsDirectory;
}

#endif
