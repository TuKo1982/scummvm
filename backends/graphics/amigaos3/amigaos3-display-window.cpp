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

// Window output: a window on the Workbench screen (15 bits or more). The
// picture is kept in Fast RAM and written to the window by changed
// rectangles: CLUT8 through WriteLUTPixelArray(), R5G6B5 through
// p96WritePixelArray() (Picasso96) or WritePixelArray() in ARGB. Small
// pictures (320x200 games) are shown doubled.

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include <exec/memory.h>
#include <graphics/gfx.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/cybergraphics.h>

#include "backends/graphics/amigaos3/amigaos3-display.h"
#include "common/textconsole.h"
#include "common/util.h"

#include <string.h>

extern struct Library *CyberGfxBase;	// amigaos3-display-rtg.cpp

namespace {

// Picasso96API.library: the only call we need, without its SDK
struct P96RenderInfo {
	APTR memory;
	WORD bytesPerRow;
	WORD pad;
	ULONG rgbFormat;
};
enum { kRGBFB_R5G6B5 = 10 };

static void p96WritePixelArray(struct Library *base, P96RenderInfo *ri, UWORD srcX, UWORD srcY,
							   struct RastPort *rp, UWORD destX, UWORD destY, UWORD sizeX, UWORD sizeY) {
	register struct Library *a6 __asm__("a6") = base;
	register P96RenderInfo *a0 __asm__("a0") = ri;
	register struct RastPort *a1 __asm__("a1") = rp;
	register ULONG d0 __asm__("d0") = srcX;
	register ULONG d1 __asm__("d1") = srcY;
	register ULONG d2 __asm__("d2") = destX;
	register ULONG d3 __asm__("d3") = destY;
	register ULONG d4 __asm__("d4") = sizeX;
	register ULONG d5 __asm__("d5") = sizeY;
	__asm__ volatile("jsr -102(%%a6)"
					 : "+r"(d0), "+r"(d1), "+r"(a0), "+r"(a1)
					 : "r"(a6), "r"(d2), "r"(d3), "r"(d4), "r"(d5)
					 : "cc", "memory");
}

class WindowDisplay final : public AmigaOS3Display {
public:
	~WindowDisplay() override {
		closeWindow();
		freeBuffers();
		if (_p96Base)
			CloseLibrary(_p96Base);
		if (_ownCgx && CyberGfxBase) {
			CloseLibrary(CyberGfxBase);
			CyberGfxBase = nullptr;
		}
	}

	bool init() {
		if (!CyberGfxBase) {
			CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 41);
			_ownCgx = CyberGfxBase != nullptr;
		}
		if (!CyberGfxBase)
			return false;
		_p96Base = OpenLibrary((CONST_STRPTR)"Picasso96API.library", 2);

		struct Screen *wb = LockPubScreen(nullptr);
		if (!wb)
			return false;
		const bool trueColor = GetCyberMapAttr(wb->RastPort.BitMap, CYBRMATTR_ISCYBERGFX) &&
							   GetCyberMapAttr(wb->RastPort.BitMap, CYBRMATTR_DEPTH) > 8;
		_screenWidth = wb->Width;
		_screenHeight = wb->Height;
		UnlockPubScreen(nullptr, wb);
		return trueColor;
	}

	const char *getName() const override { return _p96Base ? "window (Picasso96)" : "window (CyberGraphX)"; }

	bool isWindowed() const override { return true; }
	bool supportsRGB565() const override { return true; }

