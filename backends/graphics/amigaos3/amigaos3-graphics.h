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

#ifndef BACKENDS_GRAPHICS_AMIGAOS3_H
#define BACKENDS_GRAPHICS_AMIGAOS3_H

#include "backends/graphics/graphics.h"
#include "common/array.h"
#include "common/rect.h"
#include "common/str.h"
#include "graphics/surface.h"

class AmigaOS3Display;
struct MsgPort;

/**
 * After the native Atari backend: the game is CLUT8, the overlay is 640x480
 * RGB332 (fixed palette) full screen or R5G6B5 in a Workbench window, both
 * kept in Fast RAM and copied to the video output (RTG screen, SAGA chunky
 * plane or window) by changed rectangles only. The mouse pointer is drawn in
 * software on top. The launcher runs in a window, games full screen unless
 * the fullscreen setting is off.
 */
class AmigaOS3GraphicsManager final : public GraphicsManager {
public:
	AmigaOS3GraphicsManager();
	~AmigaOS3GraphicsManager() override;

	bool hasFeature(OSystem::Feature f) const override;
	void setFeatureState(OSystem::Feature f, bool enable) override;
	bool getFeatureState(OSystem::Feature f) const override;

	int getScreenChangeID() const override { return _screenChangeID; }

	void beginGFXTransaction() override;
	OSystem::TransactionError endGFXTransaction() override;

	void initSize(uint width, uint height, const Graphics::PixelFormat *format = nullptr) override;

	int16 getHeight() const override { return _gameSurface.h; }
	int16 getWidth() const override { return _gameSurface.w; }
	void setPalette(const byte *colors, uint start, uint num) override;
	void grabPalette(byte *colors, uint start, uint num) const override;
	void copyRectToScreen(const void *buf, int pitch, int x, int y, int w, int h) override;
	Graphics::Surface *lockScreen() override;
	void unlockScreen() override;
	void fillScreen(uint32 col) override;
	void fillScreen(const Common::Rect &r, uint32 col) override;
	void updateScreen() override;
	void setShakePos(int shakeXOffset, int shakeYOffset) override;
	void setFocusRectangle(const Common::Rect &rect) override {}
	void clearFocusRectangle() override {}

	void showOverlay(bool inGUI) override;
	void hideOverlay() override;
	bool isOverlayVisible() const override { return _overlayVisible; }
	Graphics::PixelFormat getOverlayFormat() const override;
	void clearOverlay() override;
	void grabOverlay(Graphics::Surface &surface) const override;
	void copyRectToOverlay(const void *buf, int pitch, int x, int y, int w, int h) override;
	int16 getOverlayHeight() const override { return kOverlayHeight; }
	int16 getOverlayWidth() const override { return kOverlayWidth; }

	bool showMouse(bool visible) override;
	void warpMouse(int x, int y) override;
	void setMouseCursor(const void *buf, uint w, uint h, int hotspotX, int hotspotY, uint32 keycolor,
						const Graphics::PixelFormat *format, const byte *mask, frac_t scaleX, frac_t scaleY) override;
	void setCursorPalette(const byte *colors, uint start, uint num) override;

	Common::Point getMousePosition() const { return Common::Point(_mouseX, _mouseY); }
	void updateMousePosition(int deltaX, int deltaY);
	/** Window: the pointer at that position in the window; false when off the picture. */
	bool setMousePositionInWindow(int windowX, int windowY);
	bool isWindowed() const { return _windowed; }
	/** Alt+Return: the launcher or the game between the window and full screen. */
	void toggleFullscreen();
	/** The window has been moved. */
	void windowMoved();

	struct MsgPort *getIDCMPPort() const;

private:
	enum {
		kOverlayWidth = 640,
		kOverlayHeight = 480,
		kMaxDirtyRects = 32
	};

	const Graphics::Surface &currentSource() const { return _overlayVisible ? _overlaySurface : _gameSurface; }

	void addDirtyRect(const Common::Rect &r);
	void invalidateAll() { _fullRedraw = true; _dirtyRects.clear(); }
	void clampMouse();
	void updateGameToOverlayLUT();
	void buildOverlayCursor();
	void drawCursor(Graphics::Surface &dst, const Common::Rect &dstRect);
	bool wantWindow() const;
	void applyDisplayMode();
	AmigaOS3Display *createFullScreenDisplay();
	AmigaOS3Display *createWindowedDisplay();

	AmigaOS3Display *_display = nullptr;
	bool _windowed = false;			// _display is the Workbench window
	bool _windowPossible = false;	// the Workbench is true colour
	bool _guiWindow = true;			// the launcher in a window
	bool _fullscreen = true;		// games full screen
	int _numBuffers = 3;
	int _sagaPixels = 16;
	Common::String _video;
	Graphics::PixelFormat _overlayFormat;

	// transaction state
	bool _inTransaction = false;
	int _pendingWidth = 0;
	int _pendingHeight = 0;
	bool _pendingFormatError = false;
	int _screenChangeID = 0;

	Graphics::Surface _gameSurface;
	Graphics::Surface _overlaySurface;
	bool _overlayVisible = false;
	bool _modeChanged = true;	// the display must be set up for currentSource()

	byte _gamePalette[256 * 3];
	byte _overlayPalette[256 * 3];
	byte _gameToOverlay[256];	// game palette index -> RGB332
	uint16 _gameToOverlay16[256];	// game palette index -> R5G6B5
	bool _paletteDirty = true;
	uint _paletteDirtyStart = 0;
	uint _paletteDirtyEnd = 256;

	int _shakeX = 0;
	int _shakeY = 0;

	Common::Array<Common::Rect> _dirtyRects;
	bool _fullRedraw = true;

	// mouse cursor
	int _mouseX = 0;
	int _mouseY = 0;
	bool _cursorVisible = false;
	bool _cursorChanged = true;
	Graphics::Surface _cursorSurface;	// as given: CLUT8 indices, RGB332 or R5G6B5
	Graphics::Surface _cursorOverlay;	// in the overlay format
	byte *_cursorMask = nullptr;		// 1 = opaque, one byte per pixel
	bool _cursorOverlayDirty = true;
	int _cursorHotspotX = 0;
	int _cursorHotspotY = 0;
	uint32 _cursorKeycolor = 0;
	byte _cursorPalette[256 * 3];
	Common::Rect _cursorDrawnRect;	// where the cursor was drawn last time (display coordinates)
};

#endif
