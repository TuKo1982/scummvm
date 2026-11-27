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
#include <exec/interrupts.h>
#include <devices/audio.h>
#include <devices/ahi.h>
#include <hardware/intbits.h>
#include <utility/hooks.h>
#include <proto/exec.h>
#include <proto/ahi.h>
#include <proto/dos.h>
#include <dos/dostags.h>

#include "backends/mixer/amigaos3/amigaos3-mixer.h"

#include "audio/mixer_intern.h"
#include "common/config-manager.h"
#include "common/debug.h"
#include "common/textconsole.h"

#define DEFAULT_OUTPUT_RATE 22050
#define DEFAULT_SAMPLES     1024	// per block: 46 ms at 22050 Hz, two blocks

struct Library *AHIBase = nullptr;

/**
 * Block state shared with the interrupt. Blocks 0 and 1 are mixed by
 * update(); kSilence is the block the interrupt queues meanwhile.
 */
enum {
	kSilence = 2
};

struct BlockState {
	volatile int16 playing;		// block being played
	volatile int16 queued;		// block that starts after it
	volatile int16 refill;		// set by the interrupt: queue a new block
	struct Task *volatile task;	// the audio process, woken when a block starts
	volatile uint32 sigMask;
};

class AmigaOS3AudioOutput {
public:
	virtual ~AmigaOS3AudioOutput() {}

	virtual const char *getName() const = 0;

	/** Allocates two blocks of samples stereo 16-bit frames; rate may be adjusted. */
	virtual bool open(int &rate, int samples) = 0;
	virtual void start() = 0;
	virtual void stop() = 0;

	/** Queues block 0 or 1 after the current one; called under Disable(). */
	virtual void queueBlock(int block) = 0;

	int16 *getBlock(int block) { return _blocks[block]; }
	BlockState &state() { return _state; }

protected:
	int16 *_blocks[3] = {};
	BlockState _state = { kSilence, kSilence, 0, nullptr, 0 };
};

// ---------------------------------------------------------------------------
// ARNE: one SAGA 16-bit stereo DMA channel, Paula-compatible channel 0-3
// allocated through audio.device, "block started" interrupt on its INTB_AUDx.
// Registers at $DFF400 + 16 n: PTR.l, LEN.l (sample pairs), VOL.w (left 15-8,
// right 7-0), CTRL.w (bit 0 16-bit, bit 2 stereo), PER.w (colour clocks).
// ---------------------------------------------------------------------------

#define ARNE_REG16(a) (*(volatile uint16 *)(a))
#define ARNE_REG32(a) (*(volatile uint32 *)(a))
#define ARNE_AUD(n, off) (0xDFF400 + (n) * 16 + (off))
#define ARNE_DMACON  0xDFF096
#define ARNE_INTENA  0xDFF09A
#define ARNE_INTREQ  0xDFF09C
#define ARNE_INTREQR 0xDFF01E
#define ARNE_CTRL_16BIT  1
#define ARNE_CTRL_STEREO 4
#define ARNE_VOL_UNITY   0x8080
#define ARNE_CLOCK       3546895	// PAL colour clock (AHI arne.audio measured 3546895/period)
#define ARNE_MINPER      65

namespace {

struct ArneIrqData {
	BlockState *state;
	uint32 blockPtr[3];
	uint32 blockLen;
	uint16 channel;
	uint16 intBit;
};

static ArneIrqData s_arneIrq;

static ULONG arneInterrupt(APTR data __asm("a1")) {
	ArneIrqData *d = (ArneIrqData *)data;

	ARNE_REG16(ARNE_INTREQ) = d->intBit;
	(void)ARNE_REG16(ARNE_INTREQR);

	// the queued block has just started: queue silence until update() has mixed
	BlockState *s = d->state;
	s->playing = s->queued;
	s->queued = kSilence;
	ARNE_REG32(ARNE_AUD(d->channel, 0)) = d->blockPtr[kSilence];
	ARNE_REG32(ARNE_AUD(d->channel, 4)) = d->blockLen;
	s->refill = 1;
	if (s->task)
		Signal(s->task, s->sigMask);

	return 0;
}

class ArneOutput final : public AmigaOS3AudioOutput {
public:
	~ArneOutput() override {
		stop();

		if (_oldInterrupt || _interruptInstalled) {
			ARNE_REG16(ARNE_INTENA) = 1 << _intBit;
			SetIntVector(_intBit, _oldInterrupt);
			ARNE_REG16(ARNE_INTREQ) = 1 << _intBit;
			(void)ARNE_REG16(ARNE_INTREQR);
		}

		if (_deviceOpen)
			CloseDevice((struct IORequest *)_ioa);	// frees the channel
		if (_ioa)
			DeleteIORequest((struct IORequest *)_ioa);
		if (_port)
			DeleteMsgPort(_port);
		if (_memory)
			FreeVec(_memory);
	}

