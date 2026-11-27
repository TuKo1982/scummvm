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

// SAGA output (Vampire): the chunky plane is pointed at our own frame buffer
// and set to the native 8-bit mode closest to the picture (320x200, 640x480,
// ...). An Intuition screen with a backdrop window is still opened: it keeps
// the input focus and lets the user flip screens; while another screen is in
// front, the registers are left to Picasso96 and taken back afterwards.
//
// Registers (apollo-core.com/sagadoc):
//   $DFF1E6 BPLHMOD   chunky plane modulo
//   $DFF1EC BPLHPT    chunky plane pointer (read at $DFE1EC)
//   $DFF1F4 GFXMODE   resolution << 8 | pixel format (read at $DFE1F4)
//   $DFF388 ChunkyCOL palette port, ID << 24 | R << 16 | G << 8 | B

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include <exec/memory.h>
#include <exec/interrupts.h>
#include <hardware/intbits.h>
#include <graphics/modeid.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>

#include "backends/graphics/amigaos3/amigaos3-display.h"
#include "common/debug.h"
#include "common/system.h"
#include "common/textconsole.h"

#define SAGA_REG16(a) (*(volatile uint16 *)(a))
#define SAGA_REG32(a) (*(volatile uint32 *)(a))

#define SAGA_BPLHMOD     0xDFF1E6
#define SAGA_BPLHPT      0xDFF1EC
#define SAGA_BPLHPT_R    0xDFE1EC
#define SAGA_GFXMODE     0xDFF1F4
#define SAGA_GFXMODE_R   0xDFE1F4
#define SAGA_CHUNKYCOL   0xDFF388

#define SAGA_FORMAT_CLUT8 0x01
#define SAGA_FORMAT_RGB16 0x02	// R5G6B5

namespace {

struct SagaMode {
	uint16 id;
	int16 width;
	int16 height;
};

// resolutions, smallest first (GFXMODE bits 15-8)
static const SagaMode s_sagaModes[] = {
	{ 0x09, 304, 224 },
	{ 0x01, 320, 200 },
	{ 0x02, 320, 240 },
	{ 0x03, 320, 256 },
	{ 0x08, 480, 270 },
	{ 0x10, 640, 200 },
	{ 0x0B, 640, 360 },
	{ 0x04, 640, 400 },
	{ 0x05, 640, 480 },
	{ 0x06, 640, 512 },
	{ 0x0E, 720, 576 },
	{ 0x0C, 800, 600 },
	{ 0x0D, 1024, 768 },
};

// Shared with the vertical blank server: the frame buffer to show at the next
// VBL, and the palette that goes with it. A palette change must reach the
// screen in the same blank as the picture drawn for it: a picture shown with
// the palette of the next one (or the other way round) is garbage (COMI intro,
// full palette reloads at frames 342 and 362 of OPENING.SAN).
struct SagaFlip {
	volatile uint32 pendingPtr;
	volatile int16 pending;
	volatile int16 enabled;		// we own the display registers
	volatile int16 palPending;
	int16 palStart;
	int16 palEnd;				// entries palStart .. palEnd - 1
	struct Task *task;
	uint32 sigMask;
	uint32 pal[256];			// ChunkyCOL words (index << 24 | RGB)
};

static SagaFlip s_flip;

// VERTB server: show the queued buffer during the vertical blank (no tearing)
static ULONG sagaVblServer(APTR data __asm("a1")) {
	SagaFlip *f = (SagaFlip *)data;
	if (f->palPending) {
		if (f->enabled) {
			for (int i = f->palStart; i < f->palEnd; ++i)
				SAGA_REG32(SAGA_CHUNKYCOL) = f->pal[i];
		}
		f->palPending = 0;
	}
	if (f->pending) {
		if (f->enabled)
			SAGA_REG32(SAGA_BPLHPT) = f->pendingPtr;
		f->pending = 0;
		Signal(f->task, f->sigMask);
	}
	return 0;
}

/**
 * Buffering (amiga_buffering):
 *  - direct: ScummVM draws into the shown buffer (cheapest, may tear);
 *  - double: it draws into a hidden buffer, shown at the next vertical blank;
 *            the next frame waits for that blank if it comes first;
 *  - triple: never waits; a frame still waiting for its blank is replaced by
 *            the newer one.
 * A hidden buffer is brought up to date by copying the rectangles of the
 * frames drawn since it was last used, so the graphics manager keeps drawing
 * changed rectangles only.
 *
 * Pixels (amiga_saga_pixels):
 *  - 16 (default): the screen is R5G6B5. ScummVM draws its 8-bit picture into
 *    a shadow buffer; the changed rectangles are converted through the palette
 *    into the buffer to show. The palette is part of the pixels, so a picture
 *    can never be shown with the palette of another one, whenever SAGA takes
 *    the pointer and the palette registers (COMI intro: full palette reloads
 *    at frames 342 and 362 of OPENING.SAN showed one garbled frame in 8-bit).
 *  - 8: the screen is CLUT8 and the palette goes to the ChunkyCOL port in the
 *    vertical blank of the picture drawn for it (cheaper, may show one frame
 *    with the wrong palette when the palette changes).
 */
class SagaDisplay final : public AmigaOS3Display {
public:
	SagaDisplay(int numBuffers, int pixelBits) : _numBuffers(numBuffers), _rgb16(pixelBits == 16) {
		_savedMode = SAGA_REG16(SAGA_GFXMODE_R);
		_savedPtr = SAGA_REG32(SAGA_BPLHPT_R);
		memset(_palette, 0, sizeof(_palette));
	}

