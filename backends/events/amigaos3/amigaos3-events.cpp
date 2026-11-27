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

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include <exec/types.h>
#include <devices/inputevent.h>
#include <intuition/intuition.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/keymap.h>

// intuition/intuition.h defines a few KEYCODE_ macros
#undef KEYCODE_Q
#undef KEYCODE_Z
#undef KEYCODE_X
#undef KEYCODE_V
#undef KEYCODE_B
#undef KEYCODE_N
#undef KEYCODE_M
#undef KEYCODE_LESS
#undef KEYCODE_GREATER

#include "backends/events/amigaos3/amigaos3-events.h"

#include "backends/graphics/amigaos3/amigaos3-graphics.h"
#include "backends/platform/amigaos3/osystem_amigaos3.h"
#include "common/textconsole.h"

// raw key codes of the extended (PC-like) keys and of NewMouse's wheel
enum {
	RAW_INSERT    = 0x47,
	RAW_PAGEUP    = 0x48,
	RAW_PAGEDOWN  = 0x49,
	RAW_F11       = 0x4b,
	RAW_F12       = 0x6f,
	RAW_HOME      = 0x70,
	RAW_END       = 0x71,
	RAW_WHEELUP   = 0x7a,
	RAW_WHEELDOWN = 0x7b
};

AmigaOS3EventSource::AmigaOS3EventSource() {
	_system = dynamic_cast<OSystem_AmigaOS3 *>(g_system);
	assert(_system != nullptr);

	for (int i = 0; i < 128; ++i)
		_rawToKeycode[i] = Common::KEYCODE_INVALID;

	// keys whose meaning does not depend on the keymap
	_rawToKeycode[0x0f] = Common::KEYCODE_KP0;
	_rawToKeycode[0x1d] = Common::KEYCODE_KP1;
	_rawToKeycode[0x1e] = Common::KEYCODE_KP2;
	_rawToKeycode[0x1f] = Common::KEYCODE_KP3;
	_rawToKeycode[0x2d] = Common::KEYCODE_KP4;
	_rawToKeycode[0x2e] = Common::KEYCODE_KP5;
	_rawToKeycode[0x2f] = Common::KEYCODE_KP6;
	_rawToKeycode[0x3c] = Common::KEYCODE_KP_PERIOD;
	_rawToKeycode[0x3d] = Common::KEYCODE_KP7;
	_rawToKeycode[0x3e] = Common::KEYCODE_KP8;
	_rawToKeycode[0x3f] = Common::KEYCODE_KP9;
	_rawToKeycode[0x40] = Common::KEYCODE_SPACE;
	_rawToKeycode[0x41] = Common::KEYCODE_BACKSPACE;
	_rawToKeycode[0x42] = Common::KEYCODE_TAB;
	_rawToKeycode[0x43] = Common::KEYCODE_KP_ENTER;
	_rawToKeycode[0x44] = Common::KEYCODE_RETURN;
	_rawToKeycode[0x45] = Common::KEYCODE_ESCAPE;
	_rawToKeycode[0x46] = Common::KEYCODE_DELETE;
	_rawToKeycode[RAW_INSERT] = Common::KEYCODE_INSERT;
	_rawToKeycode[RAW_PAGEUP] = Common::KEYCODE_PAGEUP;
	_rawToKeycode[RAW_PAGEDOWN] = Common::KEYCODE_PAGEDOWN;
	_rawToKeycode[0x4a] = Common::KEYCODE_KP_MINUS;
	_rawToKeycode[RAW_F11] = Common::KEYCODE_F11;
	_rawToKeycode[0x4c] = Common::KEYCODE_UP;
	_rawToKeycode[0x4d] = Common::KEYCODE_DOWN;
	_rawToKeycode[0x4e] = Common::KEYCODE_RIGHT;
	_rawToKeycode[0x4f] = Common::KEYCODE_LEFT;
	_rawToKeycode[0x50] = Common::KEYCODE_F1;
	_rawToKeycode[0x51] = Common::KEYCODE_F2;
	_rawToKeycode[0x52] = Common::KEYCODE_F3;
	_rawToKeycode[0x53] = Common::KEYCODE_F4;
	_rawToKeycode[0x54] = Common::KEYCODE_F5;
	_rawToKeycode[0x55] = Common::KEYCODE_F6;
	_rawToKeycode[0x56] = Common::KEYCODE_F7;
	_rawToKeycode[0x57] = Common::KEYCODE_F8;
	_rawToKeycode[0x58] = Common::KEYCODE_F9;
	_rawToKeycode[0x59] = Common::KEYCODE_F10;
	_rawToKeycode[0x5a] = Common::KEYCODE_LEFTPAREN;	// keypad (
	_rawToKeycode[0x5b] = Common::KEYCODE_RIGHTPAREN;	// keypad )
	_rawToKeycode[0x5c] = Common::KEYCODE_KP_DIVIDE;
	_rawToKeycode[0x5d] = Common::KEYCODE_KP_MULTIPLY;
	_rawToKeycode[0x5e] = Common::KEYCODE_KP_PLUS;
	_rawToKeycode[0x5f] = Common::KEYCODE_HELP;
	_rawToKeycode[0x60] = Common::KEYCODE_LSHIFT;
	_rawToKeycode[0x61] = Common::KEYCODE_RSHIFT;
	_rawToKeycode[0x62] = Common::KEYCODE_CAPSLOCK;
	_rawToKeycode[0x63] = Common::KEYCODE_LCTRL;
	_rawToKeycode[0x64] = Common::KEYCODE_LALT;
	_rawToKeycode[0x65] = Common::KEYCODE_RALT;
	_rawToKeycode[0x66] = Common::KEYCODE_LSUPER;	// left Amiga
	_rawToKeycode[0x67] = Common::KEYCODE_RSUPER;	// right Amiga
	_rawToKeycode[RAW_F12] = Common::KEYCODE_F12;
	_rawToKeycode[RAW_HOME] = Common::KEYCODE_HOME;
	_rawToKeycode[RAW_END] = Common::KEYCODE_END;
}

