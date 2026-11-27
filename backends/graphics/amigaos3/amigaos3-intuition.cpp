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

#include <exec/memory.h>
#include <exec/execbase.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/intuition.h>

#include "backends/graphics/amigaos3/amigaos3-display.h"

namespace AmigaOS3Intuition {

static struct MsgPort *s_port = nullptr;
static UWORD *s_blankPointer = nullptr;

bool init() {
	if (!s_port)
		s_port = CreateMsgPort();
	if (!s_blankPointer)
		s_blankPointer = (UWORD *)AllocMem(16, MEMF_CHIP | MEMF_CLEAR);
	return s_port && s_blankPointer;
}

void deinit() {
	if (s_port) {
		struct Message *msg;
		while ((msg = GetMsg(s_port)) != nullptr)
			ReplyMsg(msg);
		DeleteMsgPort(s_port);
		s_port = nullptr;
	}
	if (s_blankPointer) {
		FreeMem(s_blankPointer, 16);
		s_blankPointer = nullptr;
	}
}

struct MsgPort *getPort() {
	return s_port;
}

struct Window *openWindow(struct Screen *screen) {
	struct Window *window = OpenWindowTags(nullptr,
		WA_CustomScreen, (ULONG)screen,
		WA_Left, 0,
		WA_Top, 0,
		WA_Width, screen->Width,
		WA_Height, screen->Height,
		WA_Backdrop, TRUE,
		WA_Borderless, TRUE,
		WA_Activate, TRUE,
		WA_RMBTrap, TRUE,
		WA_ReportMouse, TRUE,
		WA_NoCareRefresh, TRUE,
		WA_SimpleRefresh, TRUE,
		WA_IDCMP, 0,
		TAG_DONE);

	if (!window)
		return nullptr;

	window->UserPort = s_port;
	ModifyIDCMP(window, IDCMP_RAWKEY | IDCMP_MOUSEMOVE | IDCMP_MOUSEBUTTONS | IDCMP_DELTAMOVE);

	// the pointer is drawn by the graphics manager
	SetPointer(window, s_blankPointer, 1, 16, 0, 0);

	return window;
}

struct Window *openWorkbenchWindow(int left, int top, int innerWidth, int innerHeight) {
	struct Window *window = OpenWindowTags(nullptr,
		WA_Left, left,
		WA_Top, top,
		WA_InnerWidth, innerWidth,
		WA_InnerHeight, innerHeight,
		WA_Title, (ULONG)"ScummVM",
		WA_DragBar, TRUE,
		WA_DepthGadget, TRUE,
		WA_CloseGadget, TRUE,
		WA_Activate, TRUE,
		WA_RMBTrap, TRUE,
		WA_ReportMouse, TRUE,
		WA_SmartRefresh, TRUE,
		WA_NoCareRefresh, TRUE,
		WA_AutoAdjust, TRUE,
		WA_IDCMP, 0,
		TAG_DONE);

	if (!window)
		return nullptr;

	window->UserPort = s_port;
	ModifyIDCMP(window, IDCMP_RAWKEY | IDCMP_MOUSEMOVE | IDCMP_MOUSEBUTTONS | IDCMP_CLOSEWINDOW | IDCMP_CHANGEWINDOW);
	return window;
}

void hidePointer(struct Window *window) {
	SetPointer(window, s_blankPointer, 1, 16, 0, 0);
}

void closeWindow(struct Window *window) {
	if (!window)
		return;

	// strip the messages of this window from the shared port (RKM CloseWindowSafely)
	Forbid();
	struct Node *node = s_port->mp_MsgList.lh_Head;
	while (node->ln_Succ) {
		struct Node *next = node->ln_Succ;
		struct IntuiMessage *msg = (struct IntuiMessage *)node;
		if (msg->IDCMPWindow == window) {
			Remove(node);
			ReplyMsg((struct Message *)msg);
		}
		node = next;
	}
	window->UserPort = nullptr;
	ModifyIDCMP(window, 0);
	Permit();

	ClearPointer(window);
	CloseWindow(window);
}

} // namespace AmigaOS3Intuition

// a requester on the default public screen (the Workbench)
void amigaos3ShowError(const char *message) {
	struct EasyStruct es = { sizeof(struct EasyStruct), 0, (CONST_STRPTR)"ScummVM", (CONST_STRPTR)"%s", (CONST_STRPTR)"OK" };
	EasyRequest(nullptr, &es, nullptr, (ULONG)message);
}

bool amigaos3HasSaga() {
	// AFB_68080 (bit 10 of AttnFlags) is set by the Vampire's exec / VampireSupport
	return (SysBase->AttnFlags & (1 << 10)) != 0;
}
