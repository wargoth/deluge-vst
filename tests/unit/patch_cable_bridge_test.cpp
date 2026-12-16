#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "common/param_bridge.h"
#include "common/patch_cable_bridge.h"
#include "host_shim/engine_context.h"
#include "host_shim/memory_shim.h"
#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/vst_sound.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugins/deluge_synth/SynthProcessor.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace params = deluge::modulation::params;

std::string readFixtureXml(const char* name) {
	std::ifstream in(std::filesystem::path(DELUGE_VST_FIXTURES_DIR) / name, std::ios::binary);
	REQUIRE(in.good());
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

uint32_t paramOnlyDesc(int32_t p) noexcept {
	ParamDescriptor d;
	d.setToHaveParamOnly(p);
	return d.data;
}

uint32_t cableDepthDesc(int32_t p, PatchSource targetSource) noexcept {
	ParamDescriptor d;
	d.setToHaveParamAndSource(p, targetSource);
	return d.data;
}

bool hasCableInSnapshot(const deluge::vst::PatchCableSnapshot& snap, PatchSource src, uint32_t destDesc,
                        int32_t* outAmount = nullptr, bool* outUsable = nullptr) noexcept {
	for (uint8_t i = 0; i < snap.numCables; ++i) {
		if (snap.cables[i].source == src && snap.cables[i].destinationDescriptor == destDesc) {
			if (outAmount != nullptr) {
				*outAmount = snap.cables[i].amountQ31;
			}
			if (outUsable != nullptr) {
				*outUsable = snap.cables[i].usable;
			}
			return true;
		}
	}
	return false;
}

void setSynthParamDenorm(deluge::vst::SynthProcessor& proc, const char* id, float val) {
	auto* p = proc.getApvts().getParameter(id);
	REQUIRE(p != nullptr);
	p->setValueNotifyingHost(p->convertTo0to1(val));
}

void setSynthParamNorm(deluge::vst::SynthProcessor& proc, const char* id, float norm) {
	auto* p = proc.getApvts().getParameter(id);
	REQUIRE(p != nullptr);
	p->setValueNotifyingHost(std::clamp(norm, 0.0f, 1.0f));
}

} // namespace

TEST_CASE("PatchCableBridgeTest: lookup helpers, LFO1-4 mapping, and volume destination routing",
          "[ws3][mod_matrix]") {
	using namespace deluge::vst;
	static_assert(kNumPatchSources == 15);

	// Exact LFO 1-4 mapping
	REQUIRE(SynthParamBridge::patchSourceShortName(PatchSource::LFO_GLOBAL_1) == "LFO1");
	REQUIRE(SynthParamBridge::patchSourceShortName(PatchSource::LFO_LOCAL_1) == "LFO2");
	REQUIRE(SynthParamBridge::patchSourceShortName(PatchSource::LFO_GLOBAL_2) == "LFO3");
	REQUIRE(SynthParamBridge::patchSourceShortName(PatchSource::LFO_LOCAL_2) == "LFO4");
	for (int s = 0; s < kNumPatchSources; ++s) {
		const auto name = SynthParamBridge::patchSourceShortName(static_cast<PatchSource>(s));
		REQUIRE_FALSE(name.empty());
		REQUIRE(name != "--");
	}
	REQUIRE(SynthParamBridge::patchSourceShortName(PatchSource::NONE) == "--");

	// Volume routing rules matching Sound::ensureKnobReferencesCorrectVolume()
	REQUIRE(SynthParamBridge::resolveVolumeModDestination(PatchSource::VELOCITY) == params::LOCAL_VOLUME);
	REQUIRE(SynthParamBridge::resolveVolumeModDestination(PatchSource::SIDECHAIN)
	        == params::GLOBAL_VOLUME_POST_REVERB_SEND);
	REQUIRE(SynthParamBridge::resolveModDestParamId("volume", PatchSource::VELOCITY) == params::LOCAL_VOLUME);
	REQUIRE(SynthParamBridge::resolveModDestParamId("volume", PatchSource::SIDECHAIN)
	        == params::GLOBAL_VOLUME_POST_REVERB_SEND);
	REQUIRE(SynthParamBridge::isVolumeModDestination(params::LOCAL_VOLUME));
	REQUIRE(SynthParamBridge::isVolumeModDestination(params::GLOBAL_VOLUME_POST_FX));
	REQUIRE(SynthParamBridge::isVolumeModDestination(params::GLOBAL_VOLUME_POST_REVERB_SEND));
	REQUIRE_FALSE(SynthParamBridge::isVolumeModDestination(params::LOCAL_LPF_FREQ));

	// Round-trip every patched APVTS parameter
	constexpr std::array<const char*, 49> kPatchedApvtsIds = {
	    "osc1_vol",     "osc1_pw",      "osc1_wave",    "osc2_vol",     "osc2_pw",      "osc2_wave",
	    "noise_vol",    "mod1_vol",     "mod1_fb",      "mod2_vol",     "mod2_fb",      "car1_fb",
	    "car2_fb",      "volume",       "pan",          "pitch",        "wavefold",     "lpf_freq",
	    "lpf_res",      "lpf_morph",    "hpf_freq",     "hpf_res",      "hpf_morph",    "env1_attack",
	    "env1_decay",   "env1_sustain", "env1_release", "env2_attack",  "env2_decay",   "env2_sustain",
	    "env2_release", "env3_attack",  "env3_decay",   "env3_sustain", "env3_release", "env4_attack",
	    "env4_decay",   "env4_sustain", "env4_release", "lfo1_rate",    "lfo2_rate",    "lfo3_rate",
	    "lfo4_rate",    "arp_rate",     "modfx_rate",   "modfx_depth",  "delay_rate",   "delay_feedback",
	    "reverb_amount",
	};
	for (const char* id : kPatchedApvtsIds) {
		const int32_t engineId = SynthParamBridge::patchedEngineParamIdForApvtsId(id);
		REQUIRE(engineId >= 0);
		REQUIRE(engineId < params::GLOBAL_NONE);
		REQUIRE(SynthParamBridge::apvtsIdForPatchedEngineParamId(engineId) == id);
		REQUIRE_FALSE(SynthParamBridge::patchDestinationDisplayName(engineId).empty());
		REQUIRE(SynthParamBridge::patchDestinationDisplayName(engineId) != "Unknown");
	}
	REQUIRE(SynthParamBridge::patchDestinationDisplayName(params::LOCAL_VOLUME) == "Volume (Local)");
	REQUIRE(SynthParamBridge::patchDestinationDisplayName(params::GLOBAL_VOLUME_POST_REVERB_SEND)
	        == "Volume (Sidechain)");
	REQUIRE(SynthParamBridge::patchDestinationDisplayName(params::GLOBAL_VOLUME_POST_FX) == "Volume (Post-FX)");
	REQUIRE(SynthParamBridge::patchedEngineParamIdForApvtsId("portamento") == -1);
}