	~SagaDisplay() override {
		release();

		if (_vblInstalled) {
			RemIntServer(INTB_VERTB, &_vbl);
			_vblInstalled = false;
		}
		if (_signal >= 0)
			FreeSignal(_signal);

		if (_window)
			AmigaOS3Intuition::closeWindow(_window);
		if (_screen)
			CloseScreen(_screen);	// Picasso96 reprograms the display for the next screen
		if (_memory)
			FreeVec(_memory);
		if (_shadow)
			FreeVec(_shadow);
	}

	bool init() {
		// any 8-bit screen does: SAGA shows our buffer instead of its bitmap
		ULONG modeID = BestModeID(BIDTAG_NominalWidth, 320,
								  BIDTAG_NominalHeight, 240,
								  BIDTAG_Depth, 8,
								  TAG_DONE);
		if (modeID == INVALID_ID)
			modeID = BestModeID(BIDTAG_Depth, 8, TAG_DONE);
		if (modeID == INVALID_ID) {
			warning("SAGA: no 8-bit Intuition screen mode");
			return false;
		}

		_screen = OpenScreenTags(nullptr,
			SA_DisplayID, modeID,
			SA_Depth, 8,
			SA_Quiet, TRUE,
			SA_ShowTitle, FALSE,
			SA_Draggable, FALSE,
			SA_Exclusive, TRUE,
			SA_Type, CUSTOMSCREEN,
			SA_Title, (ULONG)"ScummVM",
			TAG_DONE);
		if (!_screen) {
			warning("SAGA: OpenScreen failed");
			return false;
		}

		_window = AmigaOS3Intuition::openWindow(_screen);
		if (!_window)
			return false;

		_signal = AllocSignal(-1);
		if (_signal < 0)
			return false;

		s_flip.pending = 0;
		s_flip.enabled = 0;
		s_flip.palPending = 0;
		s_flip.task = FindTask(nullptr);
		s_flip.sigMask = 1UL << _signal;

		_vbl.is_Node.ln_Type = NT_INTERRUPT;
		_vbl.is_Node.ln_Pri = 0;
		_vbl.is_Node.ln_Name = (char *)"ScummVM SAGA flip";
		_vbl.is_Data = &s_flip;
		_vbl.is_Code = (void (*)())sagaVblServer;
		AddIntServer(INTB_VERTB, &_vbl);
		_vblInstalled = true;
		return true;
	}

