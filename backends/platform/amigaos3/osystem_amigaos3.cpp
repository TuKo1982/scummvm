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

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <exec/execbase.h>
#include <exec/memory.h>
#include <devices/timer.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/timer.h>

#include "backends/platform/amigaos3/osystem_amigaos3.h"

#include "backends/audiocd/default/default-audiocd.h"
#include "backends/events/amigaos3/amigaos3-events.h"
#include "backends/events/default/default-events.h"
#include "backends/fs/amigaos/amigaos-fs-factory.h"
#include "backends/graphics/amigaos3/amigaos3-graphics.h"
#include "backends/keymapper/hardware-input.h"
#include "backends/mixer/amigaos3/amigaos3-mixer.h"
#include "backends/saves/default/default-saves.h"
#include "backends/fs/amigaos/amigaos3-stream.h"
#include "backends/timer/default/default-timer.h"
#include "base/main.h"
#include "common/config-manager.h"
#include "common/debug.h"

// libnix: swap to a bigger stack at startup (engines recurse deeply);
// referencing __stkinit links libnix's stack swap startup module
extern "C" void __stkinit(void);
void *__x = (void *)__stkinit;
unsigned long __stack = 512 * 1024;

struct Device *TimerBase = nullptr;
static struct MsgPort *s_timerPort = nullptr;
static struct timerequest *s_timerReq = nullptr;
// waits: UNIT_MICROHZ requests (amiga_delay=timer, default) or busy polling (amiga_delay=busy)
static struct MsgPort *s_delayPort = nullptr;
static struct timerequest *s_delayReq = nullptr;
static bool s_delayOpen = false;
static bool s_busyDelay = false;

static bool s_destroyed = false;

// --- mutexes: exec semaphores (recursive for the owner, as Common::Mutex needs) ---

class AmigaOS3Mutex final : public Common::MutexInternal {
public:
	AmigaOS3Mutex() {
		memset(&_sem, 0, sizeof(_sem));
		InitSemaphore(&_sem);
	}
	bool lock() override { ObtainSemaphore(&_sem); return true; }
	bool unlock() override { ReleaseSemaphore(&_sem); return true; }

private:
	struct SignalSemaphore _sem;
};

// --- timer process: fires the engines' timer callbacks, as SDL's timer thread ---

static struct Process *s_timerProc = nullptr;
static struct Task *s_mainTask = nullptr;
static BYTE s_handshakeSig = -1;
static DefaultTimerManager *s_timerManager = nullptr;
// set by the timer process (under Forbid) just before its last Signal(): the
// main task knows it is gone even when that signal was consumed earlier
static volatile bool s_timerGone = false;

static void timerProcEntry() {
	struct MsgPort *port = CreateMsgPort();
	struct timerequest *req = port ? (struct timerequest *)CreateIORequest(port, sizeof(struct timerequest)) : nullptr;
	bool open = req && OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)req, 0) == 0;

	Signal(s_mainTask, 1UL << s_handshakeSig);

	while (open && !(SetSignal(0, 0) & SIGBREAKF_CTRL_C)) {
		s_timerManager->checkTimers(1);

		req->tr_node.io_Command = TR_ADDREQUEST;
		req->tr_time.tv_secs = 0;
		req->tr_time.tv_micro = 5000;
		DoIO((struct IORequest *)req);
	}

	if (open)
		CloseDevice((struct IORequest *)req);
	if (req)
		DeleteIORequest((struct IORequest *)req);
	if (port)
		DeleteMsgPort(port);

	// the main task frees our code only once we are gone
	Forbid();
	s_timerGone = true;
	Signal(s_mainTask, 1UL << s_handshakeSig);
}

// outside of OSystem: its Task class hides exec's struct Task
static void initMainTask() {
	s_mainTask = FindTask(nullptr);
	s_handshakeSig = AllocSignal(-1);
}

static bool startTimerProcess(DefaultTimerManager *manager) {
	s_timerManager = manager;
	s_timerGone = false;
	SetSignal(0, 1UL << s_handshakeSig);
	s_timerProc = CreateNewProcTags(
		NP_Entry, (ULONG)timerProcEntry,
		NP_Name, (ULONG)"ScummVM timers",
		NP_Priority, 5,
		NP_StackSize, 65536,
		TAG_DONE);
	if (!s_timerProc)
		return false;
	Wait(1UL << s_handshakeSig);
	return true;
}

static void stopTimerProcess() {
	if (!s_timerProc)
		return;
	// no SetSignal(0, ...) here: a process that already ended has signalled
	Forbid();
	if (!s_timerGone)
		Signal((struct Task *)s_timerProc, SIGBREAKF_CTRL_C);
	Permit();
	while (!s_timerGone)
		Wait(1UL << s_handshakeSig);
	s_timerProc = nullptr;
}

static void closeLog();

