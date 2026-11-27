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

// RTG output (CyberGraphX or Picasso96 through its CyberGraphX API): one
// 8-bit Intuition screen per picture size, written directly in video memory.
// Screens are kept open, so switching between the game and the overlay is a
// ScreenToFront(). Without cybergraphics.library (AGA), the picture goes
// through WriteChunkyPixels() from a shadow buffer.

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include <exec/memory.h>
#include <graphics/displayinfo.h>
#include <graphics/modeid.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/cybergraphics.h>

#include "backends/graphics/amigaos3/amigaos3-display.h"
#include "common/array.h"
#include "common/debug.h"
#include "common/textconsole.h"

struct Library *CyberGfxBase = nullptr;

namespace {

struct RtgScreen {
	int width = 0;		// picture size
	int height = 0;
	int xOffset = 0;	// picture position on the screen (centred)
	int yOffset = 0;
	struct Screen *screen = nullptr;
	struct Window *window = nullptr;
	byte *shadow = nullptr;		// AGA: chunky copy for WriteChunkyPixels()
	ULONG palette[2 + 256 * 3] = {};
};

class RtgDisplay final : public AmigaOS3Display {
public:
	RtgDisplay() {
		CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 41);
		if (!CyberGfxBase)
			warning("cybergraphics.library 41 not found: using WriteChunkyPixels()");
	}

	~RtgDisplay() override {
		for (uint i = 0; i < _screens.size(); ++i)
			closeScreen(_screens[i]);
		_screens.clear();

		if (CyberGfxBase) {
			CloseLibrary(CyberGfxBase);
			CyberGfxBase = nullptr;
		}
	}

	const char *getName() const override { return CyberGfxBase ? "RTG" : "AGA (WriteChunkyPixels)"; }

	bool setMode(int width, int height, int bytesPerPixel) override {
		if (bytesPerPixel != 1)
			return false;

		for (uint i = 0; i < _screens.size(); ++i) {
			if (_screens[i]->width == width && _screens[i]->height == height) {
				show(_screens[i]);
				return true;
			}
		}

		RtgScreen *s = openScreen(width, height);
		if (!s)
			return false;

		_screens.push_back(s);
		show(s);
		return true;
	}

	// kept until the next unlockBuffer(): loaded once the picture drawn for it
	// is in the bitmap, not before (old picture + new palette = garbage)
	void setPalette(const byte *colors, uint start, uint num) override {
		if (num == 0)
			return;
		memcpy(_palette + start * 3, colors, num * 3);
		if (_palStart >= _palEnd) {
			_palStart = start;
			_palEnd = start + num;
		} else {
			_palStart = MIN<int>(_palStart, start);
			_palEnd = MAX<int>(_palEnd, start + num);
		}
	}

	void loadPalette() {
		if (!_current || _palStart >= _palEnd)
			return;

		const uint num = _palEnd - _palStart;
		ULONG *table = _current->palette;
		table[0] = (num << 16) | _palStart;
		for (uint i = 0; i < num * 3; ++i)
			table[1 + i] = (ULONG)_palette[_palStart * 3 + i] * 0x01010101UL;
		table[1 + num * 3] = 0;

		LoadRGB32(&_current->screen->ViewPort, table);
		_palStart = _palEnd = 0;
	}

	Graphics::Surface *lockBuffer() override {
		if (!_current)
			return nullptr;

		if (_current->shadow) {
			_surface.init(_current->width, _current->height, _current->width,
						  _current->shadow, Graphics::PixelFormat::createFormatCLUT8());
			return &_surface;
		}

		ULONG base = 0, bpr = 0;
		_lockHandle = LockBitMapTags(_current->screen->RastPort.BitMap,
									 LBMI_BASEADDRESS, (ULONG)&base,
									 LBMI_BYTESPERROW, (ULONG)&bpr,
									 TAG_DONE);
		if (!_lockHandle)
			return nullptr;

		byte *pixels = (byte *)base + _current->yOffset * bpr + _current->xOffset;
		_surface.init(_current->width, _current->height, bpr, pixels,
					  Graphics::PixelFormat::createFormatCLUT8());
		return &_surface;
	}

	void unlockBuffer(const Common::Rect *rects, int count) override {
		if (!_current)
			return;

		if (_current->shadow) {
			struct RastPort *rp = &_current->screen->RastPort;
			for (int i = 0; i < count; ++i) {
				const Common::Rect &r = rects[i];
				if (r.isEmpty())
					continue;
				WriteChunkyPixels(rp,
								  _current->xOffset + r.left, _current->yOffset + r.top,
								  _current->xOffset + r.right - 1, _current->yOffset + r.bottom - 1,
								  _current->shadow + r.top * _current->width + r.left,
								  _current->width);
			}
			loadPalette();
			return;
		}

		if (_lockHandle) {
			UnLockBitMap(_lockHandle);
			_lockHandle = nullptr;
		}
		loadPalette();
	}

