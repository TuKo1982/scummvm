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

#ifndef BACKEND_EVENTS_AMIGAOS3_H
#define BACKEND_EVENTS_AMIGAOS3_H

#include "common/events.h"
#include "common/queue.h"

class AmigaOS3GraphicsManager;
class OSystem_AmigaOS3;

/**
 * Keyboard and mouse from the IDCMP port shared by the backend's windows.
 * The mouse is read as deltas (DELTAMOVE): the pointer is drawn by the
 * graphics manager, on any screen mode and in any video path (RTG or SAGA).
 */
class AmigaOS3EventSource : public Common::EventSource {
public:
	AmigaOS3EventSource();

	bool pollEvent(Common::Event &event) override;

	void setGraphicsManager(AmigaOS3GraphicsManager *graphicsManager) { _graphicsManager = graphicsManager; }

private:
	void handleRawKey(uint16 code, uint16 qualifier, void *iaddress);
	void handleMouseButton(uint16 code);
	void pushMouseEvent(Common::EventType type);

	OSystem_AmigaOS3 *_system = nullptr;
	AmigaOS3GraphicsManager *_graphicsManager = nullptr;

	Common::Queue<Common::Event> _queue;
	bool _quitSent = false;
	bool _toggleFullscreen = false;

	Common::KeyCode _rawToKeycode[128];
};

#endif