	bool setMode(int width, int height, int bytesPerPixel) override {
		if (bytesPerPixel != 1 && bytesPerPixel != 2)
			return false;

		const int scale = (width * 2 <= _screenWidth && height * 2 <= _screenHeight - 40 &&
						   width <= 400 && height <= 300) ? 2 : 1;

		if (width != _width || height != _height || bytesPerPixel != _bpp || !_pixels) {
			freeBuffers();
			_width = width;
			_height = height;
			_bpp = bytesPerPixel;
			_pixels = (byte *)AllocVec(width * height * bytesPerPixel, MEMF_ANY | MEMF_CLEAR);
			if (!_pixels)
				return false;
			if (scale == 2 || bytesPerPixel == 2) {
				// doubled rows (CLUT8 or R5G6B5), or one ARGB row without Picasso96
				const int rowBytes = width * scale * (bytesPerPixel == 2 && !_p96Base ? 4 : bytesPerPixel);
				_rowBuffer = (byte *)AllocVec(rowBytes * 2, MEMF_ANY);
				if (!_rowBuffer)
					return false;
			}
		}

		if (!_window || scale != _scale || innerWidth() != width * scale || innerHeight() != height * scale) {
			_scale = scale;
			if (!openWindow())
				return false;
		}

		_paletteChanged = true;
		return true;
	}

	void setPalette(const byte *colors, uint start, uint num) override {
		for (uint i = 0; i < num; ++i) {
			const byte *c = colors + i * 3;
			_cTable[start + i] = ((ULONG)c[0] << 16) | ((ULONG)c[1] << 8) | c[2];
		}
		if (num)
			_paletteChanged = true;
	}

	Graphics::Surface *lockBuffer() override {
		if (!_pixels)
			return nullptr;
		_surface.init(_width, _height, _width * _bpp, _pixels,
					  _bpp == 2 ? Graphics::PixelFormat(2, 5, 6, 5, 0, 11, 5, 0, 0)
								: Graphics::PixelFormat::createFormatCLUT8());
		return &_surface;
	}

	void unlockBuffer(const Common::Rect *rects, int count) override {
		if (!_window || !_pixels)
			return;

		// a true colour window shows a new palette only once redrawn
		if (_bpp == 1 && _paletteChanged) {
			_paletteChanged = false;
			writeRect(Common::Rect(_width, _height));
			return;
		}
		_paletteChanged = false;

		for (int i = 0; i < count; ++i) {
			Common::Rect r = rects[i];
			r.clip(Common::Rect(_width, _height));
			if (!r.isEmpty())
				writeRect(r);
		}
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

		// our pointer is drawn in the picture: hide Intuition's over it only
		if (inside != _pointerHidden) {
			if (inside)
				AmigaOS3Intuition::hidePointer(_window);
			else
				ClearPointer(_window);
			_pointerHidden = inside;
		}

		if (x < 0)
			x = 0;
		else if (x >= _width)
			x = _width - 1;
		if (y < 0)
			y = 0;
		else if (y >= _height)
			y = _height - 1;
		return inside;
	}

private:
	int innerWidth() const { return _window ? _window->Width - _window->BorderLeft - _window->BorderRight : 0; }
	int innerHeight() const { return _window ? _window->Height - _window->BorderTop - _window->BorderBottom : 0; }

	bool openWindow() {
		int left = -1, top = -1;
		if (_window) {
			left = _window->LeftEdge;
			top = _window->TopEdge;
			closeWindow();
		}

		const int w = _width * _scale;
		const int h = _height * _scale;
		if (left < 0) {
			left = MAX(0, (_screenWidth - w) / 2);
			top = MAX(0, (_screenHeight - h) / 2);
		}

		_window = AmigaOS3Intuition::openWorkbenchWindow(left, top, w, h);
		_pointerHidden = false;
		return _window != nullptr;
	}

	void closeWindow() {
		if (_window) {
			AmigaOS3Intuition::closeWindow(_window);
			_window = nullptr;
		}
	}

	void freeBuffers() {
		if (_pixels)
			FreeVec(_pixels);
		if (_rowBuffer)
			FreeVec(_rowBuffer);
		_pixels = nullptr;
		_rowBuffer = nullptr;
	}

