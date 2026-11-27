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

#define FORBIDDEN_SYMBOL_EXCEPTION_memcpy
#define FORBIDDEN_SYMBOL_EXCEPTION_memset

#include "backends/graphics/amigaos3/amigaos3-graphics.h"

#include "backends/graphics/amigaos3/amigaos3-display.h"
#include "common/config-manager.h"
#include "common/debug.h"
#include "common/system.h"
#include "common/textconsole.h"
#include "engines/engine.h"

static const Graphics::PixelFormat PIXELFORMAT_CLUT8 = Graphics::PixelFormat::createFormatCLUT8();
static const Graphics::PixelFormat PIXELFORMAT_RGB332 = Graphics::PixelFormat(1, 3, 3, 2, 0, 5, 2, 0, 0);
static const Graphics::PixelFormat PIXELFORMAT_RGB565 = Graphics::PixelFormat(2, 5, 6, 5, 0, 11, 5, 0, 0);

static inline byte toRGB332(byte r, byte g, byte b) {
	return (r & 0xe0) | ((g & 0xe0) >> 3) | (b >> 6);
}

static inline uint16 toRGB565(byte r, byte g, byte b) {
	return ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
}

// copies a rectangle between two surfaces of the same size and format
static void copyRect(Graphics::Surface &dst, const Graphics::Surface &src, const Common::Rect &r) {
	const int bpp = src.format.bytesPerPixel;
	const int w = r.width() * bpp;
	int h = r.height();
	if (w <= 0 || h <= 0)
		return;

	const byte *s = (const byte *)src.getBasePtr(r.left, r.top);
	byte *d = (byte *)dst.getBasePtr(r.left, r.top);

	if (w == src.pitch && w == dst.pitch) {
		memcpy(d, s, w * h);
		return;
	}

	while (h--) {
		memcpy(d, s, w);
		s += src.pitch;
		d += dst.pitch;
	}
}

AmigaOS3GraphicsManager::AmigaOS3GraphicsManager() {
	if (!AmigaOS3Intuition::init())
		error("Cannot allocate the IDCMP port");

	ConfMan.registerDefault("amiga_video", "auto");
	_video = ConfMan.get("amiga_video");

	ConfMan.registerDefault("amiga_buffering", "triple");
	const Common::String buffering = ConfMan.get("amiga_buffering");
	_numBuffers = buffering == "direct" ? 1 : buffering == "double" ? 2 : 3;

	// SAGA screen pixels: 16 (R5G6B5, palette converted in software) or 8 (CLUT8)
	ConfMan.registerDefault("amiga_saga_pixels", "16");
	_sagaPixels = ConfMan.get("amiga_saga_pixels") == "8" ? 8 : 16;

	// the launcher in a Workbench window, games full screen
	ConfMan.registerDefault("amiga_gui_window", true);
	_guiWindow = ConfMan.getBool("amiga_gui_window");
	ConfMan.registerDefault("fullscreen", true);
	_fullscreen = ConfMan.getBool("fullscreen");

	if (_guiWindow || !_fullscreen) {
		_display = createWindowedDisplay();
		_windowPossible = _display != nullptr;
		_windowed = _windowPossible;
	}
	if (!_display)
		_display = createFullScreenDisplay();

	memset(_gamePalette, 0, sizeof(_gamePalette));
	memset(_cursorPalette, 0, sizeof(_cursorPalette));
	memset(_gameToOverlay, 0, sizeof(_gameToOverlay));

	// the overlay palette is RGB332 itself
	for (int i = 0; i < 256; ++i) {
		_overlayPalette[i * 3 + 0] = ((i >> 5) & 7) * 255 / 7;
		_overlayPalette[i * 3 + 1] = ((i >> 2) & 7) * 255 / 7;
		_overlayPalette[i * 3 + 2] = (i & 3) * 255 / 3;
	}

	memset(_gameToOverlay16, 0, sizeof(_gameToOverlay16));
	_overlayFormat = _windowed ? PIXELFORMAT_RGB565 : PIXELFORMAT_RGB332;
	_overlaySurface.create(kOverlayWidth, kOverlayHeight, _overlayFormat);
	memset(_overlaySurface.getPixels(), 0, _overlaySurface.pitch * _overlaySurface.h);

	_gameSurface.create(320, 200, PIXELFORMAT_CLUT8);
	memset(_gameSurface.getPixels(), 0, _gameSurface.pitch * _gameSurface.h);
}

