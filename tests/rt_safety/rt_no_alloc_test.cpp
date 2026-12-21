#include <catch2/catch_test_macros.hpp>

#include "host_shim/engine_context.h"
#include "host_shim/memory_shim.h"
#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/vst_sound.h"
#include "dsp/delay/delay_buffer.h"
#include "model/global_effectable/global_effectable.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include <array>
#include <cstdint>
#include <vector>

TEST_CASE("RtNoAllocTest: zero allocations/deallocations across Sound + GlobalEffectable stress paths",
          "[ws3][rt_safety]") {
	auto ctx = std::make_unique<deluge::vst::EngineContext>();
	Song song(ctx->song);
	deluge::vst::ScopedEngineContext scope(*ctx);
	currentSong = &song;

	auto sound = std::make_unique<deluge::vst::VstSound>();
	ParamManagerForTimeline pm;
	REQUIRE(pm.setupWithPatching() == Error::NONE);
	deluge::vst::VstSound::initParams(&pm);
	sound->setupAsDefaultSynth(&pm);
	sound->arpSettings.mode = ArpMode::ARP;
	sound->arpSettings.noteMode = ArpNoteMode::PATTERN;
	sound->arpSettings.syncLevel = SYNC_LEVEL_16TH;

	REQUIRE(pm.ensureExpressionParamSetExists());
	deluge::vst::ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &pm);
	auto* patchCableSet = pm.getPatchCableSet();
	patchCableSet->setupPatching(ms->addParamCollectionAndId(patchCableSet, pm.getPatchCableSetSummary(), 0));
	sound->patcher.performInitialPatching(*sound, pm);
	sound->reassessRenderSkippingStatus(ms->addSoundFlags());

	// Also prepare a GlobalEffectable instance (DelugeFX path)
	GlobalEffectable fx;
	fx.prepareDSP();
	ParamManagerForTimeline fxPm;
	REQUIRE(fxPm.setupUnpatched() == Error::NONE);
	GlobalEffectable::initParams(&fxPm);
	deluge::vst::ModelStackStorage fxMsStorage;
	auto* fxMs = setupModelStackWithThreeMainThingsButNoNoteRow(fxMsStorage.raw(), &song, &fx, nullptr, &fxPm);

	constexpr int kBlockSize = 64;
	constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};

	deluge::vst::resetRtAllocViolationCounts();
	{
		deluge::vst::RtAllocGuard rtGuard;

		// 1. Fire 48 overlapping notes (voice stealing beyond 32-voice pool + Arpeggiator 128-note cap)
		for (int n = 0; n < 48; ++n) {
			sound->noteOn(ms, 36 + n, zeroMpe.data(), 0, 0, 0, 100, 16);
		}

		auto* patched = pm.getPatchedParamSet();
		auto* patchedSummary = pm.getPatchedParamSetSummary();

		constexpr std::array<ModFXType, 8> kAllModFX = {
		    ModFXType::NONE,    ModFXType::FLANGER,       ModFXType::CHORUS, ModFXType::PHASER,
		    ModFXType::CHORUS_STEREO, ModFXType::WARBLE, ModFXType::DIMENSION, ModFXType::GRAIN,
		};

		constexpr std::array<deluge::dsp::Reverb::Model, 3> kAllReverbs = {
		    deluge::dsp::Reverb::Model::FREEVERB,
		    deluge::dsp::Reverb::Model::MUTABLE,
		    deluge::dsp::Reverb::Model::DIGITAL,
		};

		for (int step = 0; step < 32; ++step) {
			// Sweep osc/mod volumes across -2147483648 (triggers PatchedParamSet -> PatchCableSet::setupPatching)
			const int32_t oscBVol = (step % 2 == 0) ? -2147483648 : 0x60000000;
			const int32_t mod0Vol = (step % 3 == 0) ? -2147483648 : 0x30000000;
			auto* msOscB = ms->addParam(patched, patchedSummary, deluge::modulation::params::LOCAL_OSC_B_VOLUME,
			                            &patched->params[deluge::modulation::params::LOCAL_OSC_B_VOLUME]);
			patched->params[deluge::modulation::params::LOCAL_OSC_B_VOLUME].setCurrentValueWithNoReversionOrRecording(
			    msOscB, oscBVol);
			auto* msMod0 = ms->addParam(patched, patchedSummary, deluge::modulation::params::LOCAL_MODULATOR_0_VOLUME,
			                            &patched->params[deluge::modulation::params::LOCAL_MODULATOR_0_VOLUME]);
			patched->params[deluge::modulation::params::LOCAL_MODULATOR_0_VOLUME]
			    .setCurrentValueWithNoReversionOrRecording(msMod0, mod0Vol);

			// Switch all ModFX types including GRAIN
			sound->setModFXType(kAllModFX[static_cast<std::size_t>(step) % kAllModFX.size()]);
			fx.setModFXType(kAllModFX[static_cast<std::size_t>(step + 1) % kAllModFX.size()]);

			// Sweep Delay rate across kMinSize..kMaxSize (fast + slow + settling)
			const int32_t delayRate = (step % 2 == 0) ? -0x70000000 : 0x70000000;
			patched->params[deluge::modulation::params::GLOBAL_DELAY_RATE].setCurrentValueBasicForSetup(delayRate);
			patched->params[deluge::modulation::params::GLOBAL_DELAY_FEEDBACK].setCurrentValueBasicForSetup(0x30000000);
			fxPm.getUnpatchedParamSet()
			    ->params[deluge::modulation::params::UNPATCHED_DELAY_RATE]
			    .setCurrentValueBasicForSetup(delayRate);
			fxPm.getUnpatchedParamSet()
			    ->params[deluge::modulation::params::UNPATCHED_DELAY_AMOUNT]
			    .setCurrentValueBasicForSetup(0x30000000);
			fxPm.getUnpatchedParamSet()
			    ->params[deluge::modulation::params::UNPATCHED_MOD_FX_DEPTH]
			    .setCurrentValueBasicForSetup(0x40000000);

			// Toggle Stutter
			if (step == 4) {
				sound->beginStutter(&pm);
				REQUIRE(ctx->stutterer.isStuttering(sound.get()));
			}
			else if (step == 8) {
				sound->endStutter(&pm);
				REQUIRE_FALSE(ctx->stutterer.isStuttering(sound.get()));
			}
			else if (step == 12) {
				fx.beginStutter(&fxPm);
				REQUIRE(ctx->stutterer.isStuttering(&fx));
			}
			else if (step == 16) {
				fx.endStutter(&fxPm);
				REQUIRE_FALSE(ctx->stutterer.isStuttering(&fx));
			}

			// Switch all 3 Reverb models
			if (step % 8 == 0) {
				ctx->reverb.setModel(kAllReverbs[(static_cast<std::size_t>(step) / 8) % kAllReverbs.size()]);
			}

			// Render VstSound (with synced arp tick forward while transport is playing)
			ctx->transport.isPlaying = true;
			sound->doTickForwardForArp(ms, static_cast<uint32_t>(step * 24));
			sound->reassessRenderSkippingStatus(ms->addSoundFlags());
			std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
			std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);
			auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), kBlockSize);
			sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);

			// Render GlobalEffectable FX path
			int32_t postFxVol = 1 << 27;
			auto delayState = fx.createDelayWorkingState(fxPm, false, true);
			fx.setupFilterSetConfig(&postFxVol, &fxPm);
			fx.processFilters(outSpan);
			fx.processSRRAndBitcrushing(outSpan, &postFxVol, &fxPm);
			fx.processFXForGlobalEffectable(outSpan, &postFxVol, &fxPm, delayState, true, 0x20000000);
			fx.processStutter(outSpan, &fxPm);

			// Process Reverb
			ctx->reverb.process(std::span<int32_t>(ctx->reverbMemory.data(), kBlockSize), outSpan);
			ctx->audioSampleTimer += kBlockSize;
		}

		// Test Arp noteOn past 128 notes does not allocate
		for (int n = 48; n < 140; ++n) {
			sound->noteOn(ms, 20 + (n % 100), zeroMpe.data(), 0, 0, 0, 90, 16);
		}
		sound->allNotesOff(ms);
		sound->killAllVoices();
		(void)fxMs;
	}

	REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
	REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);

	sound.reset();
	if (currentSong == &song) {
		currentSong = nullptr;
	}
}