	const char *getName() const override {
		if (_rgb16)
			return _numBuffers == 1 ? "SAGA 16-bit (direct)" : _numBuffers == 2 ? "SAGA 16-bit (double buffered)" : "SAGA 16-bit (triple buffered)";
		return _numBuffers == 1 ? "SAGA 8-bit (direct)" : _numBuffers == 2 ? "SAGA 8-bit (double buffered)" : "SAGA 8-bit (triple buffered)";
	}

	bool setMode(int width, int height, int bytesPerPixel) override {
		if (bytesPerPixel != 1)
			return false;

		const SagaMode *mode = nullptr;
		for (uint i = 0; i < ARRAYSIZE(s_sagaModes); ++i) {
			if (s_sagaModes[i].width >= width && s_sagaModes[i].height >= height) {
				mode = &s_sagaModes[i];
				break;
			}
		}
		if (!mode) {
			warning("SAGA: no mode for %dx%d", width, height);
			return false;
		}

		// no flip may be left pointing at the old buffers
		Disable();
		s_flip.enabled = 0;
		s_flip.pending = 0;
		s_flip.palPending = 0;
		Enable();

		// 32-byte aligned frame buffers; SAGA fetches from any memory
		const uint32 size = ((uint32)mode->width * mode->height * bpp() + 31) & ~31UL;
		if (size > _bufferSize) {
			if (_memory)
				FreeVec(_memory);
			_memory = (byte *)AllocVec(size * _numBuffers + 32, MEMF_ANY | MEMF_CLEAR);
			if (!_memory) {
				_bufferSize = 0;
				return false;
			}
			_bufferSize = size;
		}

		if (_rgb16) {
			const uint32 shadowSize = (uint32)width * height;
			if (shadowSize > _shadowSize) {
				if (_shadow)
					FreeVec(_shadow);
				_shadow = (byte *)AllocVec(shadowSize, MEMF_ANY | MEMF_CLEAR);
				if (!_shadow) {
					_shadowSize = 0;
					return false;
				}
				_shadowSize = shadowSize;
			}
			memset(_shadow, 0, shadowSize);
		}

		byte *base = (byte *)(((uintptr)_memory + 31) & ~(uintptr)31);
		for (int i = 0; i < _numBuffers; ++i) {
			_buffers[i] = base + i * size;
			_frameOf[i] = 0;	// all hold the (black) frame 0
		}
		memset(base, 0, size * _numBuffers);
		_front = 0;
		_pending = -1;
		_drawing = 0;
		_lastDrawn = 0;
		_frame = 0;
		for (int i = 0; i < kHistory; ++i)
			_hist[i].frame = -1;

		_mode = mode;
		_width = width;
		_height = height;
		_xOffset = (mode->width - width) / 2;
		_yOffset = (mode->height - height) / 2;

		_taken = false;
		takeOver();
		return true;
	}

	// kept until the next unlockBuffer(): it is shown with the picture drawn for it
	void setPalette(const byte *colors, uint start, uint num) override {
		if (num == 0)
			return;
		for (uint i = 0; i < num; ++i) {
			const uint idx = start + i;
			_palette[idx] = (idx << 24) | (colors[i * 3 + 0] << 16) | (colors[i * 3 + 1] << 8) | colors[i * 3 + 2];
			_lut16[idx] = ((colors[i * 3 + 0] & 0xF8) << 8) | ((colors[i * 3 + 1] & 0xFC) << 3) | (colors[i * 3 + 2] >> 3);
			_lut16hi[idx] = (uint32)_lut16[idx] << 16;
		}
		if (_palStart >= _palEnd) {
			_palStart = start;
			_palEnd = start + num;
		} else {
			_palStart = MIN<int>(_palStart, start);
			_palEnd = MAX<int>(_palEnd, start + num);
		}
	}