AmigaOS3GraphicsManager::~AmigaOS3GraphicsManager() {
	delete _display;
	_display = nullptr;

	AmigaOS3Intuition::deinit();

	_gameSurface.free();
	_overlaySurface.free();
	_cursorSurface.free();
	_cursorOverlay.free();
	delete[] _cursorMask;
}

// amiga_window: pip (SAGA picture-in-picture, Vampire) or p96 (copied through the graphics driver)
AmigaOS3Display *AmigaOS3GraphicsManager::createWindowedDisplay() {
	ConfMan.registerDefault("amiga_window", "pip");
	AmigaOS3Display *display = nullptr;
	if (ConfMan.get("amiga_window") != "p96")
		display = createPipDisplay();
	if (!display)
		display = createWindowDisplay();
	return display;
}

void AmigaOS3GraphicsManager::windowMoved() {
	if (_display)
		_display->windowMoved();
}

AmigaOS3Display *AmigaOS3GraphicsManager::createFullScreenDisplay() {
	AmigaOS3Display *display = nullptr;
	if (_video == "saga" || (_video != "rtg" && amigaos3HasSaga()))
		display = createSagaDisplay(_numBuffers, _sagaPixels);
	if (!display)
		display = createRtgDisplay();
	return display;
}

void AmigaOS3GraphicsManager::toggleFullscreen() {
	if (!_windowPossible)
		return;

	if (g_engine) {
		_fullscreen = !_fullscreen;
	} else if (_windowed) {
		_guiWindow = false;
		_fullscreen = true;
	} else {
		_guiWindow = true;
	}
	applyDisplayMode();
}

bool AmigaOS3GraphicsManager::wantWindow() const {
	if (!g_engine)
		return _guiWindow || !_fullscreen;
	return !_fullscreen;
}

// between the window and full screen; the overlay format follows
void AmigaOS3GraphicsManager::applyDisplayMode() {
	bool window = wantWindow();
	if (window == _windowed)
		return;

	delete _display;
	_display = nullptr;

	if (window) {
		_display = createWindowedDisplay();
		if (!_display) {
			_windowPossible = false;
			window = false;
		} else {
			_windowPossible = true;
		}
	}
	if (!_display)
		_display = createFullScreenDisplay();
	_windowed = window;

	const Graphics::PixelFormat format = _windowed ? PIXELFORMAT_RGB565 : PIXELFORMAT_RGB332;
	if (format != _overlayFormat) {
		_overlayFormat = format;
		_overlaySurface.create(kOverlayWidth, kOverlayHeight, _overlayFormat);
		memset(_overlaySurface.getPixels(), 0, _overlaySurface.pitch * _overlaySurface.h);
	}

	++_screenChangeID;
	_modeChanged = true;
	_cursorOverlayDirty = true;
	_cursorChanged = true;
	invalidateAll();
}

struct MsgPort *AmigaOS3GraphicsManager::getIDCMPPort() const {
	return _display ? _display->getIDCMPPort() : nullptr;
}

bool AmigaOS3GraphicsManager::hasFeature(OSystem::Feature f) const {
	switch (f) {
	case OSystem::kFeatureCursorPalette:
		// used for the overlay cursor (converted to the overlay format)
		return true;
	case OSystem::kFeatureFullscreenMode:
		return _windowPossible;
	default:
		return false;
	}
}

void AmigaOS3GraphicsManager::setFeatureState(OSystem::Feature f, bool enable) {
	if (f != OSystem::kFeatureFullscreenMode || !_windowPossible)
		return;

	_fullscreen = enable;
	if (!_inTransaction)
		applyDisplayMode();
}