static bool openTimer() {
	s_timerPort = CreateMsgPort();
	if (!s_timerPort)
		return false;
	s_timerReq = (struct timerequest *)CreateIORequest(s_timerPort, sizeof(struct timerequest));
	if (!s_timerReq)
		return false;
	// only used for ReadEClock(): no request is ever sent
	if (OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_ECLOCK, (struct IORequest *)s_timerReq, 0) != 0)
		return false;
	TimerBase = s_timerReq->tr_node.io_Device;

	s_delayPort = CreateMsgPort();
	if (s_delayPort)
		s_delayReq = (struct timerequest *)CreateIORequest(s_delayPort, sizeof(struct timerequest));
	if (s_delayReq && OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)s_delayReq, 0) == 0)
		s_delayOpen = true;
	return true;
}

static void closeTimer() {
	if (s_delayOpen) {
		CloseDevice((struct IORequest *)s_delayReq);
		s_delayOpen = false;
	}
	if (s_delayReq) {
		DeleteIORequest((struct IORequest *)s_delayReq);
		s_delayReq = nullptr;
	}
	if (s_delayPort) {
		DeleteMsgPort(s_delayPort);
		s_delayPort = nullptr;
	}
	if (TimerBase) {
		CloseDevice((struct IORequest *)s_timerReq);
		TimerBase = nullptr;
	}
	if (s_timerReq) {
		DeleteIORequest((struct IORequest *)s_timerReq);
		s_timerReq = nullptr;
	}
	if (s_timerPort) {
		DeleteMsgPort(s_timerPort);
		s_timerPort = nullptr;
	}
}

OSystem_AmigaOS3::OSystem_AmigaOS3() {
	_fsFactory = new AmigaOSFilesystemFactory();

	if (!openTimer()) {
		fprintf(stderr, "ScummVM: cannot open timer.device\n");
		exit(EXIT_FAILURE);
	}

	initMainTask();

	struct EClockVal ev;
	_eclockFreq = ReadEClock(&ev);
	_startTicks = ((uint64)ev.ev_hi << 32) | ev.ev_lo;
}

OSystem_AmigaOS3::~OSystem_AmigaOS3() {
	s_destroyed = true;

	stopTimerProcess();

	// _audiocdManager needs to be deleted before _mixerManager
	delete _audiocdManager;
	_audiocdManager = nullptr;

	delete _mixerManager;
	_mixerManager = nullptr;

	delete _graphicsManager;
	_graphicsManager = nullptr;

	delete _eventManager;
	_eventManager = nullptr;

	delete _savefileManager;
	_savefileManager = nullptr;

	delete _timerManager;
	_timerManager = nullptr;

	delete _fsFactory;
	_fsFactory = nullptr;

	closeTimer();
	closeLog();

	if (s_handshakeSig >= 0) {
		FreeSignal(s_handshakeSig);
		s_handshakeSig = -1;
	}
}

void OSystem_AmigaOS3::initBackend() {
	DefaultTimerManager *timerManager = new DefaultTimerManager();
	_timerManager = timerManager;
	if (!startTimerProcess(timerManager))
		error("Cannot start the timer process");
	_savefileManager = new DefaultSaveFileManager(Common::Path("PROGDIR:saves"));

	AmigaOS3EventSource *eventSource = new AmigaOS3EventSource();
	_eventManager = new DefaultEventManager(eventSource);

	AmigaOS3GraphicsManager *graphicsManager = new AmigaOS3GraphicsManager();
	_graphicsManager = graphicsManager;
	eventSource->setGraphicsManager(graphicsManager);

	ConfMan.registerDefault("amiga_delay", "timer");
	s_busyDelay = ConfMan.get("amiga_delay") == "busy";

	// as on the Atari: an autosave stalls even the fastest engines
	if (!ConfMan.hasKey("autosave_period"))
		ConfMan.setInt("autosave_period", 0);

	AmigaOS3MixerManager *mixerManager = new AmigaOS3MixerManager();
	_mixerManager = mixerManager;
	_mixerManager->init();

	_audiocdManager = new DefaultAudioCDManager();

	BaseBackend::initBackend();
}

Common::MutexInternal *OSystem_AmigaOS3::createMutex() {
	// the timers and the mixer run in processes of their own
	return new AmigaOS3Mutex();
}

uint64 OSystem_AmigaOS3::readEClock() const {
	struct EClockVal ev;
	ReadEClock(&ev);
	return ((uint64)ev.ev_hi << 32) | ev.ev_lo;
}

uint32 OSystem_AmigaOS3::getMillis(bool skipRecord) {
	return (uint32)((readEClock() - _startTicks) * 1000 / _eclockFreq);
}

void OSystem_AmigaOS3::delayMillis(uint msecs) {
	if (msecs == 0)
		return;

	if (s_busyDelay || !s_delayOpen) {
		const uint32 threshold = getMillis() + msecs;
		while (getMillis() < threshold)
			;
		return;
	}

	s_delayReq->tr_node.io_Command = TR_ADDREQUEST;
	s_delayReq->tr_time.tv_secs = msecs / 1000;
	s_delayReq->tr_time.tv_micro = (msecs % 1000) * 1000;
	DoIO((struct IORequest *)s_delayReq);
}

