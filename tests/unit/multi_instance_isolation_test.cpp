#include <catch2/catch_test_macros.hpp>

#include "host_shim/engine_context.h"
#include "host_shim/memory_shim.h"
#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/vst_sound.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <thread>
#include <vector>

namespace {

constexpr int kBlockSize = 64;
constexpr int kNumBlocks = 8;

struct InstanceHarness {
	std::unique_ptr<deluge::vst::EngineContext> ctx;
	Song song;
	std::unique_ptr<deluge::vst::VstSound> sound;
	ParamManagerForTimeline paramManager;

	InstanceHarness() : ctx(std::make_unique<deluge::vst::EngineContext>()), song(ctx->song) {
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;
		sound = std::make_unique<deluge::vst::VstSound>();
	}

	~InstanceHarness() {
		deluge::vst::ScopedEngineContext scope(*ctx);
		sound->killAllVoices();
		sound.reset();
		if (currentSong == &song) {
			currentSong = nullptr;
		}
	}

	void init(int presetVariant) {
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;

		REQUIRE(paramManager.setupWithPatching() == Error::NONE);
		deluge::vst::VstSound::initParams(&paramManager);
		sound->setupAsDefaultSynth(&paramManager);

		// Configure distinct modes to exercise VA, DX7 MkI, Grain, Parallel Filter, and Compressor
		sound->filterRoute = FilterRoute::PARALLEL;
		sound->lpfMode = FilterMode::TRANSISTOR_24DB_DRIVE;
		sound->hpfMode = FilterMode::SVF_BAND;
		sound->sources[0].oscType = OscType::SAW;

		auto* patched = paramManager.getPatchedParamSet();
		auto* unpatched = paramManager.getUnpatchedParamSet();
		patched->params[deluge::modulation::params::LOCAL_LPF_FREQ].setCurrentValueBasicForSetup(0x28000000);
		patched->params[deluge::modulation::params::LOCAL_LPF_RESONANCE].setCurrentValueBasicForSetup(0x18000000);
		patched->params[deluge::modulation::params::LOCAL_HPF_FREQ].setCurrentValueBasicForSetup(-0x20000000);
		patched->params[deluge::modulation::params::LOCAL_ENV_0_SUSTAIN].setCurrentValueBasicForSetup(0x7FFFFFFF);
		patched->params[deluge::modulation::params::GLOBAL_VOLUME_POST_FX].setCurrentValueBasicForSetup(0x50000000);
		unpatched->params[deluge::modulation::params::UNPATCHED_COMPRESSOR_THRESHOLD].setCurrentValueBasicForSetup(0x20000000);

		if (presetVariant == 0) {
			sound->sources[1].oscType = OscType::DX7;
			DxPatch* dx = sound->sources[1].ensureDxPatch();
			REQUIRE(dx != nullptr);
			dx->setEngineMode(1); // EngineMkI
			dx->params[134] = 3;  // Algorithm with feedback (triggers MkI)
			dx->params[135] = 5;  // Feedback > 0
			sound->setModFXType(ModFXType::GRAIN);
			unpatched->params[deluge::modulation::params::UNPATCHED_MOD_FX_RATE].setCurrentValueBasicForSetup(0x10000000);
			unpatched->params[deluge::modulation::params::UNPATCHED_MOD_FX_DEPTH].setCurrentValueBasicForSetup(0x20000000);
		}
		else {
			sound->sources[1].oscType = OscType::SQUARE;
			sound->oscillatorSync = true;
			patched->params[deluge::modulation::params::LOCAL_PITCH_ADJUST].setCurrentValueBasicForSetup(0x04000000);
			sound->setModFXType(ModFXType::CHORUS_STEREO);
		}

		REQUIRE(paramManager.ensureExpressionParamSetExists());
		deluge::vst::ModelStackStorage msStorage;
		auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &paramManager);
		paramManager.getPatchCableSet()->setupPatching(ms->addParamCollectionAndId(
		    paramManager.getPatchCableSet(), paramManager.getPatchCableSetSummary(), 0));
		sound->patcher.performInitialPatching(*sound, paramManager);
		sound->reassessRenderSkippingStatus(ms->addSoundFlags());
	}

	std::vector<int32_t> renderSequence(int noteCode, int velocity) {
		deluge::vst::ScopedEngineContext scope(*ctx);
		currentSong = &song;

		std::vector<int32_t> captured;
		captured.reserve(static_cast<std::size_t>(kBlockSize * kNumBlocks * 2));

		deluge::vst::ModelStackStorage msStorage;
		auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, sound.get(), nullptr, &paramManager);

		constexpr std::array<int16_t, 3> zeroMpe{0, 0, 0};
		sound->noteOn(ms, noteCode, zeroMpe.data(), 0, 0, 0, velocity, 16);

		for (int b = 0; b < kNumBlocks; ++b) {
			if (b == kNumBlocks / 2) {
				sound->noteOff(ms, noteCode);
			}
			std::fill(ctx->renderingMemory.begin(), ctx->renderingMemory.end(), StereoSample{0, 0});
			std::fill(ctx->reverbMemory.begin(), ctx->reverbMemory.end(), 0);

			auto outSpan = std::span<StereoSample>(ctx->renderingMemory.data(), kBlockSize);
			sound->render(ms, outSpan, ctx->reverbMemory.data(), 0);
			ctx->reverb.process(std::span<int32_t>(ctx->reverbMemory.data(), kBlockSize), outSpan);
			ctx->audioSampleTimer += kBlockSize;

			for (int i = 0; i < kBlockSize; ++i) {
				captured.push_back(outSpan[i].l);
				captured.push_back(outSpan[i].r);
			}
		}
		sound->killAllVoices();
		return captured;
	}
};