	const char *getName() const override { return "ARNE"; }

	bool open(int &rate, int samples) override {
		// one Paula-compatible channel, whichever is free
		static UBYTE channelMasks[] = { 8, 4, 2, 1 };

		_port = CreateMsgPort();
		if (!_port)
			return false;
		_ioa = (struct IOAudio *)CreateIORequest(_port, sizeof(struct IOAudio));
		if (!_ioa)
			return false;

		_ioa->ioa_Request.io_Message.mn_Node.ln_Pri = 127;
		_ioa->ioa_Data = channelMasks;
		_ioa->ioa_Length = sizeof(channelMasks);
		if (OpenDevice((CONST_STRPTR)AUDIONAME, 0, (struct IORequest *)_ioa, 0) != 0) {
			warning("ARNE: no free audio channel");
			return false;
		}
		_deviceOpen = true;

		const ULONG unit = (ULONG)_ioa->ioa_Request.io_Unit;
		_channel = -1;
		for (int i = 0; i < 4; ++i) {
			if (unit & (1 << i)) {
				_channel = i;
				break;
			}
		}
		if (_channel < 0)
			return false;
		_intBit = INTB_AUD0 + _channel;

		int period = (ARNE_CLOCK + rate / 2) / rate;
		if (period < ARNE_MINPER)
			period = ARNE_MINPER;
		_period = period;
		rate = ARNE_CLOCK / period;

		const uint32 blockBytes = samples * 4;
		_memory = (byte *)AllocVec(blockBytes * 3 + 32, MEMF_ANY | MEMF_CLEAR);
		if (!_memory)
			return false;

		byte *aligned = (byte *)(((uintptr)_memory + 31) & ~(uintptr)31);
		for (int i = 0; i < 3; ++i) {
			_blocks[i] = (int16 *)(aligned + i * blockBytes);
			s_arneIrq.blockPtr[i] = (uint32)_blocks[i];
		}

		s_arneIrq.state = &_state;
		s_arneIrq.blockLen = samples / 2;	// sample pairs
		s_arneIrq.channel = _channel;
		s_arneIrq.intBit = 1 << _intBit;

		_interrupt.is_Node.ln_Type = NT_INTERRUPT;
		_interrupt.is_Node.ln_Pri = 10;
		_interrupt.is_Node.ln_Name = (char *)"ScummVM ARNE";
		_interrupt.is_Data = &s_arneIrq;
		_interrupt.is_Code = (void (*)())arneInterrupt;

		ARNE_REG16(ARNE_INTENA) = 1 << _intBit;
		ARNE_REG16(ARNE_INTREQ) = 1 << _intBit;
		(void)ARNE_REG16(ARNE_INTREQR);
		_oldInterrupt = SetIntVector(_intBit, &_interrupt);
		_interruptInstalled = true;

		return true;
	}

	void start() override {
		if (_running)
			return;

		_state.playing = kSilence;
		_state.queued = kSilence;
		_state.refill = 0;

		ARNE_REG32(ARNE_AUD(_channel, 0)) = s_arneIrq.blockPtr[kSilence];
		ARNE_REG32(ARNE_AUD(_channel, 4)) = s_arneIrq.blockLen;
		ARNE_REG16(ARNE_AUD(_channel, 8)) = ARNE_VOL_UNITY;
		ARNE_REG16(ARNE_AUD(_channel, 12)) = _period;
		ARNE_REG16(ARNE_AUD(_channel, 10)) = ARNE_CTRL_16BIT | ARNE_CTRL_STEREO;

		// the first "block started" interrupt comes right after the DMA start
		ARNE_REG16(ARNE_INTENA) = 0x8000 | (1 << _intBit);
		ARNE_REG16(ARNE_DMACON) = 0x8000 | 0x0200 | (1 << _channel);
		_running = true;
	}