bool AmigaOS3GraphicsManager::getFeatureState(OSystem::Feature f) const {
	switch (f) {
	case OSystem::kFeatureCursorPalette:
		return true;
	case OSystem::kFeatureFullscreenMode:
		return _fullscreen;
	default:
		return false;
	}
}

void AmigaOS3GraphicsManager::beginGFXTransaction() {
	_inTransaction = true;
	_pendingWidth = _gameSurface.w;
	_pendingHeight = _gameSurface.h;
	_pendingFormatError = false;
}

OSystem::TransactionError AmigaOS3GraphicsManager::endGFXTransaction() {
	_inTransaction = false;

	int error = OSystem::kTransactionSuccess;

	if (_pendingFormatError)
		error |= OSystem::kTransactionFormatNotSupported;

	applyDisplayMode();

	if (_pendingWidth <= 0 || _pendingHeight <= 0 || _pendingWidth > 1024 || _pendingHeight > 768) {
		error |= OSystem::kTransactionSizeChangeFailed;
		return (OSystem::TransactionError)error;
	}

	if (_pendingWidth != _gameSurface.w || _pendingHeight != _gameSurface.h) {
		_gameSurface.create(_pendingWidth, _pendingHeight, PIXELFORMAT_CLUT8);
		memset(_gameSurface.getPixels(), 0, _gameSurface.pitch * _gameSurface.h);

		++_screenChangeID;
		if (!_overlayVisible) {
			_modeChanged = true;
			clampMouse();
		}
		invalidateAll();
	}

	return (OSystem::TransactionError)error;
}

void AmigaOS3GraphicsManager::initSize(uint width, uint height, const Graphics::PixelFormat *format) {
	if (format && *format != PIXELFORMAT_CLUT8)
		_pendingFormatError = true;

	if (width == 0 || height == 0) {
		width = 320;
		height = 200;
	}

	_pendingWidth = width;
	_pendingHeight = height;

	if (!_inTransaction) {
		beginGFXTransaction();
		_pendingWidth = width;
		_pendingHeight = height;
		endGFXTransaction();
	}
}

void AmigaOS3GraphicsManager::setPalette(const byte *colors, uint start, uint num) {
	if (num == 0)
		return;

	memcpy(&_gamePalette[start * 3], colors, num * 3);

	for (uint i = start; i < start + num; ++i) {
		const byte *c = &_gamePalette[i * 3];
		_gameToOverlay[i] = toRGB332(c[0], c[1], c[2]);
		_gameToOverlay16[i] = toRGB565(c[0], c[1], c[2]);
	}

	if (!_overlayVisible) {
		if (!_paletteDirty) {
			_paletteDirtyStart = start;
			_paletteDirtyEnd = start + num;
		} else {
			_paletteDirtyStart = MIN<uint>(_paletteDirtyStart, start);
			_paletteDirtyEnd = MAX<uint>(_paletteDirtyEnd, start + num);
		}
		_paletteDirty = true;
	}

	// a CLUT8 cursor shown on the overlay uses the game palette when no cursor palette is set
	_cursorOverlayDirty = true;
}

void AmigaOS3GraphicsManager::grabPalette(byte *colors, uint start, uint num) const {
	memcpy(colors, &_gamePalette[start * 3], num * 3);
}

void AmigaOS3GraphicsManager::addDirtyRect(const Common::Rect &r) {
	if (_fullRedraw || r.isEmpty())
		return;

	for (uint i = 0; i < _dirtyRects.size(); ++i) {
		if (_dirtyRects[i].contains(r))
			return;
		if (r.contains(_dirtyRects[i])) {
			_dirtyRects[i] = r;
			return;
		}
	}

	if (_dirtyRects.size() >= kMaxDirtyRects) {
		invalidateAll();
		return;
	}

	_dirtyRects.push_back(r);
}