void OSystem_AmigaOS3::getTimeAndDate(TimeDate &td, bool skipRecord) const {
	time_t curTime = time(0);
	struct tm t = *localtime(&curTime);
	td.tm_sec = t.tm_sec;
	td.tm_min = t.tm_min;
	td.tm_hour = t.tm_hour;
	td.tm_mday = t.tm_mday;
	td.tm_mon = t.tm_mon;
	td.tm_year = t.tm_year;
	td.tm_wday = t.tm_wday;
}

Common::HardwareInputSet *OSystem_AmigaOS3::getHardwareInputSet() {
	Common::CompositeHardwareInputSet *inputSet = new Common::CompositeHardwareInputSet();
	inputSet->addHardwareInputSet(new Common::MouseHardwareInputSet(Common::defaultMouseButtons));
	inputSet->addHardwareInputSet(new Common::KeyboardHardwareInputSet(Common::defaultKeys, Common::defaultModifiers));
	return inputSet;
}

void OSystem_AmigaOS3::quit() {
	if (!s_destroyed)
		destroy();
	exit(0);
}

void OSystem_AmigaOS3::fatalError() {
	if (!s_destroyed)
		destroy();
	exit(1);
}

// log file, shared so that it can be read while ScummVM runs
static BPTR s_logFile = 0;
static bool s_logTried = false;

static void closeLog() {
	if (s_logFile) {
		Close(s_logFile);
		s_logFile = 0;
	}
}

void amigaos3ShowError(const char *message);	// amigaos3-intuition.cpp

void OSystem_AmigaOS3::logMessage(LogMessageType::Type type, const char *message) {
	// nothing on the console nor in a file unless asked for (-d<level> or amiga_log=true);
	// dos.library directly: libnix's stdout is not reliable under Run >file
	const bool wanted = gDebugLevel >= 0 || (ConfMan.hasKey("amiga_log") && ConfMan.getBool("amiga_log"));

	if (wanted) {
		if (!s_logTried) {
			s_logTried = true;
			s_logFile = Open((CONST_STRPTR)"PROGDIR:scummvm.log", MODE_NEWFILE);
			if (s_logFile)
				ChangeMode(CHANGE_FH, s_logFile, SHARED_LOCK);
		}

		const LONG len = strlen(message);
		if (s_logFile)
			Write(s_logFile, (APTR)message, len);

		BPTR out = Output();
		if (out)
			Write(out, (APTR)message, len);
	}

	// a fatal error is always shown
	if (type == LogMessageType::kError)
		amigaos3ShowError(message);
}

void OSystem_AmigaOS3::addSysArchivesToSearchSet(Common::SearchSet &s, int priority) {
	static const char *const dirs[] = { "PROGDIR:data", "PROGDIR:themes" };
	for (int i = 0; i < ARRAYSIZE(dirs); ++i) {
		Common::FSNode node{Common::Path(dirs[i])};
		if (node.exists() && node.isDirectory() && node.isReadable())
			s.add(dirs[i], new Common::FSDirectory(node, 4), priority);
	}

	Common::FSNode progdir{Common::Path("PROGDIR:")};
	if (progdir.exists())
		s.add("PROGDIR:", new Common::FSDirectory(progdir), priority - 1);
}

Common::Path OSystem_AmigaOS3::getDefaultConfigFileName() {
	return Common::Path("PROGDIR:scummvm.ini");
}

// started from Workbench, libnix opens a CON: window for stdout on the first
// output (common code still printf()s, e.g. "User picked target"): send it to
// NIL: instead. From a Shell, stdout stays the Shell.
extern "C" {
const char *__stdiowin = "NIL:";
}

// libnix's stdio calls __chkabort(): on CTRL-C it raises SIGINT and exits
// without OSystem::destroy(), leaving our interrupt servers (SAGA flips, PiP)
// on unloaded code. CTRL-C is handled by the event loop (EVENT_QUIT) instead.
extern "C" void __chkabort(void) {
}

// AmigaOS does not free a program's DOS locks and file handles: release the
// ones that ScummVM's engines left open (registered as last, runs last)
static void freeDosResourcesAtExit() {
	amigaos3FreeDosResources();
}

// any other exit(): the displays and the audio must still be shut down
static void destroyAtExit() {
	if (g_system && !s_destroyed)
		g_system->destroy();
}

int main(int argc, char *argv[]) {
	// 68040 minimum (68080: bit 10)
	if (!(SysBase->AttnFlags & (AFF_68040 | (1 << 10)))) {
		fprintf(stderr, "ScummVM requires a 68040, 68060 or 68080 CPU\n");
		return EXIT_FAILURE;
	}

	atexit(freeDosResourcesAtExit);

	g_system = new OSystem_AmigaOS3();
	assert(g_system);
	atexit(destroyAtExit);

	int res = scummvm_main(argc, argv);
	g_system->destroy();

	return res;
}