static uint16 asciiForFunctionKey(Common::KeyCode keycode) {
	switch (keycode) {
	case Common::KEYCODE_BACKSPACE: return Common::ASCII_BACKSPACE;
	case Common::KEYCODE_TAB:       return Common::ASCII_TAB;
	case Common::KEYCODE_RETURN:
	case Common::KEYCODE_KP_ENTER:  return Common::ASCII_RETURN;
	case Common::KEYCODE_ESCAPE:    return Common::ASCII_ESCAPE;
	case Common::KEYCODE_SPACE:     return Common::ASCII_SPACE;
	case Common::KEYCODE_F1:        return Common::ASCII_F1;
	case Common::KEYCODE_F2:        return Common::ASCII_F2;
	case Common::KEYCODE_F3:        return Common::ASCII_F3;
	case Common::KEYCODE_F4:        return Common::ASCII_F4;
	case Common::KEYCODE_F5:        return Common::ASCII_F5;
	case Common::KEYCODE_F6:        return Common::ASCII_F6;
	case Common::KEYCODE_F7:        return Common::ASCII_F7;
	case Common::KEYCODE_F8:        return Common::ASCII_F8;
	case Common::KEYCODE_F9:        return Common::ASCII_F9;
	case Common::KEYCODE_F10:       return Common::ASCII_F10;
	case Common::KEYCODE_F11:       return Common::ASCII_F11;
	case Common::KEYCODE_F12:       return Common::ASCII_F12;
	default:                        return 0;
	}
}

void AmigaOS3EventSource::pushMouseEvent(Common::EventType type) {
	Common::Event event;
	event.type = type;
	event.mouse = _graphicsManager->getMousePosition();
	_queue.push(event);
}

void AmigaOS3EventSource::handleMouseButton(uint16 code) {
	switch (code) {
	case SELECTDOWN: pushMouseEvent(Common::EVENT_LBUTTONDOWN); break;
	case SELECTUP:   pushMouseEvent(Common::EVENT_LBUTTONUP);   break;
	case MENUDOWN:   pushMouseEvent(Common::EVENT_RBUTTONDOWN); break;
	case MENUUP:     pushMouseEvent(Common::EVENT_RBUTTONUP);   break;
	case MIDDLEDOWN: pushMouseEvent(Common::EVENT_MBUTTONDOWN); break;
	case MIDDLEUP:   pushMouseEvent(Common::EVENT_MBUTTONUP);   break;
	default: break;
	}
}

void AmigaOS3EventSource::handleRawKey(uint16 code, uint16 qualifier, void *iaddress) {
	const bool pressed = !(code & IECODE_UP_PREFIX);
	const uint16 raw = code & 0x7f;

	if (raw == RAW_WHEELUP || raw == RAW_WHEELDOWN) {
		if (pressed)
			pushMouseEvent(raw == RAW_WHEELUP ? Common::EVENT_WHEELUP : Common::EVENT_WHEELDOWN);
		return;
	}

	// Alt+Return (or Enter): window <-> full screen, as in the SDL ports
	if ((raw == 0x44 || raw == 0x43) && (qualifier & (IEQUALIFIER_LALT | IEQUALIFIER_RALT))) {
		// done once every message is replied: it closes the window they came from
		if (pressed && !(qualifier & IEQUALIFIER_REPEAT))
			_toggleFullscreen = true;
		return;
	}

	Common::KeyCode keycode = _rawToKeycode[raw];

	// translate through the user's keymap (dead keys included)
	uint16 ascii = 0;
	{
		struct InputEvent ie;
		memset(&ie, 0, sizeof(ie));
		ie.ie_Class = IECLASS_RAWKEY;
		ie.ie_Code = raw;
		ie.ie_Qualifier = qualifier;
		ie.ie_EventAddress = iaddress ? *(APTR *)iaddress : nullptr;

		char buf[4];
		if (MapRawKey(&ie, (STRPTR)buf, sizeof(buf), nullptr) == 1)
			ascii = (uint8)buf[0];
	}

	if (keycode != Common::KEYCODE_INVALID) {
		const uint16 fnAscii = asciiForFunctionKey(keycode);
		if (fnAscii)
			ascii = fnAscii;
		else if (keycode >= Common::KEYCODE_KP0 && keycode <= Common::KEYCODE_KP9)
			ascii = '0' + (keycode - Common::KEYCODE_KP0);
		else if (keycode == Common::KEYCODE_DELETE)
			ascii = 0x7f;
		else if (ascii < ' ')
			ascii = 0;
	} else {
		// printable keys: ScummVM key codes are the ASCII codes (lower case letters)
		uint16 key = ascii;
		if (key >= 'A' && key <= 'Z')
			key += 'a' - 'A';
		if (key >= ' ' && key <= '~')
			keycode = (Common::KeyCode)key;
		else if (ascii == 0)
			return;
		// Latin-1 characters keep KEYCODE_INVALID with their ascii value
	}

	Common::Event event;
	event.type = pressed ? Common::EVENT_KEYDOWN : Common::EVENT_KEYUP;
	event.kbd = Common::KeyState(keycode, ascii);
	if (qualifier & IEQUALIFIER_CONTROL)
		event.kbd.flags |= Common::KBD_CTRL;
	if (qualifier & (IEQUALIFIER_LALT | IEQUALIFIER_RALT))
		event.kbd.flags |= Common::KBD_ALT;
	if (qualifier & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT))
		event.kbd.flags |= Common::KBD_SHIFT;
	if (qualifier & (IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND))
		event.kbd.flags |= Common::KBD_META;
	if (qualifier & IEQUALIFIER_CAPSLOCK)
		event.kbd.flags |= Common::KBD_CAPS;
	if (qualifier & IEQUALIFIER_REPEAT)
		event.kbdRepeat = true;

	_queue.push(event);
}