void AmigaOS3GraphicsManager::copyRectToScreen(const void *buf, int pitch, int x, int y, int w, int h) {
	_gameSurface.copyRectToSurface(buf, pitch, x, y, w, h);

	if (!_overlayVisible)
		addDirtyRect(Common::Rect(x, y, x + w, y + h));
}

Graphics::Surface *AmigaOS3GraphicsManager::lockScreen() {
	return &_gameSurface;
}

void AmigaOS3GraphicsManager::unlockScreen() {
	if (!_overlayVisible)
		invalidateAll();
}

void AmigaOS3GraphicsManager::fillScreen(uint32 col) {
	memset(_gameSurface.getPixels(), col, _gameSurface.pitch * _gameSurface.h);

	if (!_overlayVisible)
		invalidateAll();
}

void AmigaOS3GraphicsManager::fillScreen(const Common::Rect &r, uint32 col) {
	Common::Rect clipped = r;
	clipped.clip(Common::Rect(_gameSurface.w, _gameSurface.h));
	if (clipped.isEmpty())
		return;

	_gameSurface.fillRect(clipped, col);

	if (!_overlayVisible)
		addDirtyRect(clipped);
}

void AmigaOS3GraphicsManager::setShakePos(int shakeXOffset, int shakeYOffset) {
	if (_shakeX != shakeXOffset || _shakeY != shakeYOffset) {
		_shakeX = shakeXOffset;
		_shakeY = shakeYOffset;
		if (!_overlayVisible)
			invalidateAll();
	}
}

void AmigaOS3GraphicsManager::buildOverlayCursor() {
	const int w = _cursorSurface.w;
	const int h = _cursorSurface.h;

	if (_cursorOverlay.w != w || _cursorOverlay.h != h || _cursorOverlay.format != _overlayFormat)
		_cursorOverlay.create(w, h, _overlayFormat);

	const Graphics::PixelFormat &from = _cursorSurface.format;
	const bool to16 = _overlayFormat.bytesPerPixel == 2;

	for (int i = 0; i < w * h; ++i) {
		byte r, g, b;
		if (from.bytesPerPixel == 2) {
			from.colorToRGB(((const uint16 *)_cursorSurface.getPixels())[i], r, g, b);
		} else {
			const byte c = ((const byte *)_cursorSurface.getPixels())[i];
			if (from == PIXELFORMAT_RGB332) {
				from.colorToRGB(c, r, g, b);
			} else {
				// the GUI cursor comes with its own palette
				r = _cursorPalette[c * 3 + 0];
				g = _cursorPalette[c * 3 + 1];
				b = _cursorPalette[c * 3 + 2];
			}
		}
		if (to16)
			((uint16 *)_cursorOverlay.getPixels())[i] = toRGB565(r, g, b);
		else
			((byte *)_cursorOverlay.getPixels())[i] = toRGB332(r, g, b);
	}

	_cursorOverlayDirty = false;
}

void AmigaOS3GraphicsManager::drawCursor(Graphics::Surface &dst, const Common::Rect &dstRect) {
	const bool onOverlay = _overlayVisible;
	if (onOverlay && _cursorOverlayDirty)
		buildOverlayCursor();

	// the game shows the cursor indices as they are (a 16-bit cursor only on the overlay)
	if (!onOverlay && _cursorSurface.format.bytesPerPixel != 1)
		return;
	const Graphics::Surface &colors = onOverlay ? _cursorOverlay : _cursorSurface;

	// the cursor rectangle before clipping
	const int cx = _mouseX - _cursorHotspotX;
	const int cy = _mouseY - _cursorHotspotY;

	const int w = dstRect.width();
	const int h = dstRect.height();
	const int sx = dstRect.left - cx;
	const int sy = dstRect.top - cy;

	for (int y = 0; y < h; ++y) {
		const byte *mask = _cursorMask + (sy + y) * _cursorSurface.w + sx;

		if (colors.format.bytesPerPixel == 2) {
			const uint16 *col = (const uint16 *)colors.getBasePtr(sx, sy + y);
			uint16 *d = (uint16 *)dst.getBasePtr(dstRect.left, dstRect.top + y);
			for (int x = 0; x < w; ++x) {
				if (mask[x])
					d[x] = col[x];
			}
		} else {
			const byte *col = (const byte *)colors.getBasePtr(sx, sy + y);
			byte *d = (byte *)dst.getBasePtr(dstRect.left, dstRect.top + y);
			for (int x = 0; x < w; ++x) {
				if (mask[x])
					d[x] = col[x];
			}
		}
	}
}

