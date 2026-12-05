#pragma once
#include <cstdint>
class Deserializer;
class Serializer;
class MIDICable {
public:
	bool hasDefaultVelocityToLevelSet() const { return false; }
	int32_t defaultVelocityToLevel{0};
	void writeReferenceToFile(Serializer&) {}
};
namespace MIDIDeviceManager {
inline MIDICable* readDeviceReferenceFromFile(Deserializer&) { return nullptr; }
}
