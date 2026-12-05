#include "definitions_cxx.hpp"
#include "model/song/song.h"
#include "storage/storage_manager.h"

void Serializer::writeAbsoluteSyncLevelToFile(Song* song, char const* name, SyncLevel internalValue, bool onNewLine) {
	writeAttribute(name, song->convertSyncLevelFromInternalValueToFileValue(internalValue), onNewLine);
}

void Serializer::writeFirmwareVersion() {
	writeAttribute("firmwareVersion", "c1.3.0");
}