void AmigaOS3GraphicsManager::updateScreen() {
	if (!_display)
		return;

	// no game: the launcher's empty 320x200 screen is not worth a window of its own
	if (_windowed && !g_engine && !_overlayVisible)
		return;

	const Graphics::Surface &src = currentSource();

	if (_modeChanged) {
		if (!_display->setMode(src.w, src.h, src.format.bytesPerPixel))
			error("No video mode for %dx%d", src.w, src.h);

		_modeChanged = false;
		_paletteDirty = true;
		_paletteDirtyStart = 0;
		_paletteDirtyEnd = 256;
		_cursorDrawnRect = Common::Rect();
		invalidateAll();
	}

	if (!_display->isFront()) {
		// nothing visible to update; redraw everything once we are back
		invalidateAll();
		_paletteDirty = true;
		_paletteDirtyStart = 0;
		_paletteDirtyEnd = 256;
		_display->unlockBuffer(nullptr, 0);
		return;
	}

	// the display shows the palette with the next picture (unlockBuffer)
	const bool paletteChanged = _paletteDirty;
	if (_paletteDirty) {
		if (_overlayVisible)
			_display->setPalette(_overlayPalette, 0, 256);
		else
			_display->setPalette(&_gamePalette[_paletteDirtyStart * 3], _paletteDirtyStart,
								 _paletteDirtyEnd - _paletteDirtyStart);
		_paletteDirty = false;
	}

	const Common::Rect bounds(src.w, src.h);

	Common::Rect cursorRect;
	if (_cursorVisible && _cursorSurface.getPixels()) {
		cursorRect = Common::Rect(_mouseX - _cursorHotspotX, _mouseY - _cursorHotspotY,
								  _mouseX - _cursorHotspotX + _cursorSurface.w,
								  _mouseY - _cursorHotspotY + _cursorSurface.h);
		cursorRect.clip(bounds);
	}

	const bool cursorMoved = _cursorChanged || cursorRect != _cursorDrawnRect;

	if (!_fullRedraw && _dirtyRects.empty() && !cursorMoved) {
		if (paletteChanged)
			_display->unlockBuffer(nullptr, 0);	// palette only
		return;
	}

	Graphics::Surface *dst = _display->lockBuffer();
	if (!dst)
		return;

	Common::Rect flushRects[kMaxDirtyRects + 3];
	int flushCount = 0;
	bool redrawCursor = cursorMoved;

	const bool shaken = !_overlayVisible && (_shakeX != 0 || _shakeY != 0);

	if (_fullRedraw) {
		if (!shaken || src.format.bytesPerPixel != 1) {
			copyRect(*dst, src, bounds);
		} else {
			// whole picture moved by the shake offset, uncovered area black
			for (int y = 0; y < src.h; ++y) {
				byte *d = (byte *)dst->getBasePtr(0, y);
				const int sy = y - _shakeY;
				if (sy < 0 || sy >= src.h) {
					memset(d, 0, src.w);
					continue;
				}
				const byte *s = (const byte *)src.getBasePtr(0, sy);
				if (_shakeX >= 0) {
					const int n = MIN<int>(_shakeX, src.w);
					memset(d, 0, n);
					memcpy(d + n, s, src.w - n);
				} else {
					const int n = MIN<int>(-_shakeX, src.w);
					memcpy(d, s + n, src.w - n);
					memset(d + src.w - n, 0, n);
				}
			}
		}
		flushRects[flushCount++] = bounds;
		redrawCursor = true;
	} else {
		for (uint i = 0; i < _dirtyRects.size(); ++i) {
			Common::Rect r = _dirtyRects[i];
			r.clip(bounds);
			if (r.isEmpty())
				continue;
			copyRect(*dst, src, r);
			flushRects[flushCount++] = r;
			if (r.intersects(cursorRect))
				redrawCursor = true;
		}

		// erase the cursor where it was
		if (cursorMoved && !_cursorDrawnRect.isEmpty()) {
			copyRect(*dst, src, _cursorDrawnRect);
			flushRects[flushCount++] = _cursorDrawnRect;
		}
	}

	if (redrawCursor && !cursorRect.isEmpty()) {
		drawCursor(*dst, cursorRect);
		if (!_fullRedraw)
			flushRects[flushCount++] = cursorRect;
	}

	_display->unlockBuffer(flushRects, flushCount);

	_cursorDrawnRect = cursorRect;
	_cursorChanged = false;
	_dirtyRects.clear();
	_fullRedraw = false;
}

