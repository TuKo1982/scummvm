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

// Window output through the SAGA picture-in-picture (Vampire): the picture is
// shown by the hardware PiP1 over a Workbench window whose inner area is
// filled with the colour key, so other windows in front still hide it. No
// copy through the graphics driver: CLUT8 pictures are converted to R5G6B5
// (palette included, as the full screen SAGA output) into one of three
// buffers, shown at the next vertical blank. Small pictures (320x200 games)
// are shown doubled.
//
// PiP1 registers from ApolloCrossDev_Defines.h (ApolloLib): $DFF3D0 X start,
// $DFF3D2 Y start, $DFF3D4 X stop, $DFF3D6 Y stop, $DFF3D8 pointer, $DFF3DC
// format, $DFF3DE modulo, $DFF3E0 colour key (bit 15 on, 12-bit RGB: shown
// only over pixels of that colour), $DFF3E2 bytes per row (0 = off).
// Position: screen coordinates + 16 in X (the sprite/PiP DMA counter runs
// 16 pixels ahead) and - 1 in Y, as Willem Drijver's SAGAPiP.c reference (used
// by ApolloMenu, which works on the RTG Workbench). Measured with
// tests/piptest on the V4 (2026-11-27, 1280x720 Workbench): X needs + 17, with
// + 16 the picture starts one pixel left and the colour key shows on its right.
// amiga_pip_dx/dy/dw/dh in scummvm.ini change them.

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include <exec/memory.h>
#include <exec/interrupts.h>
#include <hardware/intbits.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/cybergraphics.h>

#include <string.h>

#include "backends/graphics/amigaos3/amigaos3-display.h"
#include "common/array.h"
#include "common/config-manager.h"
#include "common/util.h"

extern struct Library *CyberGfxBase;	// amigaos3-display-rtg.cpp

namespace {

#define PIP_REG16(a) (*(volatile uint16 *)(a))
#define PIP_REG32(a) (*(volatile uint32 *)(a))
#define PIP_XSTART 0xDFF3D0
#define PIP_YSTART 0xDFF3D2
#define PIP_XSTOP  0xDFF3D4
#define PIP_YSTOP  0xDFF3D6
#define PIP_PTR    0xDFF3D8
#define PIP_MODE   0xDFF3DC
#define PIP_MOD    0xDFF3DE
#define PIP_KEY    0xDFF3E0
#define PIP_ROWS   0xDFF3E2

#define PIP_FORMAT_RGB16 0x0002
#define PIP_KEY_ON       0x8000
#define KEY_RGB          0x00ff00ff		// magenta: the window's inner area
#define KEY_REG          (PIP_KEY_ON | 0x0f0f)

// what the VBL server writes
struct PipFlip {
	volatile uint32 pendingPtr;
	volatile int16 pendingIndex;
	volatile int16 pending;
	volatile int16 front;			// buffer shown
	volatile int16 posPending;
	uint16 x0, y0, x1, y1;
};

static PipFlip s_pip;

static ULONG pipVblServer(APTR data __asm("a1")) {
	PipFlip *f = (PipFlip *)data;
	if (f->posPending) {
		PIP_REG16(PIP_XSTART) = f->x0;
		PIP_REG16(PIP_YSTART) = f->y0;
		PIP_REG16(PIP_XSTOP) = f->x1;
		PIP_REG16(PIP_YSTOP) = f->y1;
		f->posPending = 0;
	}
	if (f->pending) {
		PIP_REG32(PIP_PTR) = f->pendingPtr;
		f->front = f->pendingIndex;
		f->pending = 0;
	}
	return 0;
}

class PipDisplay final : public AmigaOS3Display {
public:
	~PipDisplay() override {
		hide();
		if (_vblInstalled)
			RemIntServer(INTB_VERTB, &_vbl);
		closeWindow();
		freeBuffers();
		if (_ownCgx && CyberGfxBase) {
			CloseLibrary(CyberGfxBase);
			CyberGfxBase = nullptr;
		}
	}

	bool init() {
		if (!amigaos3HasSaga())
			return false;
		if (!CyberGfxBase) {
			CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 41);
			_ownCgx = CyberGfxBase != nullptr;
		}
		if (!CyberGfxBase)
			return false;