	void stop() override {
		if (!_running)
			return;

		ARNE_REG16(ARNE_DMACON) = 1 << _channel;
		ARNE_REG16(ARNE_INTENA) = 1 << _intBit;
		ARNE_REG16(ARNE_INTREQ) = 1 << _intBit;
		(void)ARNE_REG16(ARNE_INTREQR);
		_running = false;
	}

	void queueBlock(int block) override {
		ARNE_REG32(ARNE_AUD(_channel, 0)) = s_arneIrq.blockPtr[block];
		ARNE_REG32(ARNE_AUD(_channel, 4)) = s_arneIrq.blockLen;
		_state.queued = block;
	}

private:
	struct MsgPort *_port = nullptr;
	struct IOAudio *_ioa = nullptr;
	bool _deviceOpen = false;
	int _channel = -1;
	int _intBit = 0;
	int _period = 0;
	byte *_memory = nullptr;
	struct Interrupt _interrupt = {};
	struct Interrupt *_oldInterrupt = nullptr;
	bool _interruptInstalled = false;
	bool _running = false;
};

// ---------------------------------------------------------------------------
// AHI: low-level API, one channel playing three dynamic sounds (blocks 0, 1
// and silence). SoundFunc is called when a sound starts.
// ---------------------------------------------------------------------------

struct AhiHookData {
	BlockState *state;
	struct AHIAudioCtrl *ctrl;
};

static AhiHookData s_ahiHook;

static ULONG ahiSoundFunc(struct Hook *hook __asm("a0"), struct AHIAudioCtrl *ctrl __asm("a2"),
						  struct AHISoundMessage *msg __asm("a1")) {
	AhiHookData *d = (AhiHookData *)hook->h_Data;
	BlockState *s = d->state;

	s->playing = s->queued;
	s->queued = kSilence;
	AHI_SetSound(0, kSilence, 0, 0, ctrl, AHISF_NONE);
	s->refill = 1;
	if (s->task)
		Signal(s->task, s->sigMask);

	return 0;
}

class AhiOutput final : public AmigaOS3AudioOutput {
public:
	~AhiOutput() override {
		stop();

		if (_ctrl) {
			for (int i = 0; i < 3; ++i) {
				if (_soundLoaded[i])
					AHI_UnloadSound(i, _ctrl);
			}
			AHI_FreeAudio(_ctrl);
		}

		if (AHIBase) {
			CloseDevice((struct IORequest *)_ahiReq);
			AHIBase = nullptr;
		}
		if (_ahiReq)
			DeleteIORequest((struct IORequest *)_ahiReq);
		if (_port)
			DeleteMsgPort(_port);
		if (_memory)
			FreeVec(_memory);
	}

	const char *getName() const override { return "AHI"; }