TEST_CASE("PatchCableBridgeTest: red-then-green RT-safety with LazyParamNodeVector automation nodes",
          "[ws3][rt_safety][mod_matrix]") {
	using namespace deluge::vst;

	auto ctx = std::make_unique<EngineContext>();
	Song song(ctx->song);
	ScopedEngineContext scope(*ctx);
	currentSong = &song;

	auto sound = std::make_unique<VstSound>();
	ParamManagerForTimeline pm;
	REQUIRE(pm.setupWithPatching() == Error::NONE);
	VstSound::initParams(&pm);
	sound->setupAsDefaultSynth(&pm);
	REQUIRE(pm.ensureExpressionParamSetExists());

	ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
	auto* pcs = pm.getPatchCableSet();
	auto* msPatch = ms->addParamCollectionAndId(pcs, pm.getPatchCableSetSummary(), 0);
	pcs->setupPatching(msPatch);
	sound->patcher.performInitialPatching(*sound, pm);
	sound->reassessRenderSkippingStatus(ms->addSoundFlags());

	// 1. RED check: direct PatchCableSet::deletePatchCable() on an automated cable frees LazyParamNodeVector on RT.
	{
		ParamDescriptor lpfDesc;
		lpfDesc.setToHaveParamOnly(params::LOCAL_LPF_FREQ);
		const uint8_t idx = pcs->getPatchCableIndex(PatchSource::ENVELOPE_1, lpfDesc, msPatch, true);
		REQUIRE(idx != 255);
		pcs->patchCables[idx].param.setCurrentValueBasicForSetup(536870912);
		REQUIRE(pcs->patchCables[idx].param.setNodeAtPos(0, 536870912, false) >= 0);
		REQUIRE(pcs->patchCables[idx].param.setNodeAtPos(96, 268435456, true) >= 0);
		REQUIRE(pcs->patchCables[idx].param.nodes.get() != nullptr);

#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
		if (hasGlobalNewRtTrap()) {
			resetRtAllocViolationCounts();
			{
				RtAllocGuard guard;
				pcs->deletePatchCable(msPatch, idx);
			}
			REQUIRE(getRtDeallocViolationCount() > 0);
		}
#else
		pcs->deletePatchCable(msPatch, idx);
#endif
	}

	// 2. GREEN check: PatchCableBridge Upsert, Delete (with real LazyParamNodeVector nodes!), and ClearAll produce
	//    0 allocations and 0 deallocations under RtAllocGuard.
	PatchCableBridge bridge;
	{
		ParamDescriptor lpfDesc;
		lpfDesc.setToHaveParamOnly(params::LOCAL_LPF_FREQ);
		const uint8_t idx1 = pcs->getPatchCableIndex(PatchSource::ENVELOPE_1, lpfDesc, msPatch, true);
		REQUIRE(idx1 != 255);
		pcs->patchCables[idx1].param.setCurrentValueBasicForSetup(400000000);
		REQUIRE(pcs->patchCables[idx1].param.setNodeAtPos(0, 400000000, false) >= 0);
		REQUIRE(pcs->patchCables[idx1].param.setNodeAtPos(48, 200000000, true) >= 0);

		ParamDescriptor resDesc;
		resDesc.setToHaveParamOnly(params::LOCAL_LPF_RESONANCE);
		const uint8_t idx2 = pcs->getPatchCableIndex(PatchSource::LFO_GLOBAL_1, resDesc, msPatch, true);
		REQUIRE(idx2 != 255);
		pcs->patchCables[idx2].param.setCurrentValueBasicForSetup(300000000);
		REQUIRE(pcs->patchCables[idx2].param.setNodeAtPos(0, 300000000, false) >= 0);

		const uint8_t idx3 = pcs->getPatchCableIndex(PatchSource::VELOCITY, resDesc, msPatch, true);
		REQUIRE(idx3 != 255);
		pcs->patchCables[idx3].param.setCurrentValueBasicForSetup(250000000);
		REQUIRE(pcs->patchCables[idx3].param.setNodeAtPos(0, 250000000, false) >= 0);

		ModCommand delCmd{ModCommand::Kind::DeleteCable, 1, 1, PatchSource::ENVELOPE_1, lpfDesc.data, 0};
		ModCommand upsertCmd{ModCommand::Kind::UpsertCable, 1, 2, PatchSource::LFO_LOCAL_1, lpfDesc.data, 350000000};
		ModCommand clearCmd{ModCommand::Kind::ClearAllForDestination, 1, 3, PatchSource::NONE, resDesc.data, 0};

		resetRtAllocViolationCounts();
		{
			RtAllocGuard guard;
			bool mod1 = false, mod2 = false, mod3 = false;
			REQUIRE(bridge.applyCommandToEngine(delCmd, *sound, pm, song, true, mod1));
			REQUIRE(mod1);
			REQUIRE(bridge.applyCommandToEngine(upsertCmd, *sound, pm, song, true, mod2));
			REQUIRE(mod2);
			REQUIRE(bridge.applyCommandToEngine(clearCmd, *sound, pm, song, true, mod3));
			REQUIRE(mod3);
			bridge.publishSnapshot(pm, 1, 3, true);
		}
		REQUIRE(getRtAllocViolationCount() == 0);
		REQUIRE(getRtDeallocViolationCount() == 0);
		REQUIRE(bridge.retiredNodeCountApprox() == 3u);
		bridge.drainRetiredNodes();
		REQUIRE(bridge.retiredNodeCountApprox() == 0u);
	}

	// 3. GREEN check on full SynthProcessor::processBlock with queued Upsert/Delete/Clear commands.
	{
		SynthProcessor proc;
		proc.prepareToPlay(44100.0, 64);

		REQUIRE(proc.pushModCommand(PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_LPF_FREQ), 450000000));
		REQUIRE(proc.pushModCommand(PatchSource::ENVELOPE_1, paramOnlyDesc(params::LOCAL_HPF_FREQ), 300000000));

		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);

		resetRtAllocViolationCounts();
		{
			RtAllocGuard guard;
			proc.processBlock(audio, midi);
			audio.clear();
			juce::MidiBuffer empty;
			proc.processBlock(audio, empty);
		}
		REQUIRE(getRtAllocViolationCount() == 0);
		REQUIRE(getRtDeallocViolationCount() == 0);

		const auto snap = proc.getPatchCableBridge().readSnapshot();
		REQUIRE(hasCableInSnapshot(snap, PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_LPF_FREQ)));
		REQUIRE(hasCableInSnapshot(snap, PatchSource::ENVELOPE_1, paramOnlyDesc(params::LOCAL_HPF_FREQ)));

		// Delete via amount == 0 and multi-cable ClearAllForDestination (including a 2nd-order depth cable)
		// under RtAllocGuard
		REQUIRE(proc.pushModCommand(PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_LPF_FREQ), 0));
		REQUIRE(proc.pushModCommand(PatchSource::VELOCITY, paramOnlyDesc(params::LOCAL_HPF_FREQ), 250000000));
		REQUIRE(proc.pushModCommand(PatchSource::LFO_LOCAL_1, paramOnlyDesc(params::LOCAL_HPF_FREQ), -200000000));
		REQUIRE(proc.pushModCommand(PatchSource::RANDOM, cableDepthDesc(params::LOCAL_HPF_FREQ, PatchSource::ENVELOPE_1),
		                            200000000));
		proc.processBlock(audio, midi);
		REQUIRE(proc.clearModForDestination(paramOnlyDesc(params::LOCAL_HPF_FREQ)));

		resetRtAllocViolationCounts();
		{
			RtAllocGuard guard;
			audio.clear();
			juce::MidiBuffer empty;
			proc.processBlock(audio, empty);
		}
		REQUIRE(getRtAllocViolationCount() == 0);
		REQUIRE(getRtDeallocViolationCount() == 0);

		const auto snapAfter = proc.getPatchCableBridge().readSnapshot();
		REQUIRE_FALSE(hasCableInSnapshot(snapAfter, PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_LPF_FREQ)));
		REQUIRE_FALSE(hasCableInSnapshot(snapAfter, PatchSource::ENVELOPE_1, paramOnlyDesc(params::LOCAL_HPF_FREQ)));
		REQUIRE_FALSE(hasCableInSnapshot(snapAfter, PatchSource::VELOCITY, paramOnlyDesc(params::LOCAL_HPF_FREQ)));
		REQUIRE_FALSE(hasCableInSnapshot(snapAfter, PatchSource::LFO_LOCAL_1, paramOnlyDesc(params::LOCAL_HPF_FREQ)));
		REQUIRE_FALSE(hasCableInSnapshot(snapAfter, PatchSource::RANDOM,
		                                 cableDepthDesc(params::LOCAL_HPF_FREQ, PatchSource::ENVELOPE_1)));
		proc.releaseResources();
	}
}