	Graphics::Surface *lockBuffer() override {
		if (!_mode)
			return nullptr;

		if (_rgb16) {
			// drawn in 8 bits, converted in unlockBuffer()
			_surface.init(_width, _height, _width, _shadow, Graphics::PixelFormat::createFormatCLUT8());
			return &_surface;
		}

		_drawing = pickBuffer(false);
		_surface.init(_width, _height, _mode->width,
					  _buffers[_drawing] + _yOffset * _mode->width + _xOffset,
					  Graphics::PixelFormat::createFormatCLUT8());
		return &_surface;
	}

	// the buffer to draw the next frame into, brought up to date (unless the
	// whole picture is about to be redrawn)
	int pickBuffer(bool wholePicture) {
		syncFlip();

		int b = _front;
		if (_numBuffers > 1) {
			if (_numBuffers == 2 && _pending >= 0) {
				waitFlip();
				syncFlip();
			}
			for (b = 0; b < _numBuffers; ++b) {
				if (b != _front && b != _pending)
					break;
			}
			if (wholePicture)
				_frameOf[b] = _frame;
			else
				catchUp(b);
		}
		return b;
	}

	void unlockBuffer(const Common::Rect *rects, int count) override {
		const bool front = isFront();
		if (front) {
			if (!_taken)
				takeOver();
		} else if (_taken) {
			_taken = false;
			Disable();
			s_flip.enabled = 0;
			Enable();
		}

		if (!_mode)
			return;

		const bool paletteChanged = _palStart < _palEnd;
		bool full = count > kMaxRects;
		// one rectangle covering the whole picture counts as a full redraw
		if (count == 1 && rects[0].left <= 0 && rects[0].top <= 0 && rects[0].right >= _width && rects[0].bottom >= _height)
			full = true;

		if (_rgb16) {
			if (count == 0 && !paletteChanged)
				return;
			// a new palette changes every pixel
			full = full || paletteChanged;
			_palStart = _palEnd = 0;
			_drawing = pickBuffer(full);
			if (full) {
				convertRect(_buffers[_drawing], Common::Rect(_width, _height));
			} else {
				for (int i = 0; i < count; ++i)
					convertRect(_buffers[_drawing], rects[i]);
			}
		} else if (count == 0) {
			// nothing drawn: a palette change still goes out, at the next blank
			if (paletteChanged)
				flushPalette(_numBuffers > 1);
			return;
		}

		// the frame just drawn, for the buffers that will need it later
		++_frame;
		History &h = _hist[_frame % kHistory];
		h.frame = _frame;
		h.full = full;
		h.count = h.full ? 0 : count;
		for (int i = 0; i < h.count; ++i)
			h.rects[i] = rects[i];
		_frameOf[_drawing] = _frame;
		_lastDrawn = _drawing;

		if (_numBuffers == 1) {
			// the picture is already visible: its palette follows at once
			if (_palStart < _palEnd)
				flushPalette(false);
			return;
		}

		if (_taken) {
			// a frame still waiting for its blank is dropped (triple buffering);
			// its palette change stays queued and goes out with the newer frame
			Disable();
			queuePalette();
			s_flip.pendingPtr = (uint32)_buffers[_drawing];
			s_flip.pending = 1;
			Enable();
			_pending = _drawing;
		} else {
			_front = _drawing;	// not visible: swap at once
		}
	}

	struct MsgPort *getIDCMPPort() const override { return AmigaOS3Intuition::getPort(); }

	bool isFront() const override {
		return _screen && IntuitionBase->FirstScreen == _screen;
	}

private:
	enum {
		kMaxRects = 40,
		kHistory = 4
	};

	struct History {
		int frame;
		bool full;
		int count;
		Common::Rect rects[kMaxRects];
	};