	bool open(int &rate, int samples) override {
		_port = CreateMsgPort();
		if (!_port)
			return false;
		_ahiReq = (struct AHIRequest *)CreateIORequest(_port, sizeof(struct AHIRequest));
		if (!_ahiReq)
			return false;
		_ahiReq->ahir_Version = 4;
		if (OpenDevice((CONST_STRPTR)AHINAME, AHI_NO_UNIT, (struct IORequest *)_ahiReq, 0) != 0) {
			warning("AHI: cannot open ahi.device");
			return false;
		}
		AHIBase = (struct Library *)_ahiReq->ahir_Std.io_Device;

		s_ahiHook.state = &_state;
		_hook.h_Entry = (ULONG (*)())ahiSoundFunc;
		_hook.h_Data = &s_ahiHook;

		_ctrl = AHI_AllocAudio(
			AHIA_AudioID, AHI_DEFAULT_ID,
			AHIA_MixFreq, rate,
			AHIA_Channels, 1,
			AHIA_Sounds, 3,
			AHIA_SoundFunc, (ULONG)&_hook,
			TAG_DONE);
		if (!_ctrl) {
			warning("AHI: AHI_AllocAudio failed");
			return false;
		}
		s_ahiHook.ctrl = _ctrl;

		const uint32 blockBytes = samples * 4;
		_memory = (byte *)AllocVec(blockBytes * 3, MEMF_PUBLIC | MEMF_CLEAR);
		if (!_memory)
			return false;

		for (int i = 0; i < 3; ++i) {
			_blocks[i] = (int16 *)(_memory + i * blockBytes);

			struct AHISampleInfo info;
			info.ahisi_Type = AHIST_S16S;
			info.ahisi_Address = _blocks[i];
			info.ahisi_Length = samples;
			if (AHI_LoadSound(i, AHIST_DYNAMICSAMPLE, &info, _ctrl) != AHIE_OK) {
				warning("AHI: AHI_LoadSound failed");
				return false;
			}
			_soundLoaded[i] = true;
		}

		_rate = rate;
		return true;
	}

	void start() override {
		if (_running)
			return;

		_state.playing = kSilence;
		_state.queued = kSilence;
		_state.refill = 0;

		AHI_SetFreq(0, _rate, _ctrl, AHISF_IMM);
		AHI_SetVol(0, 0x10000, 0x8000, _ctrl, AHISF_IMM);
		AHI_SetSound(0, kSilence, 0, 0, _ctrl, AHISF_IMM);

		if (AHI_ControlAudio(_ctrl, AHIC_Play, TRUE, TAG_DONE) == AHIE_OK)
			_running = true;
	}

	void stop() override {
		if (!_running)
			return;

		AHI_ControlAudio(_ctrl, AHIC_Play, FALSE, TAG_DONE);
		_running = false;
	}

	void queueBlock(int block) override {
		AHI_SetSound(0, block, 0, 0, _ctrl, AHISF_NONE);
		_state.queued = block;
	}

private:
	struct MsgPort *_port = nullptr;
	struct AHIRequest *_ahiReq = nullptr;
	struct AHIAudioCtrl *_ctrl = nullptr;
	struct Hook _hook = {};
	bool _soundLoaded[3] = {};
	byte *_memory = nullptr;
	int _rate = 0;
	bool _running = false;
};

} // anonymous namespace

// ---------------------------------------------------------------------------
// Audio process: woken by the output interrupt when a block starts, mixes the
// next one at once, whatever the main loop is doing (as SDL's audio thread).
// ---------------------------------------------------------------------------

static AmigaOS3MixerManager *s_audioMixer = nullptr;
static struct Task *s_audioMain = nullptr;
static uint32 s_audioHandshake = 0;
// set by the audio process (under Forbid) just before its last Signal()
static volatile bool s_audioGone = false;

void AmigaOS3MixerManager::audioProcEntry() {
	AmigaOS3MixerManager *m = s_audioMixer;
	const BYTE sig = AllocSignal(-1);

	if (sig >= 0) {
		BlockState &s = m->_output->state();
		Disable();
		s.sigMask = 1UL << sig;
		s.task = FindTask(nullptr);
		Enable();

		Signal(s_audioMain, s_audioHandshake);

		for (;;) {
			const ULONG got = Wait((1UL << sig) | SIGBREAKF_CTRL_C);
			if (got & SIGBREAKF_CTRL_C)
				break;
			m->refill();
		}

		Disable();
		s.task = nullptr;
		Enable();
		FreeSignal(sig);
	}

	// the main task frees our code only once we are gone
	Forbid();
	s_audioGone = true;
	Signal(s_audioMain, s_audioHandshake);
}

bool AmigaOS3MixerManager::startAudioProcess() {
	const BYTE sig = AllocSignal(-1);
	if (sig < 0)
		return false;
	_handshakeSig = sig;

	s_audioMixer = this;
	s_audioMain = FindTask(nullptr);
	s_audioHandshake = 1UL << sig;
	s_audioGone = false;
	SetSignal(0, s_audioHandshake);

	_audioProc = CreateNewProcTags(
		NP_Entry, (ULONG)audioProcEntry,
		NP_Name, (ULONG)"ScummVM audio",
		NP_Priority, 10,
		NP_StackSize, 65536,
		TAG_DONE);
	if (!_audioProc)
		return false;

	Wait(s_audioHandshake);
	return true;
}

