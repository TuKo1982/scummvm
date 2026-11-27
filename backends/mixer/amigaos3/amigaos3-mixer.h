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

#ifndef BACKENDS_MIXER_AMIGAOS3_H
#define BACKENDS_MIXER_AMIGAOS3_H

#include "backends/mixer/mixer.h"
#include "common/events.h"
#include "common/str.h"

struct Process;

class AmigaOS3AudioOutput;

/**
 * Single-threaded mixer, as on the native Atari port: the output plays two
 * blocks in turn; when one starts, its interrupt asks for the other one,
 * which update() (called from the event loop) mixes and queues. If update()
 * comes too late, a block of silence plays instead of a repeated block.
 *
 * Outputs: ARNE (SAGA 16-bit stereo channel, Vampire V4) or AHI.
 */
class AmigaOS3MixerManager : public MixerManager, Common::EventObserver {
public:
	AmigaOS3MixerManager();
	~AmigaOS3MixerManager() override;

	void init() override;
	void update() {}	// the audio process mixes (kept for the OSystem loop)

	void suspendAudio() override;
	int resumeAudio() override;
	bool isNullDevice() const override { return _output == nullptr; }

	bool notifyEvent(const Common::Event &event) override;


private:
	static void audioProcEntry();
	bool startAudioProcess();
	void stopAudioProcess();
	void refill();

	struct Process *_audioProc = nullptr;
	signed char _handshakeSig = -1;

	AmigaOS3AudioOutput *_output = nullptr;
	int _outputRate = 0;
	int _samples = 0;

};

#endif