	// hands the changed entries to the VBL server (call under Disable())
	void queuePalette() {
		if (_palStart >= _palEnd)
			return;
		if (s_flip.palPending) {
			// the previous change has not been shown yet: merge the ranges
			_palStart = MIN<int>(_palStart, s_flip.palStart);
			_palEnd = MAX<int>(_palEnd, s_flip.palEnd);
		}
		for (int i = _palStart; i < _palEnd; ++i)
			s_flip.pal[i] = _palette[i];
		s_flip.palStart = _palStart;
		s_flip.palEnd = _palEnd;
		s_flip.palPending = 1;
		_palStart = _palEnd = 0;
	}

	// palette change without a new picture: at the next blank, or at once
	void flushPalette(bool atBlank) {
		if (!_taken) {
			_palStart = _palEnd = 0;	// takeOver() loads the whole palette
			return;
		}
		if (atBlank) {
			Disable();
			queuePalette();
			Enable();
			return;
		}
		for (int i = _palStart; i < _palEnd; ++i)
			SAGA_REG32(SAGA_CHUNKYCOL) = _palette[i];
		_palStart = _palEnd = 0;
	}

	// the VBL server has shown the pending buffer
	void syncFlip() {
		if (_pending >= 0 && !s_flip.pending) {
			_front = _pending;
			_pending = -1;
		}
	}

	// waits until the pending buffer is shown (at most one vertical blank)
	void waitFlip() {
		while (s_flip.pending) {
			if (!s_flip.enabled) {
				s_flip.pending = 0;
				break;
			}
			Wait(s_flip.sigMask);
		}
	}

	// copies into buffer b what the frames it missed changed
	void catchUp(int b) {
		if (_frameOf[b] == _frame)
			return;

		const byte *src = _buffers[_lastDrawn];
		bool full = (_frame - _frameOf[b]) >= kHistory;
		for (int f = _frameOf[b] + 1; !full && f <= _frame; ++f) {
			const History &h = _hist[f % kHistory];
			if (h.frame != f || h.full)
				full = true;
		}

		if (full) {
			memcpy(_buffers[b], src, (uint32)_mode->width * _mode->height * bpp());
		} else {
			for (int f = _frameOf[b] + 1; f <= _frame; ++f) {
				const History &h = _hist[f % kHistory];
				for (int i = 0; i < h.count; ++i)
					copyRect(_buffers[b], src, h.rects[i]);
			}
		}
		_frameOf[b] = _frame;
	}

	int bpp() const { return _rgb16 ? 2 : 1; }

	void copyRect(byte *dst, const byte *src, const Common::Rect &r) const {
		const int pitch = _mode->width * bpp();
		const int w = r.width() * bpp();
		const uint32 offset = (uint32)(_yOffset + r.top) * pitch + (_xOffset + r.left) * bpp();
		for (int y = 0; y < r.height(); ++y)
			memcpy(dst + offset + y * pitch, src + offset + y * pitch, w);
	}

	// shadow (8-bit) -> R5G6B5 buffer, through the palette
	void convertRect(byte *buffer, const Common::Rect &r) const {
		const int w = r.width();
		if (w <= 0 || r.height() <= 0)
			return;
		const uint16 *lut = _lut16;
		const uint32 *lutHi = _lut16hi;
		uint16 *dst = (uint16 *)buffer + (uint32)(_yOffset + r.top) * _mode->width + _xOffset + r.left;
		const byte *src = _shadow + (uint32)r.top * _width + r.left;
		for (int y = r.height(); y > 0; --y) {
			uint16 *d = dst;
			const byte *s = src;
			// two pixels per long store; needs a long-aligned destination
			uint32 pairs = (uint32)w >> 1;	// w <= 1024: DBRA counts 16 bits
			if (((uintptr)d & 2) != 0 && w > 0) {
				*d++ = lut[*s++];
				pairs = (uint32)(w - 1) >> 1;
			}
			if (pairs) {
				pairs--;
				// d0/d1 cleared once: move.b leaves bits 8-31 at 0
				__asm__ volatile(
					"	moveq	#0,%%d0\n"
					"	moveq	#0,%%d1\n"
					"1:	move.b	(%0)+,%%d0\n"
					"	move.b	(%0)+,%%d1\n"
					"	move.l	(%4,%%d0.l*4),%%d2\n"
					"	or.w	(%3,%%d1.l*2),%%d2\n"
					"	move.l	%%d2,(%1)+\n"
					"	dbra	%2,1b\n"
					: "+a" (s), "+a" (d), "+d" (pairs)
					: "a" (lut), "a" (lutHi)
					: "d0", "d1", "d2", "cc", "memory");
			}
			if ((d - dst) < w)
				*d = lut[*s];
			dst += _mode->width;
			src += _width;
		}
	}