TEST_CASE("PatchCableBridgeTest: domain validation, editable usability flip, depth cascade delete, and >32 limit",
          "[ws3][mod_matrix]") {
	using namespace deluge::vst;

	SynthProcessor proc;
	proc.prepareToPlay(44100.0, 64);
	juce::AudioBuffer<float> audio(2, 64);
	juce::MidiBuffer midi;

	// 1. Volume routing: VELOCITY -> LOCAL_VOLUME & SIDECHAIN -> GLOBAL_VOLUME_POST_REVERB_SEND succeed;
	//    ENVELOPE_0 -> LOCAL_VOLUME & GLOBAL_VOLUME_POST_FX are rejected; LFO_LOCAL_1 -> global param rejected.
	REQUIRE(proc.pushModCommand(PatchSource::VELOCITY,
	                            paramOnlyDesc(SynthParamBridge::resolveModDestParamId("volume", PatchSource::VELOCITY)),
	                            500000000));
	REQUIRE(proc.pushModCommand(
	    PatchSource::SIDECHAIN,
	    paramOnlyDesc(SynthParamBridge::resolveModDestParamId("volume", PatchSource::SIDECHAIN)), -400000000));
	REQUIRE_FALSE(proc.pushModCommand(PatchSource::ENVELOPE_0, paramOnlyDesc(params::LOCAL_VOLUME), 300000000));
	REQUIRE_FALSE(proc.pushModCommand(PatchSource::VELOCITY, paramOnlyDesc(params::GLOBAL_VOLUME_POST_FX), 300000000));
	REQUIRE_FALSE(proc.pushModCommand(PatchSource::LFO_LOCAL_1, paramOnlyDesc(params::GLOBAL_REVERB_AMOUNT), 300000000));

	proc.processBlock(audio, midi);
	auto snap = proc.getPatchCableBridge().readSnapshot();
	REQUIRE(hasCableInSnapshot(snap, PatchSource::SIDECHAIN, paramOnlyDesc(params::GLOBAL_VOLUME_POST_REVERB_SEND)));

	// 2. EDITABLE cable (e.g. noise_vol == 0 -> usable == false; rises -> usable == true)
	setSynthParamNorm(proc, "noise_vol", 0.0f);
	proc.processBlock(audio, midi);
	REQUIRE(proc.pushModCommand(PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_NOISE_VOLUME), 350000000));
	proc.processBlock(audio, midi);
	snap = proc.getPatchCableBridge().readSnapshot();
	bool noiseUsable = true;
	REQUIRE(hasCableInSnapshot(snap, PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_NOISE_VOLUME), nullptr,
	                           &noiseUsable));
	REQUIRE_FALSE(noiseUsable);

	setSynthParamNorm(proc, "noise_vol", 0.5f);
	proc.processBlock(audio, midi);
	snap = proc.getPatchCableBridge().readSnapshot();
	REQUIRE(hasCableInSnapshot(snap, PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_NOISE_VOLUME), nullptr,
	                           &noiseUsable));
	REQUIRE(noiseUsable);

	// 3. 2nd-order depth cable queued in the SAME block (before processBlock) + cascade-deletion
	REQUIRE(proc.pushModCommand(PatchSource::ENVELOPE_1, paramOnlyDesc(params::LOCAL_LPF_FREQ), 400000000));
	const uint32_t depthDest = cableDepthDesc(params::LOCAL_LPF_FREQ, PatchSource::ENVELOPE_1);
	REQUIRE(proc.canSourcePatchToParam(PatchSource::VELOCITY, depthDest));
	REQUIRE(proc.pushModCommand(PatchSource::VELOCITY, depthDest, 300000000));
	proc.processBlock(audio, midi);
	snap = proc.getPatchCableBridge().readSnapshot();
	REQUIRE(hasCableInSnapshot(snap, PatchSource::VELOCITY, depthDest));

	REQUIRE(proc.deleteModCable(PatchSource::ENVELOPE_1, paramOnlyDesc(params::LOCAL_LPF_FREQ)));
	proc.processBlock(audio, midi);
	snap = proc.getPatchCableBridge().readSnapshot();
	REQUIRE_FALSE(hasCableInSnapshot(snap, PatchSource::ENVELOPE_1, paramOnlyDesc(params::LOCAL_LPF_FREQ)));
	REQUIRE_FALSE(hasCableInSnapshot(snap, PatchSource::VELOCITY, depthDest));

	// 3b. 2nd-order depth validation on volume routes uses topSource + target-existence check
	REQUIRE(proc.canSourcePatchToParam(PatchSource::LFO_GLOBAL_1,
	                                   cableDepthDesc(params::GLOBAL_VOLUME_POST_REVERB_SEND, PatchSource::SIDECHAIN)));
	REQUIRE_FALSE(proc.canSourcePatchToParam(
	    PatchSource::SIDECHAIN, cableDepthDesc(params::GLOBAL_VOLUME_POST_REVERB_SEND, PatchSource::LFO_GLOBAL_1)));
	REQUIRE_FALSE(proc.pushModCommand(
	    PatchSource::SIDECHAIN, cableDepthDesc(params::GLOBAL_VOLUME_POST_REVERB_SEND, PatchSource::LFO_GLOBAL_1),
	    250000000));
	REQUIRE(proc.pushModCommand(PatchSource::LFO_GLOBAL_1,
	                            cableDepthDesc(params::GLOBAL_VOLUME_POST_REVERB_SEND, PatchSource::SIDECHAIN),
	                            250000000));
	proc.processBlock(audio, midi);
	snap = proc.getPatchCableBridge().readSnapshot();
	REQUIRE(hasCableInSnapshot(snap, PatchSource::LFO_GLOBAL_1,
	                           cableDepthDesc(params::GLOBAL_VOLUME_POST_REVERB_SEND, PatchSource::SIDECHAIN)));

	// 4. Cap at kMaxNumPatchCables (32)
	const std::array<int32_t, 12> destParams = {
	    params::LOCAL_OSC_A_VOLUME,   params::LOCAL_OSC_A_PHASE_WIDTH, params::LOCAL_OSC_A_WAVE_INDEX,
	    params::LOCAL_OSC_B_VOLUME,   params::LOCAL_OSC_B_PHASE_WIDTH, params::LOCAL_OSC_B_WAVE_INDEX,
	    params::LOCAL_LPF_FREQ,       params::LOCAL_LPF_RESONANCE,     params::LOCAL_HPF_FREQ,
	    params::LOCAL_HPF_RESONANCE,  params::LOCAL_PAN,               params::LOCAL_PITCH_ADJUST,
	};
	const std::array<PatchSource, 4> sources = {
	    PatchSource::LFO_GLOBAL_1,
	    PatchSource::LFO_LOCAL_1,
	    PatchSource::ENVELOPE_1,
	    PatchSource::ENVELOPE_2,
	};
	int added = 0;
	for (int32_t dp : destParams) {
		for (PatchSource s : sources) {
			if (proc.getPatchCableBridge().readSnapshot().numCables >= kMaxNumPatchCables) {
				break;
			}
			if (proc.pushModCommand(s, paramOnlyDesc(dp), 200000000)) {
				proc.processBlock(audio, midi);
				++added;
			}
		}
	}
	REQUIRE(added > 0);
	REQUIRE(proc.getPatchCableBridge().readSnapshot().numCables == kMaxNumPatchCables);
	// 33rd cable must be rejected cleanly
	REQUIRE_FALSE(proc.pushModCommand(PatchSource::RANDOM, paramOnlyDesc(params::LOCAL_FOLD), 200000000));
	proc.releaseResources();
}