Graphics::PixelFormat AmigaOS3GraphicsManager::getOverlayFormat() const {
	return _overlayFormat;
}

void AmigaOS3GraphicsManager::showOverlay(bool inGUI) {
	if (_overlayVisible)
		return;

	// keep the pointer at the same place on the screen
	if (_gameSurface.w > 0 && _gameSurface.h > 0) {
		_mouseX = _mouseX * kOverlayWidth / _gameSurface.w;
		_mouseY = _mouseY * kOverlayHeight / _gameSurface.h;
	}

	_overlayVisible = true;
	_modeChanged = true;
	_cursorOverlayDirty = true;
	clampMouse();
	invalidateAll();
}

void AmigaOS3GraphicsManager::hideOverlay() {
	if (!_overlayVisible)
		return;

	_mouseX = _mouseX * _gameSurface.w / kOverlayWidth;
	_mouseY = _mouseY * _gameSurface.h / kOverlayHeight;

	_overlayVisible = false;
	_modeChanged = true;
	clampMouse();
	invalidateAll();
}

void AmigaOS3GraphicsManager::clearOverlay() {
	// the game picture as background, doubled when it fits
	const Graphics::Surface &game = _gameSurface;
	const bool upscale = kOverlayWidth / game.w >= 2 && kOverlayHeight / game.h >= 2;
	const int w = MIN<int>(upscale ? game.w * 2 : game.w, kOverlayWidth);
	const int h = MIN<int>(upscale ? game.h * 2 : game.h, kOverlayHeight);
	const int xOffset = (kOverlayWidth - w) / 2;
	const int yOffset = (kOverlayHeight - h) / 2;

	memset(_overlaySurface.getPixels(), 0, _overlaySurface.pitch * _overlaySurface.h);

	for (int y = 0; y < h; ++y) {
		const byte *s = (const byte *)game.getBasePtr(0, upscale ? y / 2 : y);

		if (_overlayFormat.bytesPerPixel == 2) {
			uint16 *d = (uint16 *)_overlaySurface.getBasePtr(xOffset, yOffset + y);
			if (upscale && (y & 1)) {
				// the same as the row above
				memcpy(d, (const byte *)d - _overlaySurface.pitch, w * 2);
			} else if (upscale) {
				uint32 *d2 = (uint32 *)d;
				for (int x = 0; x < w / 2; ++x)
					d2[x] = _gameToOverlay16[s[x]] * 0x10001U;
			} else {
				for (int x = 0; x < w; ++x)
					d[x] = _gameToOverlay16[s[x]];
			}
			continue;
		}

		byte *d = (byte *)_overlaySurface.getBasePtr(xOffset, yOffset + y);

		if (upscale) {
			for (int x = 0; x < w / 2; ++x) {
				const byte c = _gameToOverlay[s[x]];
				d[x * 2] = c;
				d[x * 2 + 1] = c;
			}
		} else {
			for (int x = 0; x < w; ++x)
				d[x] = _gameToOverlay[s[x]];
		}
	}

	if (_overlayVisible)
		invalidateAll();
}

