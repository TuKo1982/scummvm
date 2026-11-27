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

#ifndef BACKENDS_FS_AMIGAOS3_STREAM_H
#define BACKENDS_FS_AMIGAOS3_STREAM_H

#include "common/stream.h"
#include "common/str.h"

/**
 * Buffered read stream on dos.library (AmigaOS 3).
 *
 * libnix's stdio drops its 64 KB buffer on every fseek() and reads a whole
 * buffer again, even for a seek of a few bytes inside data already read.
 * ScummVM's decoders seek a lot, which made every small read cost a Seek()
 * plus a 64 KB Read(). Here a seek that lands inside the buffer is free, and
 * the file is only repositioned at the next read that needs new data.
 */
// AmigaOS does not free a program's DOS locks and file handles when it exits,
// and ScummVM engines do not always destroy their file nodes and streams. The
// locks and handles the filesystem backend takes are registered here; the
// ones still open when ScummVM exits are freed by amigaos3FreeDosResources().
// amigaos3UnLock()/amigaos3Close() only free what is still registered, so a
// node destroyed after that function ran frees nothing twice.
long amigaos3TrackLock(long lock);		// BPTR, returns it (0 is not tracked)
void amigaos3UnLock(long lock);
long amigaos3TrackFile(long fh);
void amigaos3Close(long fh);
void amigaos3FreeDosResources();

class AmigaOS3DosReadStream final : public Common::SeekableReadStream {
public:
	static AmigaOS3DosReadStream *makeFromPath(const Common::String &path);

	~AmigaOS3DosReadStream() override;

	bool err() const override { return _err; }
	void clearErr() override { _err = false; _eos = false; }
	bool eos() const override { return _eos; }

	uint32 read(void *dataPtr, uint32 dataSize) override;

	int64 pos() const override { return _bufStart + _bufPos; }
	int64 size() const override { return _size; }
	bool seek(int64 offset, int whence = SEEK_SET) override;

private:
	enum { kBufferSize = 32 * 1024 };

	AmigaOS3DosReadStream(long fh, int64 size);

	bool fill();

	long _fh;			// BPTR
	int64 _size;
	int64 _filePos;		// where the DOS file position is
	int64 _bufStart;	// file offset of _buffer[0]
	uint32 _bufLen;		// valid bytes in _buffer
	uint32 _bufPos;		// read position in _buffer
	bool _eos = false;
	bool _err = false;
	byte *_buffer;
};

#endif