TEST_CASE("PatchCableBridgeTest: untouched bit-identical XML, offline edits, pending-queue save, and notePattern",
          "[ws3][mod_matrix][state]") {
	using namespace deluge::vst;
	const std::string vaXml = readFixtureXml("va_subtractive_lead.xml");

	// 1. Untouched preset export preserves original engine-normalized XML bit-identically across reload/sync
	{
		SynthProcessor proc;
		REQUIRE(proc.loadDelugeXmlPreset(vaXml, "VA") == Error::NONE);
		const std::string exportedOffline = proc.exportDelugeXmlPreset();
		proc.prepareToPlay(44100.0, 64);
		REQUIRE(proc.loadDelugeXmlPreset(vaXml, "VA_live") == Error::NONE);
		const std::string exportedWhileSyncing = proc.exportDelugeXmlPreset();
		REQUIRE(exportedWhileSyncing == exportedOffline);
		REQUIRE(proc.loadDelugeXmlPreset(exportedOffline, "VA_reloaded") == Error::NONE);
		proc.flushPendingPresetForTesting();
		REQUIRE(proc.exportDelugeXmlPreset() == exportedOffline);
		REQUIRE_FALSE(proc.getPatchCableBridge().readSnapshot().hasLocalEdits);
		proc.releaseResources();
	}

	// 2. Offline (!isPrepared_) cable + notePattern edits round-trip cleanly and reload resets hasLocalEdits
	{
		SynthProcessor proc;
		REQUIRE(proc.loadDelugeXmlPreset(vaXml, "VA") == Error::NONE);
		REQUIRE(proc.pushModCommand(PatchSource::LFO_LOCAL_1, paramOnlyDesc(params::LOCAL_PAN), 600000000));
		REQUIRE(proc.getPatchCableBridge().readSnapshot().hasLocalEdits);

		std::array<int8_t, PATTERN_MAX_BUFFER_SIZE> pat{};
		for (std::size_t i = 0; i < PATTERN_MAX_BUFFER_SIZE; ++i) {
			pat[i] = static_cast<int8_t>(i / 2);
		}
		proc.setArpNotePattern(pat);

		const std::string exported = proc.exportDelugeXmlPreset();
		REQUIRE(exported != vaXml);

		juce::MemoryBlock state;
		proc.getStateInformation(state);

		SynthProcessor procReload;
		procReload.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
		const auto snapReload = procReload.getPatchCableBridge().readSnapshot();
		int32_t amt = 0;
		REQUIRE(hasCableInSnapshot(snapReload, PatchSource::LFO_LOCAL_1, paramOnlyDesc(params::LOCAL_PAN), &amt));
		REQUIRE(amt == 600000000);
		REQUIRE(procReload.getArpNotePattern() == pat);
		REQUIRE_FALSE(snapReload.hasLocalEdits);
	}

	// 3. Pending-queue edit saved BEFORE next processBlock() still round-trips via pendingModShadow_!
	{
		SynthProcessor proc;
		REQUIRE(proc.loadDelugeXmlPreset(vaXml, "VA") == Error::NONE);
		proc.prepareToPlay(44100.0, 64);

		// Push TWO distinct mod commands and immediately call export & getStateInformation WITHOUT running processBlock!
		REQUIRE(proc.pushModCommand(PatchSource::RANDOM, paramOnlyDesc(params::LOCAL_LPF_RESONANCE), 420000000));
		REQUIRE(proc.pushModCommand(PatchSource::VELOCITY, paramOnlyDesc(params::LOCAL_PAN), -310000000));

		const std::string exportedBeforeBlock = proc.exportDelugeXmlPreset();
		juce::MemoryBlock stateBeforeBlock;
		proc.getStateInformation(stateBeforeBlock);

		// Now run processBlock and verify identical export after audio consumes the queue
		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer empty;
		proc.processBlock(audio, empty);
		const std::string exportedAfterBlock = proc.exportDelugeXmlPreset();
		REQUIRE(exportedBeforeBlock == exportedAfterBlock);

		SynthProcessor procCheck;
		procCheck.setStateInformation(stateBeforeBlock.getData(), static_cast<int>(stateBeforeBlock.getSize()));
		int32_t amt1 = 0;
		int32_t amt2 = 0;
		const auto snapCheck = procCheck.getPatchCableBridge().readSnapshot();
		REQUIRE(hasCableInSnapshot(snapCheck, PatchSource::RANDOM,
		                           paramOnlyDesc(params::LOCAL_LPF_RESONANCE), &amt1));
		REQUIRE(amt1 == 420000000);
		REQUIRE(hasCableInSnapshot(snapCheck, PatchSource::VELOCITY,
		                           paramOnlyDesc(params::LOCAL_PAN), &amt2));
		REQUIRE(amt2 == -310000000);

		// Reloading a new preset clears hasLocalEdits
		REQUIRE(proc.loadDelugeXmlPreset(vaXml, "VA2") == Error::NONE);
		proc.processBlock(audio, empty);
		REQUIRE_FALSE(proc.getPatchCableBridge().readSnapshot().hasLocalEdits);
		proc.releaseResources();
	}

	// 4. notePattern[16] runtime update (including step 0 non-zero and active arp notes) under RtAllocGuard produces 0 RT allocations
	{
		SynthProcessor proc;
		proc.prepareToPlay(44100.0, 64);
		auto* arpModeParam = proc.getApvts().getParameter("arp_mode");
		REQUIRE(arpModeParam != nullptr);
		arpModeParam->setValueNotifyingHost(1.0f);
		auto* arpNoteModeParam = proc.getApvts().getParameter("arp_note_mode");
		REQUIRE(arpNoteModeParam != nullptr);
		arpNoteModeParam->setValueNotifyingHost(arpNoteModeParam->convertTo0to1(8.0f)); // Pattern

		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer midi;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(100)), 0);
		proc.processBlock(audio, midi);

		// Step 0 set to 5 (non-zero!) must persist without being zeroed by setArpNotePattern()
		std::array<int8_t, PATTERN_MAX_BUFFER_SIZE> pat{5, 1, 0, 2, 1, 3, 2, 4, 0, 1, 2, 3, 4, 5, 6, 7};
		proc.setArpNotePattern(pat);

		midi.clear();
		resetRtAllocViolationCounts();
		{
			RtAllocGuard guard;
			proc.processBlock(audio, midi);
		}
		REQUIRE(getRtAllocViolationCount() == 0);
		REQUIRE(getRtDeallocViolationCount() == 0);
		REQUIRE(proc.getArpNotePattern() == pat);
		proc.releaseResources();
	}
}

