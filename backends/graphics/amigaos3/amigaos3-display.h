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

#ifndef BACKENDS_GRAPHICS_AMIGAOS3_DISPLAY_H
#define BACKENDS_GRAPHICS_AMIGAOS3_DISPLAY_H

#include "common/rect.h"
#include "graphics/surface.h"

struct MsgPort;
struct Screen;
struct Window;

/**
 * A video output. The graphics manager renders the game (CLUT8) or the
 * overlay (RGB332, or R5G6B5 where supportsRGB565()) into the surface
 * returned by lockBuffer() and tells which rectangles changed in
 * unlockBuffer().
 */
class AmigaOS3Display {
public:
	virtual ~AmigaOS3Display() {}

	virtual const char *getName() const = 0;

	/** Shows a width x height picture of 1 (indexed) or 2 (R5G6B5) bytes per pixel. */
	virtual bool setMode(int width, int height, int bytesPerPixel) = 0;

	/** Pictures of 2 bytes per pixel (R5G6B5) are shown. */
	virtual bool supportsRGB565() const { return false; }

	/** A window on the Workbench: the mouse is read at absolute positions. */
	virtual bool isWindowed() const { return false; }

	/**
	 * Window: turns a pointer position relative to the window into picture
	 * coordinates (clamped). Returns true when it is over the picture.
	 */
	virtual bool pointerToPicture(int windowX, int windowY, int &x, int &y) { return false; }

	/** Window: it has been moved (IDCMP_CHANGEWINDOW). */
	virtual void windowMoved() {}

	/** RGB triplets (8 bits each) for entries start .. start + num - 1. */
	virtual void setPalette(const byte *colors, uint start, uint num) = 0;

	/** The width x height area to draw into (pixels may be video memory). */
	virtual Graphics::Surface *lockBuffer() = 0;
	virtual void unlockBuffer(const Common::Rect *rects, int count) = 0;

	/** IDCMP port of all the windows of this display. */
	virtual struct MsgPort *getIDCMPPort() const = 0;

	/** True when our screen is the visible one (the user may flip screens). */
	virtual bool isFront() const = 0;
};

/** Intuition screen + window helpers shared by the outputs. */
namespace AmigaOS3Intuition {

bool init();
void deinit();

struct MsgPort *getPort();

/** Opens a borderless backdrop window on screen, attached to the shared port. */
struct Window *openWindow(struct Screen *screen);

/** Opens a Workbench window with that inner size, attached to the shared port. */
struct Window *openWorkbenchWindow(int left, int top, int innerWidth, int innerHeight);

/** Hides Intuition's pointer in that window. */
void hidePointer(struct Window *window);
void closeWindow(struct Window *window);

} // namespace AmigaOS3Intuition

AmigaOS3Display *createRtgDisplay();
/** numBuffers: 1 = direct, 2 = double, 3 = triple buffering; pixelBits: 8 or 16 */
AmigaOS3Display *createSagaDisplay(int numBuffers, int pixelBits);
/** A window on the Workbench screen; nullptr when the Workbench is not true colour. */
AmigaOS3Display *createWindowDisplay();
/** A Workbench window shown through the SAGA picture-in-picture; nullptr without SAGA. */
AmigaOS3Display *createPipDisplay();

/** True on a Vampire (68080 + SAGA). */
bool amigaos3HasSaga();

#endif