void AmigaOS3MixerManager::stopAudioProcess() {
	if (_audioProc) {
		// no SetSignal(0, ...) here: a process that already ended has signalled
		Forbid();
		if (!s_audioGone)
			Signal((struct Task *)_audioProc, SIGBREAKF_CTRL_C);
		Permit();
		while (!s_audioGone)
			Wait(s_audioHandshake);
		_audioProc = nullptr;
	}
	if (_handshakeSig >= 0) {
		FreeSignal(_handshakeSig);
		_handshakeSig = -1;
	}
}

// ---------------------------------------------------------------------------

AmigaOS3MixerManager::AmigaOS3MixerManager() : MixerManager() {
	ConfMan.registerDefault("output_rate", DEFAULT_OUTPUT_RATE);
	_outputRate = ConfMan.getInt("output_rate");
	if (_outputRate <= 0)
		_outputRate = DEFAULT_OUTPUT_RATE;

	ConfMan.registerDefault("audio_buffer_size", DEFAULT_SAMPLES);
	_samples = ConfMan.getInt("audio_buffer_size");
	if (_samples <= 0)
		_samples = DEFAULT_SAMPLES;
	_samples = (_samples + 1) & ~1;	// ARNE counts sample pairs

	g_system->getEventManager()->getEventDispatcher()->registerObserver(this, 10, false);
}

AmigaOS3MixerManager::~AmigaOS3MixerManager() {
	g_system->getEventManager()->getEventDispatcher()->unregisterObserver(this);

	if (_output)
		_output->stop();
	stopAudioProcess();

	delete _output;
	_output = nullptr;
}

void AmigaOS3MixerManager::init() {
	extern bool amigaos3HasSaga();

	ConfMan.registerDefault("amiga_audio", "auto");
	const Common::String audio = ConfMan.get("amiga_audio");

	int rate = _outputRate;

	const bool wantArne = audio == "arne" || (audio != "ahi" && amigaos3HasSaga());
	if (wantArne) {
		_output = new ArneOutput();
		if (!_output->open(rate, _samples)) {
			delete _output;
			_output = nullptr;
			rate = _outputRate;
		}
	}

	if (!_output && audio != "none") {
		_output = new AhiOutput();
		if (!_output->open(rate, _samples)) {
			delete _output;
			_output = nullptr;
			rate = _outputRate;
		}
	}

	_outputRate = rate;

	// 16-bit stereo, clamped: mixed straight into the blocks
	_mixer = new Audio::MixerImpl(_outputRate, true, _samples, 2, true);
	_mixer->setReady(true);

	if (!_output) {
		warning("No audio output (ARNE/AHI)");
		return;
	}

	if (!startAudioProcess()) {
		warning("Cannot start the audio process");
		delete _output;
		_output = nullptr;
		return;
	}

	_audioSuspended = true;
	resumeAudio();
}

void AmigaOS3MixerManager::suspendAudio() {
	if (_output)
		_output->stop();
	_audioSuspended = true;
}

int AmigaOS3MixerManager::resumeAudio() {
	if (!_output)
		return 0;

	_audioSuspended = false;
	_output->start();
	return 0;
}

bool AmigaOS3MixerManager::notifyEvent(const Common::Event &event) {
	return false;
}

void AmigaOS3MixerManager::refill() {
	if (_audioSuspended || !_output)
		return;

	BlockState &s = _output->state();
	if (!s.refill)
		return;

	// the block that is not playing (both are free while silence plays)
	const int block = s.playing == 0 ? 1 : 0;

	int16 *buf = _output->getBlock(block);
	const int processed = _mixer->mixCallback((byte *)buf, _samples * 4);
	if (processed < _samples)
		memset(buf + processed * 2, 0, (_samples - processed) * 4);

	Disable();
	if (s.queued == kSilence)
		_output->queueBlock(block);
	s.refill = 0;
	Enable();
}