TEST_CASE("PatchCableBridgeTest: DX7 engineMode/opMask sync, Synth & FX telemetry atomics and stage masks",
          "[ws3][telemetry]") {
	using namespace deluge::vst;

	// 1. DX7 telemetry & engineMode/opMask sync
	{
		const std::string dxXml = readFixtureXml("dx7_epiano.xml");
		SynthProcessor proc;
		REQUIRE(proc.loadDelugeXmlPreset(dxXml, "DX7") == Error::NONE);
		auto dx = proc.getDx7Telemetry(0);
		REQUIRE(dx.osc1IsDx7);
		REQUIRE_FALSE(dx.osc2IsDx7);
		REQUIRE(dx.engineMode == 1);
		REQUIRE(dx.algorithm >= 1);
		REQUIRE(dx.algorithm <= 32);

		proc.prepareToPlay(44100.0, 64);
		proc.setDx7EngineMode(0, 2);
		proc.setDx7OpMask(0, 0x2Au);
		proc.setDx7Feedback(0, 6);
		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer midi;
		proc.processBlock(audio, midi);

		dx = proc.getDx7Telemetry(0);
		REQUIRE(dx.engineMode == 2);
		REQUIRE(dx.opMask == 0x2Au);
		REQUIRE(dx.feedback == 6);
		const std::string exported = proc.exportDelugeXmlPreset();
		REQUIRE(exported.find("dx7enginemode=\"2\"") != std::string::npos);
		proc.releaseResources();
	}

	// 2. SynthProcessor telemetry atomics: stageActiveMask_, envLevel_, lfoPhase_, compGrDb_, sidechainDuckGain_, arpStepIndex_
	{
		SynthProcessor proc;
		proc.prepareToPlay(44100.0, 64);
		setSynthParamNorm(proc, "lpf_freq", 0.4f);
		setSynthParamNorm(proc, "wavefold", 0.3f);
		setSynthParamNorm(proc, "srr", 0.4f);
		setSynthParamDenorm(proc, "modfx_type", 2.0f);
		setSynthParamDenorm(proc, "bass", 0.5f);
		setSynthParamNorm(proc, "delay_feedback", 0.4f);
		setSynthParamNorm(proc, "reverb_amount", 0.3f);
		setSynthParamNorm(proc, "comp_thresh", 0.85f);
		setSynthParamNorm(proc, "comp_ratio", 0.8f);
		setSynthParamNorm(proc, "comp_attack", 0.0f);
		setSynthParamNorm(proc, "sidechain_duck", 0.5f);
		setSynthParamDenorm(proc, "arp_mode", 1.0f);
		REQUIRE(proc.pushModCommand(PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_LPF_FREQ), 400000000));
		REQUIRE(proc.pushModCommand(PatchSource::SIDECHAIN, paramOnlyDesc(params::GLOBAL_VOLUME_POST_REVERB_SEND),
		                            -500000000));

		juce::AudioBuffer<float> audio(2, 64);
		juce::MidiBuffer midi;
		juce::MidiBuffer empty;
		midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(120)), 0);
		for (int b = 0; b < 8; ++b) {
			audio.clear();
			proc.processBlock(audio, b == 0 ? midi : empty);
		}
		const uint16_t mask = proc.getStageActiveMask();
		// Expect filter(0), fold(1), srr(2), modfx(3), eq(4), delay(5), reverb(7), comp(8), sidechain(9)
		REQUIRE((mask & (1u << 0)) != 0u);
		REQUIRE((mask & (1u << 1)) != 0u);
		REQUIRE((mask & (1u << 2)) != 0u);
		REQUIRE((mask & (1u << 3)) != 0u);
		REQUIRE((mask & (1u << 4)) != 0u);
		REQUIRE((mask & (1u << 5)) != 0u);
		REQUIRE((mask & (1u << 7)) != 0u);
		REQUIRE((mask & (1u << 8)) != 0u);
		REQUIRE((mask & (1u << 9)) != 0u);
		REQUIRE(proc.getEnvLevel(0) > 0.0f);
		REQUIRE(proc.getCompressorGrDb() > 0.0f);
		REQUIRE(proc.getLfoPhase(0) >= 0.0f);
		REQUIRE(proc.getLfoPhase(0) < 1.0f);
		REQUIRE(proc.getSidechainDuckGain() >= 0.0f);
		REQUIRE(proc.getSidechainDuckGain() <= 1.0f);
		REQUIRE(proc.getArpStepIndex() >= 0);
		REQUIRE(proc.getArpStepIndex() < 16);
		proc.releaseResources();
	}
}