TEST_CASE("RtNoAllocTest: DelayBuffer extreme minimum rates and VstSound setOscTypeRtSafe", "[ws3][rt_safety]") {
	auto ctx = std::make_unique<deluge::vst::EngineContext>();
	Song song(ctx->song);
	deluge::vst::ScopedEngineContext scope(*ctx);
	currentSong = &song;

	// 1. DelayBuffer extreme minimum rate guards (must not divide by zero or trap float->uint32_t in UBSan)
	{
		DelayBuffer db;
		db.prepare();
		auto [szZero, clampedZero] = DelayBuffer::getIdealBufferSizeFromRate(0);
		REQUIRE(szZero == static_cast<int32_t>(DelayBuffer::kMaxSize));
		REQUIRE(clampedZero);

		REQUIRE(db.init(0) == Error::NONE);
		db.setupForRender(0);
		db.setupForRender(-100);
		db.setupForRender(1);
		db.setupForRender(0x7FFFFFFF);
		db.discard();
	}

	// 2. VstSound::setOscTypeRtSafe switches across all OscTypes including DX7 with 0 RT allocs/deallocs
	{
		auto sound = std::make_unique<deluge::vst::VstSound>();
		ParamManagerForTimeline pm;
		REQUIRE(pm.setupWithPatching() == Error::NONE);
		deluge::vst::VstSound::initParams(&pm);
		sound->setupAsDefaultSynth(&pm);

		deluge::vst::resetRtAllocViolationCounts();
		{
			deluge::vst::RtAllocGuard rtGuard;
			constexpr std::array<OscType, 9> kOscTypes = {
			    OscType::SINE,          OscType::TRIANGLE, OscType::SQUARE,
			    OscType::ANALOG_SQUARE, OscType::SAW,      OscType::ANALOG_SAW_2,
			    OscType::WAVETABLE,     OscType::SAMPLE,   OscType::DX7,
			};
			for (OscType t : kOscTypes) {
				sound->sources[0].setOscTypeRtSafe(t);
				sound->sources[1].setOscTypeRtSafe(t);
			}
			REQUIRE(sound->sources[0].dxPatch != nullptr);
			REQUIRE(sound->sources[1].dxPatch != nullptr);
			sound->sources[0].setOscTypeRtSafe(OscType::SAW);
		}
		REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);

		// Also verify Source::setOscTypeRtSafe never allocates even if dxPatch is null (falls back safely to SINE)
		Source bareSource;
		REQUIRE(bareSource.dxPatch == nullptr);
		deluge::vst::resetRtAllocViolationCounts();
		{
			deluge::vst::RtAllocGuard rtGuard;
			bareSource.setOscTypeRtSafe(OscType::DX7);
		}
		REQUIRE(bareSource.dxPatch == nullptr);
		REQUIRE(bareSource.oscType == OscType::SINE);
		REQUIRE(deluge::vst::getRtAllocViolationCount() == 0);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() == 0);
		sound.reset();
	}

	if (currentSong == &song) {
		currentSong = nullptr;
	}
}
