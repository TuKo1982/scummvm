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

#ifndef PLATFORM_AMIGAOS3_H
#define PLATFORM_AMIGAOS3_H

#include "backends/modular-backend.h"

/**
 * Native AmigaOS 3.x backend (68040/68060/68080), modelled on the native
 * Atari backend: no SDL; the engines' timers and the audio run in processes
 * of their own.
 */
class OSystem_AmigaOS3 final : public ModularMixerBackend, public ModularGraphicsBackend {
public:
	OSystem_AmigaOS3();
	~OSystem_AmigaOS3() override;

	void initBackend() override;

	Common::MutexInternal *createMutex() override;
	uint32 getMillis(bool skipRecord = false) override;
	void delayMillis(uint msecs) override;
	void getTimeAndDate(TimeDate &td, bool skipRecord = false) const override;

	Common::HardwareInputSet *getHardwareInputSet() override;

	void quit() override;
	void fatalError() override;

	void logMessage(LogMessageType::Type type, const char *message) override;

	void addSysArchivesToSearchSet(Common::SearchSet &s, int priority) override;
	Common::Path getDefaultConfigFileName() override;
	Common::Path getDefaultLogFileName() override { return Common::Path(); }

private:
	uint64 readEClock() const;

	uint64 _startTicks = 0;
	uint32 _eclockFreq = 0;
};

#endif
