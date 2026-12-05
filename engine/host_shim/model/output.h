#pragma once
#include "definitions_cxx.hpp"
class ModControllable;
class Output {
public:
	OutputType type{OutputType::SYNTH};
	ModControllable* toModControllable() { return nullptr; }
};
inline InstrumentClip* getCurrentInstrumentClip() { return nullptr; }
inline Clip* getCurrentClip() { return nullptr; }
