/*
 * Copyright © 2015-2024 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "definitions_cxx.hpp"
#include "stdint.h"

#include "EngineMkI.h"
#include "dx7note.h"
#include "engine.h"
#include "host_shim/engine_context.h"
#include "math_lut.h"
#include "memory/memory_allocator_interface.h"
#include <new>

gsl::owner<DxVoice*> DxEngine::solicitDxVoice() {
	return deluge::vst::getActiveContext().dxVoicePool.acquireRaw();
}

void DxEngine::dxVoiceUnassigned(gsl::owner<DxVoice*> dxVoice) {
	if (dxVoice) {
		deluge::vst::getActiveContext().dxVoicePool.recycle(dxVoice);
	}
}

DxPatch* DxEngine::newPatch(void) {
	void* memory = allocLowSpeed(sizeof(DxPatch));
	if (memory == nullptr) {
		FREEZE_WITH_ERROR("E457");
		return nullptr;
	}
	return new (memory) DxPatch;
}

DxEngine* getDxEngine() {
	deluge::vst::initImmutableTablesOnce();
	static const DxEngine immutableShim{};
	return const_cast<DxEngine*>(&immutableShim);
}