		struct Screen *wb = LockPubScreen(nullptr);
		if (!wb)
			return false;
		// the colour key needs a true colour Workbench (magenta is exact there)
		const bool trueColor = GetCyberMapAttr(wb->RastPort.BitMap, CYBRMATTR_ISCYBERGFX) &&
							   GetCyberMapAttr(wb->RastPort.BitMap, CYBRMATTR_DEPTH) > 8;
		_screenWidth = wb->Width;
		_screenHeight = wb->Height;
		UnlockPubScreen(nullptr, wb);
		if (!trueColor)
			return false;

		ConfMan.registerDefault("amiga_pip_dx", 17);
		ConfMan.registerDefault("amiga_pip_dy", -1);
		ConfMan.registerDefault("amiga_pip_dw", 0);
		ConfMan.registerDefault("amiga_pip_dh", 0);
		_dx = ConfMan.getInt("amiga_pip_dx");
		_dy = ConfMan.getInt("amiga_pip_dy");
		_dw = ConfMan.getInt("amiga_pip_dw");
		_dh = ConfMan.getInt("amiga_pip_dh");

		memset((void *)&s_pip, 0, sizeof(s_pip));
		_vbl.is_Node.ln_Type = NT_INTERRUPT;
		_vbl.is_Node.ln_Pri = 0;
		_vbl.is_Node.ln_Name = (char *)"ScummVM SAGA PiP";
		_vbl.is_Data = &s_pip;
		_vbl.is_Code = (void (*)())pipVblServer;
		AddIntServer(INTB_VERTB, &_vbl);
		_vblInstalled = true;
		return true;
	}

	const char *getName() const override { return "window (SAGA PiP)"; }

	bool isWindowed() const override { return true; }
	bool supportsRGB565() const override { return true; }

	bool setMode(int width, int height, int bytesPerPixel) override {
		if (bytesPerPixel != 1 && bytesPerPixel != 2)
			return false;

		const int scale = (width * 2 <= _screenWidth && height * 2 <= _screenHeight - 40 &&
						   width <= 400 && height <= 300) ? 2 : 1;

		hide();

		if (width != _width || height != _height || bytesPerPixel != _bpp || scale != _scale || !_shadow) {
			freeBuffers();
			_width = width;
			_height = height;
			_bpp = bytesPerPixel;
			_scale = scale;
			_outWidth = width * scale;
			_outHeight = height * scale;

			_shadow = (byte *)AllocVec(width * height * bytesPerPixel, MEMF_ANY | MEMF_CLEAR);
			const uint32 size = (uint32)_outWidth * _outHeight * 2;
			_memory = (byte *)AllocVec(size * 3 + 64, MEMF_ANY | MEMF_CLEAR);
			if (!_shadow || !_memory) {
				freeBuffers();
				return false;
			}
			byte *aligned = (byte *)(((uintptr)_memory + 63) & ~(uintptr)63);
			for (int i = 0; i < 3; ++i)
				_buffers[i] = aligned + size * i;
		}

		if (!_window || innerWidth() != _outWidth || innerHeight() != _outHeight) {
			if (!openWindow())
				return false;
		}

		for (int i = 0; i < 3; ++i) {
			_dirty[i].full = true;
			_dirty[i].rects.clear();
		}
		show();
		return true;
	}

	void setPalette(const byte *colors, uint start, uint num) override {
		for (uint i = 0; i < num; ++i) {
			const byte *c = colors + i * 3;
			const uint16 v = ((c[0] & 0xf8) << 8) | ((c[1] & 0xfc) << 3) | (c[2] >> 3);
			_lut16[start + i] = v;
			_lut16hi[start + i] = (uint32)v << 16;
			_lut32[start + i] = (uint32)v * 0x10001U;
		}
		if (num)
			_paletteChanged = true;
	}

	Graphics::Surface *lockBuffer() override {
		if (!_shadow)
			return nullptr;
		_surface.init(_width, _height, _width * _bpp, _shadow,
					  _bpp == 2 ? Graphics::PixelFormat(2, 5, 6, 5, 0, 11, 5, 0, 0)
								: Graphics::PixelFormat::createFormatCLUT8());
		return &_surface;
	}