TEST_CASE("PatchCableBridgeTest: 3-thread TSan concurrency (audio + UI + host worker)", "[ws3][tsan][mod_matrix]") {
	using namespace deluge::vst;
	const std::string vaXml = readFixtureXml("va_subtractive_lead.xml");

	SynthProcessor proc;
	REQUIRE(proc.loadDelugeXmlPreset(vaXml, "TSan") == Error::NONE);
	proc.prepareToPlay(44100.0, 64);

	std::atomic<bool> stop{false};

	// Thread 1: UI thread pushing mod commands + reading snapshots + reading telemetry
	std::thread uiThread([&]() {
		for (int i = 0; i < 64; ++i) {
			const int32_t amt = ((i % 4) == 3) ? 0 : ((i % 2 == 0) ? 350000000 : -250000000);
			(void)proc.pushModCommand(PatchSource::LFO_GLOBAL_1, paramOnlyDesc(params::LOCAL_LPF_FREQ), amt);
			(void)proc.pushModCommand(PatchSource::ENVELOPE_1, paramOnlyDesc(params::LOCAL_HPF_FREQ), 200000000);
			const auto snap = proc.getPatchCableBridge().readSnapshot();
			REQUIRE(snap.numCables <= kMaxNumPatchCables);
			(void)proc.getStageActiveMask();
			(void)proc.getLfoPhase(0);
			(void)proc.getEnvLevel(0);
			(void)proc.getDx7Telemetry(0);
			std::this_thread::sleep_for(std::chrono::microseconds(250));
		}
		stop.store(true, std::memory_order_release);
	});

	// Thread 2: Host worker thread concurrently saving/reloading state + reading snapshots
	std::thread hostThread([&]() {
		int iter = 0;
		while (!stop.load(std::memory_order_acquire)) {
			juce::MemoryBlock state;
			proc.getStateInformation(state);
			REQUIRE(state.getSize() > 0);
			if ((iter % 8) == 5) {
				proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
			}
			const auto snap = proc.getPatchCableBridge().readSnapshot();
			REQUIRE(snap.numCables <= kMaxNumPatchCables);
			++iter;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	});

	// Thread 3 (current): Audio thread calling processBlock
	juce::AudioBuffer<float> audio(2, 64);
	int block = 0;
	while (!stop.load(std::memory_order_acquire) || block < 16) {
		audio.clear();
		juce::MidiBuffer midi;
		if (block % 8 == 0) {
			midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
		}
		else if (block % 8 == 6) {
			midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
		}
		proc.processBlock(audio, midi);
		for (int i = 0; i < 64; ++i) {
			REQUIRE(std::isfinite(audio.getSample(0, i)));
			REQUIRE(std::isfinite(audio.getSample(1, i)));
		}
		++block;
	}

	uiThread.join();
	hostThread.join();
	proc.releaseResources();
}