bool hasNonZeroSignal(const std::vector<int32_t>& samples) {
	for (int32_t s : samples) {
		if (s != 0) {
			return true;
		}
	}
	return false;
}

} // namespace

TEST_CASE("MultiInstanceIsolationTest: concurrent EngineContext + VstSound matches single-threaded output",
          "[ws1][isolation]") {
	// Single-threaded baseline runs
	std::vector<int32_t> baselineA;
	std::vector<int32_t> baselineB;
	{
		InstanceHarness hA;
		hA.init(0);
		baselineA = hA.renderSequence(60, 100);
	}
	{
		InstanceHarness hB;
		hB.init(1);
		baselineB = hB.renderSequence(64, 110);
	}

	REQUIRE(hasNonZeroSignal(baselineA));
	REQUIRE(hasNonZeroSignal(baselineB));
	REQUIRE(baselineA != baselineB);

	// Concurrent 2-thread execution
	std::vector<int32_t> threadedA;
	std::vector<int32_t> threadedB;
	std::uint64_t errorsA = 0;
	std::uint64_t errorsB = 0;

	std::thread tA([&]() {
		InstanceHarness hA;
		hA.init(0);
		threadedA = hA.renderSequence(60, 100);
		errorsA = hA.ctx->nonFatalErrorCount.load(std::memory_order_relaxed);
	});
	std::thread tB([&]() {
		InstanceHarness hB;
		hB.init(1);
		threadedB = hB.renderSequence(64, 110);
		errorsB = hB.ctx->nonFatalErrorCount.load(std::memory_order_relaxed);
	});

	tA.join();
	tB.join();

	REQUIRE(errorsA == 0);
	REQUIRE(errorsB == 0);
	REQUIRE(threadedA == baselineA);
	REQUIRE(threadedB == baselineB);
}

TEST_CASE("RtAllocGuard traps allocations and deallocations in test harness", "[ws1][rt_trap]") {
	deluge::vst::resetRtAllocViolationCounts();
	{
		deluge::vst::RtAllocGuard guard;
		REQUIRE(deluge::vst::isRtAllocTrapped());
		void* p = deluge::vst::alignedAlloc(64, 64);
		REQUIRE(p != nullptr);
		deluge::vst::alignedFree(p);

		void* pDefault = deluge::vst::alignedAlloc(32);
		REQUIRE(pDefault != nullptr);
		REQUIRE((reinterpret_cast<std::uintptr_t>(pDefault) % __STDCPP_DEFAULT_NEW_ALIGNMENT__) == 0);
		deluge::vst::alignedFree(pDefault);

		if (deluge::vst::hasGlobalNewRtTrap()) {
			std::vector<int> v(100, 42);
			// Clang may leave out an allocation that nobody outside sees
			static int* volatile seen;
			seen = v.data();
			REQUIRE(seen != nullptr);
			REQUIRE(v.size() == 100);

			void* a1 = ::operator new(128, std::align_val_t{64});
			REQUIRE(a1 != nullptr);
			REQUIRE((reinterpret_cast<std::uintptr_t>(a1) % 64) == 0);
			::operator delete(a1, 128, std::align_val_t{64});

			void* a2 = ::operator new(128, std::align_val_t{64});
			REQUIRE(a2 != nullptr);
			REQUIRE((reinterpret_cast<std::uintptr_t>(a2) % 64) == 0);
			::operator delete(a2, std::align_val_t{64});

			void* aBoundary = ::operator new(64, std::align_val_t{__STDCPP_DEFAULT_NEW_ALIGNMENT__});
			REQUIRE(aBoundary != nullptr);
			REQUIRE((reinterpret_cast<std::uintptr_t>(aBoundary) % __STDCPP_DEFAULT_NEW_ALIGNMENT__) == 0);
			::operator delete(aBoundary, std::align_val_t{__STDCPP_DEFAULT_NEW_ALIGNMENT__});

			void* aArray = ::operator new[](128, std::align_val_t{64});
			REQUIRE(aArray != nullptr);
			REQUIRE((reinterpret_cast<std::uintptr_t>(aArray) % 64) == 0);
			::operator delete[](aArray, std::align_val_t{64});
		}
	}
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define DELUGE_VST_TEST_SANITIZER_ACTIVE 1
#endif
#endif
#else
#define DELUGE_VST_TEST_SANITIZER_ACTIVE 1
#endif

	REQUIRE_FALSE(deluge::vst::isRtAllocTrapped());
	REQUIRE(deluge::vst::hasGlobalNewRtTrap() ==
#ifdef DELUGE_VST_TEST_SANITIZER_ACTIVE
	        false
#else
	        true
#endif
	);
	if (deluge::vst::hasGlobalNewRtTrap()) {
		REQUIRE(deluge::vst::getRtAllocViolationCount() >= 7);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() >= 7);
	}
	else {
		REQUIRE(deluge::vst::getRtAllocViolationCount() == 2);
		REQUIRE(deluge::vst::getRtDeallocViolationCount() == 2);
	}
	deluge::vst::resetRtAllocViolationCounts();
}