void AmigaOS3GraphicsManager::grabOverlay(Graphics::Surface &surface) const {
	assert(surface.w >= _overlaySurface.w);
	assert(surface.h >= _overlaySurface.h);
	assert(surface.format.bytesPerPixel == _overlaySurface.format.bytesPerPixel);

	surface.copyRectToSurface(_overlaySurface, 0, 0, Common::Rect(_overlaySurface.w, _overlaySurface.h));
}

void AmigaOS3GraphicsManager::copyRectToOverlay(const void *buf, int pitch, int x, int y, int w, int h) {
	_overlaySurface.copyRectToSurface(buf, pitch, x, y, w, h);

	if (_overlayVisible)
		addDirtyRect(Common::Rect(x, y, x + w, y + h));
}

bool AmigaOS3GraphicsManager::showMouse(bool visible) {
	const bool last = _cursorVisible;
	if (_cursorVisible != visible) {
		_cursorVisible = visible;
		_cursorChanged = true;
	}
	return last;
}

void AmigaOS3GraphicsManager::clampMouse() {
	const Graphics::Surface &src = currentSource();
	if (_mouseX < 0)
		_mouseX = 0;
	else if (_mouseX >= src.w)
		_mouseX = src.w - 1;
	if (_mouseY < 0)
		_mouseY = 0;
	else if (_mouseY >= src.h)
		_mouseY = src.h - 1;
}

void AmigaOS3GraphicsManager::warpMouse(int x, int y) {
	_mouseX = x;
	_mouseY = y;
	clampMouse();
}

bool AmigaOS3GraphicsManager::setMousePositionInWindow(int windowX, int windowY) {
	int x, y;
	const bool inside = _display && _display->pointerToPicture(windowX, windowY, x, y);
	if (_display) {
		_mouseX = x;
		_mouseY = y;
	}
	return inside;
}

void AmigaOS3GraphicsManager::updateMousePosition(int deltaX, int deltaY) {
	_mouseX += deltaX;
	_mouseY += deltaY;
	clampMouse();
}

void AmigaOS3GraphicsManager::setMouseCursor(const void *buf, uint w, uint h, int hotspotX, int hotspotY,
											 uint32 keycolor, const Graphics::PixelFormat *format,
											 const byte *mask, frac_t scaleX, frac_t scaleY) {
	if (w == 0 || h == 0 || buf == nullptr) {
		_cursorSurface.free();
		_cursorChanged = true;
		return;
	}

	if (format && format->bytesPerPixel != 1 && *format != PIXELFORMAT_RGB565) {
		return;
	}

	const Graphics::PixelFormat cursorFormat = format ? *format : PIXELFORMAT_CLUT8;
	if (_cursorSurface.w != (int16)w || _cursorSurface.h != (int16)h || _cursorSurface.format != cursorFormat) {
		_cursorSurface.create(w, h, cursorFormat);
		delete[] _cursorMask;
		_cursorMask = new byte[w * h];
	}

	memcpy(_cursorSurface.getPixels(), buf, w * h * cursorFormat.bytesPerPixel);

	// 1 = opaque: not the key colour, and not masked out
	for (uint i = 0; i < w * h; ++i) {
		const uint32 c = cursorFormat.bytesPerPixel == 2 ? ((const uint16 *)buf)[i] : ((const byte *)buf)[i];
		_cursorMask[i] = (mask ? mask[i] != 0 : c != keycolor) ? 1 : 0;
	}

	_cursorHotspotX = hotspotX;
	_cursorHotspotY = hotspotY;
	_cursorKeycolor = keycolor;
	_cursorOverlayDirty = true;
	_cursorChanged = true;
}

void AmigaOS3GraphicsManager::setCursorPalette(const byte *colors, uint start, uint num) {
	memcpy(&_cursorPalette[start * 3], colors, num * 3);
	_cursorOverlayDirty = true;
	if (_overlayVisible)
		_cursorChanged = true;
}