	void unlockBuffer(const Common::Rect *rects, int count) override {
		if (!_shadow || !_window)
			return;

		// the palette is in the pixels: a new one changes every pixel
		bool all = (_bpp == 1 && _paletteChanged) || count > kMaxRects;
		for (int i = 0; i < count && !all; ++i) {
			if (rects[i].left <= 0 && rects[i].top <= 0 && rects[i].right >= _width && rects[i].bottom >= _height)
				all = true;
		}
		_paletteChanged = false;
		if (count == 0 && !all)
			return;

		for (int b = 0; b < 3; ++b) {
			Dirty &d = _dirty[b];
			if (d.full)
				continue;
			if (all || d.rects.size() + count > kMaxRects) {
				d.full = true;
				d.rects.clear();
				continue;
			}
			for (int i = 0; i < count; ++i)
				d.rects.push_back(rects[i]);
		}

		// a buffer neither shown nor waiting for its blank
		Disable();
		const int front = s_pip.front;
		const int pending = s_pip.pending ? s_pip.pendingIndex : -1;
		Enable();
		int b = 0;
		while (b == front || b == pending)
			++b;

		Dirty &d = _dirty[b];
		if (d.full) {
			convert(b, Common::Rect(_width, _height));
		} else {
			for (uint i = 0; i < d.rects.size(); ++i) {
				Common::Rect r = d.rects[i];
				r.clip(Common::Rect(_width, _height));
				if (!r.isEmpty())
					convert(b, r);
			}
		}
		d.full = false;
		d.rects.clear();

		// shown at the next blank; a frame still waiting is replaced
		Disable();
		s_pip.pendingPtr = (uint32)_buffers[b];
		s_pip.pendingIndex = b;
		s_pip.pending = 1;
		Enable();
	}

	struct MsgPort *getIDCMPPort() const override { return AmigaOS3Intuition::getPort(); }

	bool isFront() const override { return _window != nullptr; }

	bool pointerToPicture(int windowX, int windowY, int &x, int &y) override {
		if (!_window)
			return false;
		x = (windowX - _window->BorderLeft) / _scale;
		y = (windowY - _window->BorderTop) / _scale;
		const bool inside = windowX >= _window->BorderLeft && windowY >= _window->BorderTop &&
							x >= 0 && y >= 0 && x < _width && y < _height;

		if (inside != _pointerHidden) {
			if (inside)
				AmigaOS3Intuition::hidePointer(_window);
			else
				ClearPointer(_window);
			_pointerHidden = inside;
		}

		x = CLIP(x, 0, _width - 1);
		y = CLIP(y, 0, _height - 1);
		return inside;
	}

	void windowMoved() override {
		if (_window && _shown)
			setPosition();
	}

private:
	enum { kMaxRects = 32 };

	struct Dirty {
		bool full = true;
		Common::Array<Common::Rect> rects;
	};

	int innerWidth() const { return _window ? _window->Width - _window->BorderLeft - _window->BorderRight : 0; }
	int innerHeight() const { return _window ? _window->Height - _window->BorderTop - _window->BorderBottom : 0; }

	bool openWindow() {
		int left = -1, top = -1;
		if (_window) {
			left = _window->LeftEdge;
			top = _window->TopEdge;
			closeWindow();
		}
		if (left < 0) {
			left = MAX(0, (_screenWidth - _outWidth) / 2);
			top = MAX(0, (_screenHeight - _outHeight) / 2);
		}

		_window = AmigaOS3Intuition::openWorkbenchWindow(left, top, _outWidth, _outHeight);
		_pointerHidden = false;
		if (!_window)
			return false;

		// the PiP shows only over the colour key
		FillPixelArray(_window->RPort, _window->BorderLeft, _window->BorderTop, _outWidth, _outHeight, KEY_RGB);
		return true;
	}

	void closeWindow() {
		if (_window) {
			AmigaOS3Intuition::closeWindow(_window);
			_window = nullptr;
		}
	}

	void freeBuffers() {
		if (_shadow)
			FreeVec(_shadow);
		if (_memory)
			FreeVec(_memory);
		_shadow = nullptr;
		_memory = nullptr;
		for (int i = 0; i < 3; ++i)
			_buffers[i] = nullptr;
	}

	void setPosition() {
		const int x = _window->LeftEdge + _window->BorderLeft + _dx;
		const int y = _window->TopEdge + _window->BorderTop + _dy;
		Disable();
		s_pip.x0 = x;
		s_pip.y0 = y;
		s_pip.x1 = x + _outWidth + _dw;
		s_pip.y1 = y + _outHeight + _dh;
		s_pip.posPending = 1;
		Enable();
	}