	void writeRect(const Common::Rect &r) {
		struct RastPort *rp = _window->RPort;
		const int bx = _window->BorderLeft;
		const int by = _window->BorderTop;
		const int w = r.width();

		if (_scale == 1) {
			if (_bpp == 1) {
				WriteLUTPixelArray(_pixels, r.left, r.top, _width, rp, _cTable,
								   bx + r.left, by + r.top, w, r.height(), CTABFMT_XRGB8);
			} else if (_p96Base) {
				P96RenderInfo ri = { _pixels, (WORD)(_width * 2), 0, kRGBFB_R5G6B5 };
				p96WritePixelArray(_p96Base, &ri, r.left, r.top, rp, bx + r.left, by + r.top, w, r.height());
			} else {
				for (int y = r.top; y < r.bottom; ++y) {
					toARGB((const uint16 *)_pixels + y * _width + r.left, (uint32 *)_rowBuffer, w);
					WritePixelArray(_rowBuffer, 0, 0, w * 4, rp, bx + r.left, by + y, w, 1, RECTFMT_ARGB);
				}
			}
			return;
		}

		// doubled: build the two output rows of each source row
		const int w2 = w * 2;
		for (int y = r.top; y < r.bottom; ++y) {
			const int dy = by + y * 2;
			if (_bpp == 1) {
				const byte *s = _pixels + y * _width + r.left;
				byte *d = _rowBuffer;
				for (int x = 0; x < w; ++x) {
					d[x * 2] = d[x * 2 + 1] = s[x];
				}
				memcpy(_rowBuffer + w2, _rowBuffer, w2);
				WriteLUTPixelArray(_rowBuffer, 0, 0, w2, rp, _cTable, bx + r.left * 2, dy, w2, 2, CTABFMT_XRGB8);
			} else if (_p96Base) {
				const uint16 *s = (const uint16 *)_pixels + y * _width + r.left;
				uint16 *d = (uint16 *)_rowBuffer;
				for (int x = 0; x < w; ++x)
					d[x * 2] = d[x * 2 + 1] = s[x];
				memcpy(d + w2, d, w2 * 2);
				P96RenderInfo ri = { _rowBuffer, (WORD)(w2 * 2), 0, kRGBFB_R5G6B5 };
				p96WritePixelArray(_p96Base, &ri, 0, 0, rp, bx + r.left * 2, dy, w2, 2);
			} else {
				const uint16 *s = (const uint16 *)_pixels + y * _width + r.left;
				uint32 *d = (uint32 *)_rowBuffer;
				toARGB(s, d, w);
				for (int x = w - 1; x >= 0; --x)
					d[x * 2] = d[x * 2 + 1] = d[x];
				WritePixelArray(_rowBuffer, 0, 0, w2 * 4, rp, bx + r.left * 2, dy, w2, 1, RECTFMT_ARGB);
				WritePixelArray(_rowBuffer, 0, 0, w2 * 4, rp, bx + r.left * 2, dy + 1, w2, 1, RECTFMT_ARGB);
			}
		}
	}

	static void toARGB(const uint16 *s, uint32 *d, int w) {
		for (int x = 0; x < w; ++x) {
			const uint32 c = s[x];
			const uint32 r = (c >> 11) & 0x1f, g = (c >> 5) & 0x3f, b = c & 0x1f;
			d[x] = (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
		}
	}

	struct Library *_p96Base = nullptr;
	bool _ownCgx = false;
	int _screenWidth = 640;
	int _screenHeight = 480;

	struct Window *_window = nullptr;
	bool _pointerHidden = false;

	int _width = 0;
	int _height = 0;
	int _bpp = 1;
	int _scale = 1;
	byte *_pixels = nullptr;
	byte *_rowBuffer = nullptr;

	ULONG _cTable[256] = {};
	bool _paletteChanged = true;

	Graphics::Surface _surface;
};

} // anonymous namespace

AmigaOS3Display *createWindowDisplay() {
	WindowDisplay *display = new WindowDisplay();
	if (!display->init()) {
		delete display;
		return nullptr;
	}
	return display;
}