	void takeOver() {
		if (!_mode || !isFront())
			return;

		syncFlip();
		Disable();
		SAGA_REG16(SAGA_GFXMODE) = (_mode->id << 8) | (_rgb16 ? SAGA_FORMAT_RGB16 : SAGA_FORMAT_CLUT8);
		SAGA_REG16(SAGA_BPLHMOD) = 0;
		SAGA_REG32(SAGA_BPLHPT) = (uint32)_buffers[_lastDrawn];
		s_flip.pending = 0;
		s_flip.palPending = 0;
		if (!_rgb16) {
			for (uint i = 0; i < 256; ++i)
				SAGA_REG32(SAGA_CHUNKYCOL) = _palette[i] | (i << 24);
		}
		s_flip.enabled = 1;
		Enable();
		_front = _lastDrawn;
		_pending = -1;
		_palStart = _palEnd = 0;

		_taken = true;
	}

	void release() {
		Disable();
		s_flip.enabled = 0;
		s_flip.pending = 0;
		s_flip.palPending = 0;
		Enable();

		if (!_taken)
			return;

		if (isFront()) {
			Disable();
			SAGA_REG16(SAGA_GFXMODE) = _savedMode;
			SAGA_REG32(SAGA_BPLHPT) = _savedPtr;
			Enable();
		}
		_taken = false;
	}

	const int _numBuffers;
	const bool _rgb16;
	byte *_shadow = nullptr;		// 16-bit: the 8-bit picture ScummVM draws
	uint32 _shadowSize = 0;
	uint16 _lut16[256] = {};
	uint32 _lut16hi[256] = {};	// _lut16 << 16: left pixel of a long store

	struct Screen *_screen = nullptr;
	struct Window *_window = nullptr;

	struct Interrupt _vbl = {};
	bool _vblInstalled = false;
	BYTE _signal = -1;

	const SagaMode *_mode = nullptr;
	byte *_memory = nullptr;
	uint32 _bufferSize = 0;		// per buffer
	byte *_buffers[3] = {};
	int _frameOf[3] = {};		// last frame drawn into each buffer
	int _front = 0;				// shown
	int _pending = -1;			// handed to the VBL server
	int _drawing = 0;			// locked for drawing
	int _lastDrawn = 0;			// holds the newest frame
	int _frame = 0;

	History _hist[kHistory];

	int _width = 0;
	int _height = 0;
	int _xOffset = 0;
	int _yOffset = 0;

	bool _taken = false;
	uint16 _savedMode;
	uint32 _savedPtr;
	uint32 _palette[256];
	int _palStart = 0;			// entries changed since the last frame shown
	int _palEnd = 0;

	Graphics::Surface _surface;
};

} // anonymous namespace

AmigaOS3Display *createSagaDisplay(int numBuffers, int pixelBits) {
	SagaDisplay *display = new SagaDisplay(numBuffers, pixelBits);
	if (!display->init()) {
		delete display;
		return nullptr;
	}
	return display;
}