	struct MsgPort *getIDCMPPort() const override { return AmigaOS3Intuition::getPort(); }

	bool isFront() const override {
		return _current && IntuitionBase->FirstScreen == _current->screen;
	}

private:
	static ULONG findModeID(int width, int height, int &modeWidth, int &modeHeight) {
		ULONG modeID = INVALID_ID;

		if (CyberGfxBase) {
			modeID = BestCModeIDTags(CYBRBIDTG_NominalWidth, width,
									 CYBRBIDTG_NominalHeight, height,
									 CYBRBIDTG_Depth, 8,
									 TAG_DONE);
			if (modeID != INVALID_ID) {
				modeWidth = GetCyberIDAttr(CYBRIDATTR_WIDTH, modeID);
				modeHeight = GetCyberIDAttr(CYBRIDATTR_HEIGHT, modeID);
				if (modeWidth >= width && modeHeight >= height)
					return modeID;
			}
			modeID = INVALID_ID;
		}

		modeID = BestModeID(BIDTAG_NominalWidth, width,
							BIDTAG_NominalHeight, height,
							BIDTAG_Depth, 8,
							TAG_DONE);
		if (modeID == INVALID_ID)
			return INVALID_ID;

		struct DimensionInfo dims;
		if (!GetDisplayInfoData(nullptr, (UBYTE *)&dims, sizeof(dims), DTAG_DIMS, modeID))
			return INVALID_ID;

		modeWidth = dims.Nominal.MaxX - dims.Nominal.MinX + 1;
		modeHeight = dims.Nominal.MaxY - dims.Nominal.MinY + 1;
		if (modeWidth < width)
			modeWidth = width;
		if (modeHeight < height)
			modeHeight = height;
		return modeID;
	}

	RtgScreen *openScreen(int width, int height) {
		int modeWidth = width, modeHeight = height;
		const ULONG modeID = findModeID(width, height, modeWidth, modeHeight);
		if (modeID == INVALID_ID) {
			warning("No 8-bit screen mode for %dx%d", width, height);
			return nullptr;
		}

		RtgScreen *s = new RtgScreen();
		s->width = width;
		s->height = height;
		s->xOffset = (modeWidth - width) / 2;
		s->yOffset = (modeHeight - height) / 2;

		s->screen = OpenScreenTags(nullptr,
			SA_DisplayID, modeID,
			SA_Width, modeWidth,
			SA_Height, modeHeight,
			SA_Depth, 8,
			SA_Quiet, TRUE,
			SA_ShowTitle, FALSE,
			SA_Draggable, FALSE,
			SA_Exclusive, TRUE,
			SA_Type, CUSTOMSCREEN,
			SA_Title, (ULONG)"ScummVM",
			TAG_DONE);
		if (!s->screen) {
			warning("OpenScreen %dx%d (mode %08lx) failed", modeWidth, modeHeight, modeID);
			delete s;
			return nullptr;
		}

		s->window = AmigaOS3Intuition::openWindow(s->screen);
		if (!s->window) {
			closeScreen(s);
			return nullptr;
		}

		const bool isRtg = CyberGfxBase && GetCyberMapAttr(s->screen->RastPort.BitMap, CYBRMATTR_ISCYBERGFX);
		if (!isRtg) {
			s->shadow = (byte *)AllocVec(width * height, MEMF_ANY | MEMF_CLEAR);
			if (!s->shadow) {
				closeScreen(s);
				return nullptr;
			}
		}

		return s;
	}

	static void closeScreen(RtgScreen *s) {
		if (s->window)
			AmigaOS3Intuition::closeWindow(s->window);
		if (s->screen)
			CloseScreen(s->screen);
		if (s->shadow)
			FreeVec(s->shadow);
		delete s;
	}

	void show(RtgScreen *s) {
		_current = s;
		ScreenToFront(s->screen);
		ActivateWindow(s->window);
	}

	Common::Array<RtgScreen *> _screens;
	RtgScreen *_current = nullptr;
	byte _palette[256 * 3] = {};
	int _palStart = 0;			// entries changed since the last picture
	int _palEnd = 0;
	APTR _lockHandle = nullptr;
	Graphics::Surface _surface;
};

} // anonymous namespace

AmigaOS3Display *createRtgDisplay() {
	return new RtgDisplay();
}
