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

#if defined(AMIGAOS3)

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "backends/fs/amigaos/amigaos3-stream.h"

namespace {

enum { kLock = 0, kFile = 1 };

struct DosResource {
	DosResource *next;
	long bptr;
	int kind;
};

DosResource *s_resources = nullptr;
struct SignalSemaphore s_resourceSem;
bool s_resourceSemInit = false;

void lockList() {
	if (!s_resourceSemInit) {
		Forbid();
		if (!s_resourceSemInit) {
			InitSemaphore(&s_resourceSem);
			s_resourceSemInit = true;
		}
		Permit();
	}
	ObtainSemaphore(&s_resourceSem);
}

long track(long bptr, int kind) {
	if (!bptr)
		return 0;
	DosResource *r = (DosResource *)AllocVec(sizeof(DosResource), MEMF_ANY);
	if (!r)
		return bptr;	// still usable, only not freed at exit
	r->bptr = bptr;
	r->kind = kind;
	lockList();
	r->next = s_resources;
	s_resources = r;
	ReleaseSemaphore(&s_resourceSem);
	return bptr;
}

// removes bptr from the list: true if it was there
bool untrack(long bptr, int kind) {
	if (!bptr)
		return false;
	lockList();
	DosResource **pp = &s_resources;
	while (*pp && ((*pp)->bptr != bptr || (*pp)->kind != kind))
		pp = &(*pp)->next;
	DosResource *r = *pp;
	if (r)
		*pp = r->next;
	ReleaseSemaphore(&s_resourceSem);
	if (!r)
		return false;
	FreeVec(r);
	return true;
}

} // End of anonymous namespace

long amigaos3TrackLock(long lock) {
	return track(lock, kLock);
}

void amigaos3UnLock(long lock) {
	if (untrack(lock, kLock))
		UnLock((BPTR)lock);
}

long amigaos3TrackFile(long fh) {
	return track(fh, kFile);
}

void amigaos3Close(long fh) {
	if (untrack(fh, kFile))
		Close((BPTR)fh);
}

void amigaos3FreeDosResources() {
	lockList();
	DosResource *r = s_resources;
	s_resources = nullptr;
	ReleaseSemaphore(&s_resourceSem);
	while (r) {
		DosResource *next = r->next;
		if (r->kind == kLock)
			UnLock((BPTR)r->bptr);
		else
			Close((BPTR)r->bptr);
		FreeVec(r);
		r = next;
	}
}

AmigaOS3DosReadStream *AmigaOS3DosReadStream::makeFromPath(const Common::String &path) {
	BPTR fh = Open((CONST_STRPTR)path.c_str(), MODE_OLDFILE);
	if (!fh)
		return nullptr;

	// size: seek to the end and back (Seek returns the previous position)
	int64 size = -1;
	if (Seek(fh, 0, OFFSET_END) != -1)
		size = Seek(fh, 0, OFFSET_BEGINNING);
	if (size < 0) {
		Close(fh);
		return nullptr;
	}

	AmigaOS3DosReadStream *stream = new AmigaOS3DosReadStream(amigaos3TrackFile((long)fh), size);
	if (!stream->_buffer) {
		delete stream;
		return nullptr;
	}
	return stream;
}

AmigaOS3DosReadStream::AmigaOS3DosReadStream(long fh, int64 size)
	: _fh(fh), _size(size), _filePos(0), _bufStart(0), _bufLen(0), _bufPos(0) {
	_buffer = (byte *)AllocVec(kBufferSize, MEMF_ANY);
}

AmigaOS3DosReadStream::~AmigaOS3DosReadStream() {
	if (_fh)
		amigaos3Close(_fh);
	if (_buffer)
		FreeVec(_buffer);
}

// refills the buffer at the current stream position
bool AmigaOS3DosReadStream::fill() {
	const int64 p = pos();
	if (p >= _size)
		return false;

	if (_filePos != p) {
		if (Seek((BPTR)_fh, (LONG)p, OFFSET_BEGINNING) == -1) {
			_err = true;
			return false;
		}
		_filePos = p;
	}

	const LONG got = Read((BPTR)_fh, _buffer, kBufferSize);
	if (got < 0) {
		_err = true;
		return false;
	}

	_filePos += got;
	_bufStart = p;
	_bufLen = got;
	_bufPos = 0;
	return got > 0;
}

uint32 AmigaOS3DosReadStream::read(void *dataPtr, uint32 dataSize) {
	byte *dst = (byte *)dataPtr;
	uint32 done = 0;

	while (done < dataSize) {
		uint32 avail = _bufLen - _bufPos;

		if (avail == 0) {
			const uint32 left = dataSize - done;

			// big reads go straight to the destination
			if (left >= kBufferSize) {
				const int64 p = pos();
				if (p >= _size)
					break;
				if (_filePos != p) {
					if (Seek((BPTR)_fh, (LONG)p, OFFSET_BEGINNING) == -1) {
						_err = true;
						break;
					}
					_filePos = p;
				}
				const LONG got = Read((BPTR)_fh, dst + done, left);
				if (got < 0) {
					_err = true;
					break;
				}
				_filePos += got;
				done += got;
				// empty buffer positioned after the data read
				_bufStart = _filePos;
				_bufLen = 0;
				_bufPos = 0;
				if ((uint32)got < left)
					break;
				continue;
			}

			if (!fill())
				break;
			avail = _bufLen;
		}

		uint32 n = dataSize - done;
		if (n > avail)
			n = avail;
		memcpy(dst + done, _buffer + _bufPos, n);
		_bufPos += n;
		done += n;
	}

	if (done < dataSize)
		_eos = true;
	return done;
}

bool AmigaOS3DosReadStream::seek(int64 offset, int whence) {
	int64 target;
	switch (whence) {
	case SEEK_SET: target = offset; break;
	case SEEK_CUR: target = pos() + offset; break;
	case SEEK_END: target = _size + offset; break;
	default: return false;
	}

	if (target < 0 || target > _size) {
		_err = true;
		return false;
	}

	_eos = false;

	if (target >= _bufStart && target <= _bufStart + _bufLen) {
		// inside the buffer: free
		_bufPos = (uint32)(target - _bufStart);
	} else {
		// the DOS file is repositioned by the next read
		_bufStart = target;
		_bufLen = 0;
		_bufPos = 0;
	}
	return true;
}

#endif