	void show() {
		const int x = _window->LeftEdge + _window->BorderLeft + _dx;
		const int y = _window->TopEdge + _window->BorderTop + _dy;

		// buffer 0, black until the first picture
		Disable();
		s_pip.pending = 0;
		s_pip.posPending = 0;
		s_pip.front = 0;
		PIP_REG32(PIP_PTR) = (uint32)_buffers[0];
		PIP_REG16(PIP_MOD) = 0;
		PIP_REG16(PIP_MODE) = PIP_FORMAT_RGB16;
		PIP_REG16(PIP_KEY) = KEY_REG;
		PIP_REG16(PIP_XSTART) = x;
		PIP_REG16(PIP_YSTART) = y;
		PIP_REG16(PIP_XSTOP) = x + _outWidth + _dw;
		PIP_REG16(PIP_YSTOP) = y + _outHeight + _dh;
		PIP_REG16(PIP_ROWS) = _outWidth * 2;
		Enable();
		_shown = true;
	}

	void hide() {
		if (!_shown)
			return;
		Disable();
		s_pip.pending = 0;
		s_pip.posPending = 0;
		PIP_REG16(PIP_ROWS) = 0;
		PIP_REG16(PIP_KEY) = 0;
		Enable();
		_shown = false;
	}

	// shadow rectangle r -> buffer b (R5G6B5, doubled when _scale is 2)
	void convert(int b, const Common::Rect &r) {
		const int w = r.width();
		uint16 *dstBase = (uint16 *)_buffers[b];

		for (int y = r.top; y < r.bottom; ++y) {
			uint16 *d = dstBase + (y * _scale) * _outWidth + r.left * _scale;

			if (_bpp == 1) {
				const byte *s = _shadow + y * _width + r.left;
				if (_scale == 2)
					convertRow2x(s, (uint32 *)d, w);
				else
					convertRow(s, d, w);
			} else {
				const uint16 *s = (const uint16 *)_shadow + y * _width + r.left;
				if (_scale == 2) {
					uint32 *d2 = (uint32 *)d;
					for (int x = 0; x < w; ++x)
						d2[x] = (uint32)s[x] * 0x10001U;
				} else {
					memcpy(d, s, w * 2);
				}
			}

			if (_scale == 2)
				memcpy(d + _outWidth, d, w * 2 * 2);
		}
	}

	// CLUT8 -> R5G6B5, two pixels per long store (as the full screen SAGA output)
	void convertRow(const byte *s, uint16 *d, int w) const {
		uint16 *const start = d;
		const uint16 *lut = _lut16;
		const uint32 *lutHi = _lut16hi;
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
		if ((d - start) < w)
			*d = lut[*s];
	}

	// CLUT8 -> doubled R5G6B5: one long store per source pixel
	void convertRow2x(const byte *s, uint32 *d, int w) const {
		const uint32 *lut = _lut32;
		uint32 pairs = (uint32)w >> 1;
		if (pairs) {
			pairs--;
			__asm__ volatile(
				"	moveq	#0,%%d0\n"
				"	moveq	#0,%%d1\n"
				"1:	move.b	(%0)+,%%d0\n"
				"	move.b	(%0)+,%%d1\n"
				"	move.l	(%3,%%d0.l*4),(%1)+\n"
				"	move.l	(%3,%%d1.l*4),(%1)+\n"
				"	dbra	%2,1b\n"
				: "+a" (s), "+a" (d), "+d" (pairs)
				: "a" (lut)
				: "d0", "d1", "cc", "memory");
		}
		if (w & 1)
			*d = lut[*s];
	}

	bool _ownCgx = false;
	int _screenWidth = 640;
	int _screenHeight = 480;
	int _dx = 0, _dy = 0, _dw = 0, _dh = 0;

	struct Interrupt _vbl = {};
	bool _vblInstalled = false;
	bool _shown = false;

	struct Window *_window = nullptr;
	bool _pointerHidden = false;

	int _width = 0;
	int _height = 0;
	int _bpp = 1;
	int _scale = 1;
	int _outWidth = 0;
	int _outHeight = 0;
	byte *_shadow = nullptr;
	byte *_memory = nullptr;
	byte *_buffers[3] = {};
	Dirty _dirty[3];

	uint16 _lut16[256] = {};
	uint32 _lut16hi[256] = {};	// _lut16 << 16: left pixel of a long store
	uint32 _lut32[256] = {};	// doubled pixel
	bool _paletteChanged = true;

	Graphics::Surface _surface;
};

} // anonymous namespace

AmigaOS3Display *createPipDisplay() {
	PipDisplay *display = new PipDisplay();
	if (!display->init()) {
		delete display;
		return nullptr;
	}
	return display;
}
