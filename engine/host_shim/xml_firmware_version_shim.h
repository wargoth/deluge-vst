#pragma once

#include "host_shim/engine_context.h"
#include "util/firmware_version.h"

#define song_firmware_version (::deluge::vst::getActiveContext().songFirmwareVersion)