bool AmigaOS3EventSource::pollEvent(Common::Event &event) {
	if (!_graphicsManager)
		return false;

	if (_queue.empty()) {
		if (!_quitSent && (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C)) {
			_quitSent = true;
			Common::Event quit;
			quit.type = Common::EVENT_QUIT;
			_queue.push(quit);
		}

		struct MsgPort *port = _graphicsManager->getIDCMPPort();
		struct IntuiMessage *msg;
		int deltaX = 0, deltaY = 0;
		// window: positions relative to the window instead of deltas
		const bool windowed = _graphicsManager->isWindowed();
		bool moved = false;
		int windowX = 0, windowY = 0;

		while (port && (msg = (struct IntuiMessage *)GetMsg(port)) != nullptr) {
			const ULONG cls = msg->Class;
			const UWORD code = msg->Code;
			const UWORD qualifier = msg->Qualifier;
			const WORD mouseX = msg->MouseX;
			const WORD mouseY = msg->MouseY;
			APTR iaddress = msg->IAddress;

			if (cls == IDCMP_RAWKEY) {
				// the dead key chain lives in the message: map before replying
				if (deltaX || deltaY) {
					_graphicsManager->updateMousePosition(deltaX, deltaY);
					pushMouseEvent(Common::EVENT_MOUSEMOVE);
					deltaX = deltaY = 0;
				}
				handleRawKey(code, qualifier, iaddress);
				ReplyMsg((struct Message *)msg);
				continue;
			}

			ReplyMsg((struct Message *)msg);

			switch (cls) {
			case IDCMP_MOUSEMOVE:
				if (windowed) {
					windowX = mouseX;
					windowY = mouseY;
					moved = true;
				} else {
					// DELTAMOVE: MouseX/MouseY are deltas, merge consecutive moves
					deltaX += mouseX;
					deltaY += mouseY;
				}
				break;
			case IDCMP_MOUSEBUTTONS:
				if (windowed) {
					moved = false;
					// a click off the picture (window border) is Intuition's
					if (!_graphicsManager->setMousePositionInWindow(mouseX, mouseY) &&
						(code == SELECTDOWN || code == MENUDOWN || code == MIDDLEDOWN))
						break;
					pushMouseEvent(Common::EVENT_MOUSEMOVE);
				} else if (deltaX || deltaY) {
					_graphicsManager->updateMousePosition(deltaX, deltaY);
					pushMouseEvent(Common::EVENT_MOUSEMOVE);
					deltaX = deltaY = 0;
				}
				handleMouseButton(code);
				break;
			case IDCMP_CHANGEWINDOW:
				_graphicsManager->windowMoved();
				break;
			case IDCMP_CLOSEWINDOW: {
				Common::Event quit;
				quit.type = Common::EVENT_QUIT;
				_queue.push(quit);
				break;
			}
			default:
				break;
			}
		}

		if (deltaX || deltaY) {
			_graphicsManager->updateMousePosition(deltaX, deltaY);
			pushMouseEvent(Common::EVENT_MOUSEMOVE);
		}
		if (moved) {
			_graphicsManager->setMousePositionInWindow(windowX, windowY);
			pushMouseEvent(Common::EVENT_MOUSEMOVE);
		}

		if (_toggleFullscreen) {
			_toggleFullscreen = false;
			_graphicsManager->toggleFullscreen();
		}
	}

	if (_queue.empty())
		return false;

	event = _queue.pop();
	return true;
}
