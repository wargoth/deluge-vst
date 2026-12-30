#include "plugins/deluge_fx/FxProcessor.h"
#include "plugins/deluge_fx/FxEditor.h"

#include "common/denormal_guard.h"
#include "dsp/util.hpp"
#include "host_shim/model_stack_storage.h"
#include "host_shim/xml_memory_io.h"
#include "modulation/params/param_set.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>

namespace deluge::vst {

namespace params = deluge::modulation::params;

namespace {

std::string serializeFxDoc(VstFxHost& fx, ParamManagerForTimeline& pm, EngineContext& ctx, Song& song,
                           const FxParamBridge::FxRuntimeSettings& rt) {
	struct CurrentSongGuard {
		Song* prev;
		~CurrentSongGuard() noexcept { currentSong = prev; }
	} songGuard{currentSong};
	currentSong = &song;

	MemoryXMLSerializer writer(8192);
	writer.write("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
	writer.writeOpeningTagBeginning("delugeFxPreset");
	writer.writeAttribute("version", 1);
	writer.writeAttribute("inputTrimDb", juce::String(rt.inputTrimDb, 4).toRawUTF8());
	writer.writeAttribute("outputTrimDb", juce::String(rt.outputTrimDb, 4).toRawUTF8());
	writer.writeAttribute("dryWet", juce::String(rt.dryWet, 6).toRawUTF8());
	writer.writeAttribute("masterBypass", rt.masterBypass ? 1 : 0);
	writer.writeAttribute("wavefold", juce::String(rt.wavefold, 6).toRawUTF8());
	writer.writeAttribute("compBypass", rt.compBypass ? 1 : 0);
	writer.writeAttribute("sidechainDuck", juce::String(rt.sidechainDuckAmount, 6).toRawUTF8());
	writer.writeAttribute("sidechainMidiTrig", rt.sidechainMidiDuckEnabled ? 1 : 0);
	writer.writeAttribute("sidechainSyncLevel", rt.sidechainSyncLevel);
	writer.writeAttribute("sidechainSyncType", rt.sidechainSyncType);
	writer.writeOpeningTagEnd();

	auto& rev = const_cast<deluge::dsp::Reverb&>(ctx.reverb);
	writer.writeOpeningTagBeginning("reverb");
	writer.writeAttribute("model", static_cast<int32_t>(rev.getModel()));
	writer.writeAttribute("room", juce::String(rev.getRoomSize(), 6).toRawUTF8());
	writer.writeAttribute("damp", juce::String(rev.getDamping(), 6).toRawUTF8());
	writer.writeAttribute("width", juce::String(rev.getWidth(), 6).toRawUTF8());
	writer.writeAttribute("hpf", juce::String(rev.getHPF(), 6).toRawUTF8());
	writer.writeAttribute("lpf", juce::String(rev.getLPF(), 6).toRawUTF8());
	writer.closeTag();

	writer.writeOpeningTagBeginning("globalEffectable");
	writer.writeFirmwareVersion();
	writer.writeEarliestCompatibleFirmwareVersion("4.1.0");
	fx.writeAttributesToFile(writer, false);
	writer.writeOpeningTagEnd();
	fx.writeTagsToFile(writer, &pm, false);
	writer.writeClosingTag("globalEffectable");

	writer.writeClosingTag("delugeFxPreset");
	return writer.takeString();
}

} // namespace

FxProcessor::FxProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts_(*this, nullptr, "DelugeFXParams", FxParamBridge::createParameterLayout()) {
	initImmutableTablesOnce();
	paramBridge_.bind(apvts_);

	ctx_ = std::make_unique<EngineContext>();
	ctx_->reverb.setModel(deluge::dsp::Reverb::Model::MUTABLE);
	ctx_->reverb.setRoomSize(0.6f);
	ctx_->reverb.setDamping(0.72f);
	ctx_->reverb.setWidth(1.0f);
	ctx_->reverb.setHPF(0.0f);
	ctx_->reverb.setLPF(1.0f);

	song_ = std::make_unique<Song>(ctx_->song);
	{
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		fx_ = std::make_unique<VstFxHost>();
		initializeNeutralFxState();
		currentSong = prevSong;
	}

	midiScratch_.reserve(BlockResampler::kMaxMidiEvents);
	resampler_.prepare(BlockResampler::Mode::FxStereoInOut, 44100.0, 512);
	setLatencySamples(resampler_.getLatencySamples());
	updateTailLengthEstimate();
}

FxProcessor::~FxProcessor() {
	cancelPendingUpdate();
	stopTimer();
	if (auto* pending = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel)) {
		destroyFxSnapshot(std::unique_ptr<ParsedFxPresetState>(pending));
	}
	drainRetiredSnapshots();
	if (ctx_ && fx_) {
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		fx_->delay.discardBuffers();
		fx_.reset();
		currentSong = prevSong;
	}
}

void FxProcessor::initializeNeutralFxState() {
	if (paramManager_.setupUnpatched() != Error::NONE) {
		return;
	}
	GlobalEffectable::initParams(&paramManager_);
	fx_->prepare();
	fx_->lpfMode = FilterMode::TRANSISTOR_24DB;
	fx_->hpfMode = FilterMode::HPLADDER;
	fx_->filterRoute = FilterRoute::HIGH_TO_LOW;
	fx_->modFXType_ = ModFXType::NONE;
	fx_->clippingAmount = 0;
	fx_->stutterConfig.useSongStutter = false;
	fx_->stutterConfig.quantized = true;
	fx_->stutterConfig.reversed = false;
	fx_->stutterConfig.pingPong = false;

	auto* unpatched = paramManager_.getUnpatchedParamSet();
	unpatched->params[params::UNPATCHED_LPF_FREQ].setCurrentValueBasicForSetup(ONE_Q31);
	unpatched->params[params::UNPATCHED_LPF_RES].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
	unpatched->params[params::UNPATCHED_LPF_MORPH].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
	unpatched->params[params::UNPATCHED_HPF_FREQ].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
	unpatched->params[params::UNPATCHED_HPF_RES].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
	unpatched->params[params::UNPATCHED_HPF_MORPH].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
	unpatched->params[params::UNPATCHED_VOLUME].setCurrentValueBasicForSetup(0);
	unpatched->params[params::UNPATCHED_PAN].setCurrentValueBasicForSetup(0);
	unpatched->params[params::UNPATCHED_COMPRESSOR_THRESHOLD].setCurrentValueBasicForSetup(0);
	fx_->compressor.setThreshold(0);
	fx_->compressor.reset();
	fx_->postReverbVolumeLastTime = paramNeutralValues[params::GLOBAL_VOLUME_POST_REVERB_SEND];

	runtime_ = FxParamBridge::FxRuntimeSettings{};
	paramBridge_.snapshotFromEngine(*fx_, paramManager_, *ctx_, runtime_);
	paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	stageActiveMask_.store(0u, std::memory_order_relaxed);
	sidechainDuckGain_.store(1.0f, std::memory_order_relaxed);
	compGrDb_.store(0.0f, std::memory_order_relaxed);
	cachedFxXml_ = serializeFxDoc(*fx_, paramManager_, *ctx_, *song_, runtime_);
}

void FxProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	const int maxBlock = std::max(1, samplesPerBlock);
	resampler_.prepare(BlockResampler::Mode::FxStereoInOut, sampleRate, maxBlock);
	setLatencySamples(resampler_.getLatencySamples());
	midiScratch_.reserve(BlockResampler::kMaxMidiEvents);

	{
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		fx_->prepare();
		ctx_->stutterer.prepare();
		applyPendingPresetOnAudioThread();
		currentSong = prevSong;
	}
	drainRetiredSnapshots();

	isPrepared_.store(true, std::memory_order_release);
}

void FxProcessor::releaseResources() {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	isPrepared_.store(false, std::memory_order_release);
	if (ctx_ && fx_) {
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		fx_->delay.discardBuffers();
		ctx_->stutterer.endStutter(&paramManager_);
		fx_->compressor.reset();
		currentSong = prevSong;
	}
	resampler_.reset();
	wasTransportPlaying_ = false;
	lastSidechainSyncStep_ = -1;
	chunkPpqAccumulator_ = 0.0;
	drainRetiredSnapshots();
}

bool FxProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
	return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
	       && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void FxProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
	ScopedNoDenormalsGuard noDenormals;

	const int numSamples = buffer.getNumSamples();
	const int totalCh = buffer.getNumChannels();
	for (int ch = 2; ch < totalCh; ++ch) {
		buffer.clear(ch, 0, numSamples);
	}
	if (numSamples <= 0 || totalCh < 2) {
		return;
	}

	TransportSync::syncFromPlayHead(getPlayHead(), ctx_->transport);
	hostBpm_.store(ctx_->transport.bpm, std::memory_order_relaxed);
	if (TransportSync::resyncChunkPosition(ctx_->transport, chunkPpqAccumulator_, wasTransportPlaying_)) {
		lastSidechainSyncStep_ = -1;
	}

	midiScratch_.clear();
	for (const auto meta : midiMessages) {
		if (midiScratch_.size() >= static_cast<std::size_t>(BlockResampler::kMaxMidiEvents)) {
			break;
		}
		const auto msg = meta.getMessage();
		const auto* raw = msg.getRawData();
		const int rawSize = msg.getRawDataSize();
		if (rawSize <= 0 || raw[0] >= 0xF0u) {
			continue;
		}
		BlockResampler::TimedMidiEvent ev;
		ev.sampleOffset = meta.samplePosition;
		ev.status = raw[0];
		ev.channel = static_cast<uint8_t>(raw[0] & 0x0Fu);
		ev.data1 = (rawSize >= 2) ? raw[1] : 0u;
		ev.data2 = (rawSize >= 3) ? raw[2] : 0u;
		midiScratch_.push_back(ev);
	}

	float* chL = buffer.getWritePointer(0);
	float* chR = buffer.getWritePointer(1);

	float inPeakL = 0.0f;
	float inPeakR = 0.0f;
	for (int i = 0; i < numSamples; ++i) {
		inPeakL = std::max(inPeakL, std::abs(chL[i]));
		inPeakR = std::max(inPeakR, std::abs(chR[i]));
	}
	inLevelL_.store(inPeakL, std::memory_order_relaxed);
	inLevelR_.store(inPeakR, std::memory_order_relaxed);

	{
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();

		applyPendingPresetOnAudioThread();
		paramBridge_.applyDirtyParamsToEngine(*fx_, paramManager_, *ctx_, runtime_);

		resampler_.process(chL, chR, chL, chR, numSamples,
		                   std::span<const BlockResampler::TimedMidiEvent>(midiScratch_.data(), midiScratch_.size()),
		                   &FxProcessor::internalChunkCallback, this);

		compGrDb_.store(runtime_.masterBypass ? 0.0f : static_cast<float>(fx_->compressor.gainReduction) * 0.25f,
		                std::memory_order_relaxed);
		updateTailLengthEstimate();

		currentSong = prevSong;
	}

	float outPeakL = 0.0f;
	float outPeakR = 0.0f;
	for (int i = 0; i < numSamples; ++i) {
		outPeakL = std::max(outPeakL, std::abs(chL[i]));
		outPeakR = std::max(outPeakR, std::abs(chR[i]));
	}
	outLevelL_.store(outPeakL, std::memory_order_relaxed);
	outLevelR_.store(outPeakR, std::memory_order_relaxed);
}

void FxProcessor::internalChunkCallback(void* userData, std::span<const StereoSample> inAudio,
                                        std::span<StereoSample> outAudio,
                                        std::span<const BlockResampler::TimedMidiEvent> chunkEvents) {
	auto* self = static_cast<FxProcessor*>(userData);
	self->processInternalChunk(inAudio, outAudio, chunkEvents);
}

void FxProcessor::processInternalChunk(std::span<const StereoSample> inAudio, std::span<StereoSample> outAudio,
                                       std::span<const BlockResampler::TimedMidiEvent> chunkEvents) {
	const std::size_t n = outAudio.size();

	// 1. Copy input to dry reference & apply Input Trim into wet working buffer
	alignas(64) std::array<StereoSample, BlockResampler::kInternalBlockSize> dryCopy{};
	alignas(64) std::array<StereoSample, BlockResampler::kInternalBlockSize> wetBuf{};

	const double inGain = (std::abs(runtime_.inputTrimDb) <= 0.01f)
	                          ? 1.0
	                          : std::pow(10.0, static_cast<double>(runtime_.inputTrimDb) / 20.0);
	const double wetInGain = inGain * kDelugeFxBusInputScale;

	for (std::size_t i = 0; i < n; ++i) {
		dryCopy[i] = inAudio[i];
		const double l = std::clamp(static_cast<double>(inAudio[i].l) * wetInGain, -2147483648.0, 2147483647.0);
		const double r = std::clamp(static_cast<double>(inAudio[i].r) * wetInGain, -2147483648.0, 2147483647.0);
		wetBuf[i].l = static_cast<int32_t>(std::llround(l));
		wetBuf[i].r = static_cast<int32_t>(std::llround(r));
	}

	if (runtime_.masterBypass) {
		std::copy_n(dryCopy.begin(), n, outAudio.begin());
		stageActiveMask_.store(0u, std::memory_order_relaxed);
		sidechainDuckGain_.store(1.0f, std::memory_order_relaxed);
		compGrDb_.store(0.0f, std::memory_order_relaxed);
		if (ctx_->transport.isPlaying) {
			chunkPpqAccumulator_ +=
			    (static_cast<double>(n) / BlockResampler::kInternalSampleRate) * (ctx_->transport.bpm / 60.0);
		}
		ctx_->audioSampleTimer += static_cast<uint32_t>(n);
		return;
	}

	std::span<StereoSample> wetSpan(wetBuf.data(), n);
	auto* unpatched = paramManager_.getUnpatchedParamSet();

	// Detect incoming signal presence
	bool anySoundIn = false;
	for (std::size_t i = 0; i < n; ++i) {
		if (wetBuf[i].l != 0 || wetBuf[i].r != 0) {
			anySoundIn = true;
			break;
		}
	}

	// Track whether any non-trivial FX stage is active so completely neutral pass-through achieves
	// bit-near-unity dry gain (within +/- 0.1 dB) and < -90 dB THD (§2.6).
	const q31_t lpfFreqRaw = unpatched->getValue(params::UNPATCHED_LPF_FREQ);
	const q31_t lpfMorphRaw = unpatched->getValue(params::UNPATCHED_LPF_MORPH);
	const q31_t hpfFreqRaw = unpatched->getValue(params::UNPATCHED_HPF_FREQ);
	const q31_t hpfMorphRaw = unpatched->getValue(params::UNPATCHED_HPF_MORPH);
	const bool lpfEngaged =
	    (fx_->lpfMode != FilterMode::OFF)
	    && (fx_->lpfMode == FilterMode::TRANSISTOR_24DB_DRIVE || lpfFreqRaw < 2147483602 || lpfMorphRaw > NEGATIVE_ONE_Q31);
	const bool hpfEngaged =
	    (fx_->hpfMode != FilterMode::OFF) && (hpfFreqRaw > NEGATIVE_ONE_Q31 || hpfMorphRaw > NEGATIVE_ONE_Q31);
	const bool filtersEngaged = lpfEngaged || hpfEngaged;

	const q31_t volumeParam = unpatched->getValue(params::UNPATCHED_VOLUME);
	const q31_t panParam = unpatched->getValue(params::UNPATCHED_PAN);
	const q31_t reverbSendRaw = unpatched->getValue(params::UNPATCHED_REVERB_SEND_AMOUNT);
	const q31_t delayAmountRaw = unpatched->getValue(params::UNPATCHED_DELAY_AMOUNT);
	const q31_t compThreshRaw = unpatched->getValue(params::UNPATCHED_COMPRESSOR_THRESHOLD);

	const bool srrOrBitcrushActive =
	    fx_->isSRREnabled(&paramManager_) || fx_->isBitcrushingEnabled(&paramManager_);
	const bool eqActive = fx_->hasBassAdjusted(&paramManager_) || fx_->hasTrebleAdjusted(&paramManager_);
	const bool modFxActive = (fx_->getActiveModFXType(&paramManager_) != ModFXType::NONE);
	const bool delayActive = (delayAmountRaw > NEGATIVE_ONE_Q31) || fx_->delay.isActive();
	const bool reverbActive = (reverbSendRaw > NEGATIVE_ONE_Q31);
	const bool stutterActive = ctx_->stutterer.isStuttering(fx_.get());
	const bool foldActive = (runtime_.wavefold > 0.0005f);
	const bool clipActive = (fx_->clippingAmount > 0);
	const bool compActive = (!runtime_.compBypass && compThreshRaw > 0);
	const bool sidechainDuckActive = (runtime_.sidechainDuckAmount > 0.0005f);

	const uint16_t stageMask = static_cast<uint16_t>(
	    (filtersEngaged ? (1u << 0) : 0u)
	    | ((foldActive || clipActive) ? (1u << 1) : 0u)
	    | (srrOrBitcrushActive ? (1u << 2) : 0u)
	    | (modFxActive ? (1u << 3) : 0u)
	    | (eqActive ? (1u << 4) : 0u)
	    | (delayActive ? (1u << 5) : 0u)
	    | (stutterActive ? (1u << 6) : 0u)
	    | (reverbActive ? (1u << 7) : 0u)
	    | (compActive ? (1u << 8) : 0u)
	    | (sidechainDuckActive ? (1u << 9) : 0u));
	stageActiveMask_.store(stageMask, std::memory_order_relaxed);

	// 2. Stage 1: Filters
	int32_t postFXVolume = (1 << 27);
	if (filtersEngaged) {
		fx_->setupFilterSetConfig(&postFXVolume, &paramManager_);
		fx_->processFilters(wetSpan);
	}

	// 3. Stage 2: Wavefold & Saturation
	if (foldActive) {
		const q31_t foldQ = std::clamp<q31_t>(
		    static_cast<q31_t>(std::llround(static_cast<double>(runtime_.wavefold) * 2147483647.0)), 1, 2147483647);
		static_assert(sizeof(StereoSample) == 2 * sizeof(q31_t), "StereoSample must be 2 tightly packed q31_t values");
		q31_t* wetStart = reinterpret_cast<q31_t*>(wetBuf.data());
		q31_t* wetEnd = reinterpret_cast<q31_t*>(wetBuf.data() + n);
		dsp::foldBufferPolyApproximation(wetStart, wetEnd, foldQ);
	}
	if (clipActive) {
		const int32_t shiftAmount = fx_->getShiftAmountForSaturation();
		for (StereoSample& s : wetSpan) {
			s.l = fx_->saturate(s.l, &fx_->lastSaturationTanHWorkingValue[0], shiftAmount);
			s.r = fx_->saturate(s.r, &fx_->lastSaturationTanHWorkingValue[1], shiftAmount);
		}
	}

	// 4. Stage 3: SRR & Bitcrusher
	if (srrOrBitcrushActive) {
		fx_->processSRRAndBitcrushing(wetSpan, &postFXVolume, &paramManager_);
	}

	// 5. Stage 4, 5, 6: ModFX / Grain -> EQ -> Delay
	std::fill_n(ctx_->reverbMemory.begin(), n, 0);
	Delay::State delayState{};
	if (delayActive) {
		delayState = fx_->createDelayWorkingState(paramManager_, false, anySoundIn);
	}

	if (modFxActive || eqActive || delayState.doDelay) {
		const q31_t verbAmount = reverbActive
		                             ? getFinalParameterValueVolume(paramNeutralValues[params::GLOBAL_REVERB_AMOUNT],
		                                                            cableToLinearParamShortcut(reverbSendRaw))
		                             : 0;
		// Bypass GlobalEffectable::getActiveModFXType hardware-knob trap using our VstFxHost override
		const ModFXType modFXTypeNow = fx_->getActiveModFXType(&paramManager_);
		const int32_t modFXRate =
		    getFinalParameterValueExp(paramNeutralValues[params::GLOBAL_MOD_FX_RATE],
		                              cableToExpParamShortcut(unpatched->getValue(params::UNPATCHED_MOD_FX_RATE)));
		const int32_t modFXDepth = getFinalParameterValueVolume(
		    paramNeutralValues[params::GLOBAL_MOD_FX_DEPTH],
		    cableToLinearParamShortcut(unpatched->getValue(params::UNPATCHED_MOD_FX_DEPTH)));

		fx_->ensureModFxBuffer(anySoundIn);

		// ModFX / Grain
		if (modFXTypeNow == ModFXType::GRAIN) {
			fx_->processGrainStage(wetSpan, modFXRate, modFXDepth, &postFXVolume, unpatched, anySoundIn,
			                       static_cast<float>(ctx_->transport.bpm), verbAmount);
		}
		else if (modFXTypeNow != ModFXType::NONE) {
			fx_->modfx.processModFX(wetSpan, modFXTypeNow, modFXRate, modFXDepth, &postFXVolume, unpatched,
			                        anySoundIn);
		}

		// EQ
		if (eqActive) {
			const bool doBass = fx_->hasBassAdjusted(&paramManager_);
			const bool doTreble = fx_->hasTrebleAdjusted(&paramManager_);
			const int32_t posB = (unpatched->getValue(params::UNPATCHED_BASS) >> 1) + 1073741824;
			const int32_t bassAmt = (multiply_32x32_rshift32_rounded(posB, posB) << 1) - 536870912;
			const int32_t posT = (unpatched->getValue(params::UNPATCHED_TREBLE) >> 1) + 1073741824;
			const int32_t trebleAmt = multiply_32x32_rshift32_rounded(posT, posT) << 1;

			if (doBass) {
				fx_->bassFreq = getExp(120000000, (unpatched->getValue(params::UNPATCHED_BASS_FREQ) >> 5) * 6);
			}
			if (doTreble) {
				fx_->trebleFreq = getExp(700000000, (unpatched->getValue(params::UNPATCHED_TREBLE_FREQ) >> 5) * 6);
			}

			for (StereoSample& sample : wetSpan) {
				int32_t trebleOnlyL = 0;
				int32_t trebleOnlyR = 0;
				if (doTreble) {
					const int32_t dL = sample.l - fx_->withoutTrebleL;
					const int32_t dR = sample.r - fx_->withoutTrebleR;
					fx_->withoutTrebleL += multiply_32x32_rshift32(dL, fx_->trebleFreq) << 1;
					fx_->withoutTrebleR += multiply_32x32_rshift32(dR, fx_->trebleFreq) << 1;
					trebleOnlyL = sample.l - fx_->withoutTrebleL;
					trebleOnlyR = sample.r - fx_->withoutTrebleR;
					sample.l = fx_->withoutTrebleL;
					sample.r = fx_->withoutTrebleR;
				}
				if (doBass) {
					const int32_t dL = sample.l - fx_->bassOnlyL;
					const int32_t dR = sample.r - fx_->bassOnlyR;
					fx_->bassOnlyL += multiply_32x32_rshift32(dL, fx_->bassFreq);
					fx_->bassOnlyR += multiply_32x32_rshift32(dR, fx_->bassFreq);
				}
				if (doTreble) {
					sample.l += (multiply_32x32_rshift32(trebleOnlyL, trebleAmt) << 3);
					sample.r += (multiply_32x32_rshift32(trebleOnlyR, trebleAmt) << 3);
				}
				if (doBass) {
					sample.l += (multiply_32x32_rshift32(fx_->bassOnlyL, bassAmt) << 3);
					sample.r += (multiply_32x32_rshift32(fx_->bassOnlyR, bassAmt) << 3);
				}
			}
		}

		// Delay
		if (delayState.doDelay) {
			fx_->delay.process(wetSpan, delayState);
		}
	}

	// 6. Stage 7: Stutter (useSongStutter = false, direct Stutterer control without UI-mode gate)
	if (stutterActive) {
		ctx_->stutterer.processStutter(wetSpan, &paramManager_, ctx_->song.getInputTickMagnitude(),
		                               ctx_->transport.timePerInternalTickInverse);
	}

	// 7. Stage 8: Reverb (mono send -> per-instance ctx_->reverb.process -> mixed into wetSpan)
	const bool applyVolumePan = (volumeParam != 0 || panParam != 0);
	if (reverbActive || applyVolumePan || filtersEngaged || srrOrBitcrushActive || modFxActive) {
		const int32_t postReverbVolume = paramNeutralValues[params::GLOBAL_VOLUME_POST_REVERB_SEND];
		const int32_t revSendAmount =
		    reverbActive ? getFinalParameterValueVolume(paramNeutralValues[params::GLOBAL_REVERB_AMOUNT],
		                                                cableToLinearParamShortcut(reverbSendRaw))
		                 : 0;
		const int32_t userVol = (volumeParam != 0)
		                            ? getFinalParameterValueVolume(134217728, cableToLinearParamShortcut(volumeParam))
		                            : (1 << 27);
		const int32_t combinedPostFxVol =
		    (volumeParam != 0) ? (multiply_32x32_rshift32(postFXVolume, userVol) << 5) : postFXVolume;

		if (reverbActive || combinedPostFxVol != (1 << 27) || panParam != 0) {
			fx_->processReverbSendAndVolume(wetSpan, ctx_->reverbMemory.data(), combinedPostFxVol, postReverbVolume,
			                                revSendAmount, panParam >> 1, false);
		}
		if (reverbActive || (modFxActive && fx_->getActiveModFXType(&paramManager_) == ModFXType::GRAIN)) {
			ctx_->reverb.setPanLevels(ONE_Q31 >> 1, ONE_Q31 >> 1);
			ctx_->reverb.process(std::span<int32_t>(ctx_->reverbMemory.data(), n), wetSpan);
		}
	}

	// 8. Stage 9: RMSFeedbackCompressor (cleanly bypassed at threshold == 0 or compBypass == true)
	if (compActive) {
		fx_->compressor.setThreshold(compThreshRaw);
		fx_->compressor.renderVolNeutral(wetSpan, (1 << 27));
	}
	else {
		fx_->compressor.reset();
		fx_->compressor.gainReduction = 0;
	}

	// 9. Optional SideChain Ducking (triggered by MIDI Note-On and/or tempo beat grid)
	if (sidechainDuckActive) {
		if (runtime_.sidechainMidiDuckEnabled) {
			for (const auto& ev : chunkEvents) {
				if ((ev.status & 0xF0u) == 0x90u && ev.data2 > 0) {
					const int32_t strength =
					    static_cast<int32_t>(std::llround((static_cast<double>(ev.data2) / 127.0) * 2147483647.0));
					fx_->sidechain.registerHit(strength);
				}
			}
		}
		if (runtime_.sidechainSyncLevel > 0 && ctx_->transport.isPlaying) {
			uint32_t ticksPerPeriod = std::max<uint32_t>(1u, 3u << (9 - runtime_.sidechainSyncLevel));
			if (runtime_.sidechainSyncType == 1) { // Triplet
				ticksPerPeriod = std::max<uint32_t>(1u, (ticksPerPeriod * 2u) / 3u);
			}
			else if (runtime_.sidechainSyncType == 2) { // Dotted
				ticksPerPeriod = std::max<uint32_t>(1u, (ticksPerPeriod * 3u) / 2u);
			}
			const int64_t tickNow = static_cast<int64_t>(chunkPpqAccumulator_ * 96.0);
			const int64_t stepIdx = tickNow / static_cast<int64_t>(ticksPerPeriod);
			if (stepIdx != lastSidechainSyncStep_) {
				lastSidechainSyncStep_ = stepIdx;
				fx_->sidechain.registerHit(ONE_Q31);
			}
		}

		const int32_t scVal = fx_->sidechain.render(static_cast<uint16_t>(n),
		                                            unpatched->getValue(params::UNPATCHED_SIDECHAIN_SHAPE));
		// scVal is in [-ONE_Q31, 0] (0 = no ducking, -ONE_Q31 = full duck)
		const double scDepth = std::clamp(static_cast<double>(runtime_.sidechainDuckAmount), 0.0, 1.0);
		const double duckFrac = std::clamp(-static_cast<double>(scVal) / 2147483648.0, 0.0, 1.0) * scDepth;
		const double duckGain = std::clamp(1.0 - duckFrac, 0.0, 1.0);
		sidechainDuckGain_.store(static_cast<float>(duckGain), std::memory_order_relaxed);
		if (duckGain < 0.9999) {
			for (StereoSample& s : wetSpan) {
				s.l = static_cast<int32_t>(std::llround(static_cast<double>(s.l) * duckGain));
				s.r = static_cast<int32_t>(std::llround(static_cast<double>(s.r) * duckGain));
			}
		}
	}
	else {
		sidechainDuckGain_.store(1.0f, std::memory_order_relaxed);
	}

	// 10. Stage 10: Output Trim + bus headroom recovery + Dry/Wet Mix
	const double outGain = (std::abs(runtime_.outputTrimDb) <= 0.01f)
	                           ? 1.0
	                           : std::pow(10.0, static_cast<double>(runtime_.outputTrimDb) / 20.0);
	const double wetOutGain = outGain * kDelugeFxBusOutputScale;
	const double wetMix = std::clamp(static_cast<double>(runtime_.dryWet), 0.0, 1.0);
	const double dryMix = 1.0 - wetMix;

	for (std::size_t i = 0; i < n; ++i) {
		const double wL = static_cast<double>(wetBuf[i].l) * wetOutGain;
		const double wR = static_cast<double>(wetBuf[i].r) * wetOutGain;
		const double mL = static_cast<double>(dryCopy[i].l) * dryMix + wL * wetMix;
		const double mR = static_cast<double>(dryCopy[i].r) * dryMix + wR * wetMix;
		outAudio[i].l = static_cast<int32_t>(std::llround(std::clamp(mL, -2147483648.0, 2147483647.0)));
		outAudio[i].r = static_cast<int32_t>(std::llround(std::clamp(mR, -2147483648.0, 2147483647.0)));
	}

	if (ctx_->transport.isPlaying) {
		chunkPpqAccumulator_ +=
		    (static_cast<double>(n) / BlockResampler::kInternalSampleRate) * (ctx_->transport.bpm / 60.0);
	}
	ctx_->audioSampleTimer += static_cast<uint32_t>(n);
}

void FxProcessor::updateTailLengthEstimate() noexcept {
	double tail = 0.1;
	auto* unpatched = paramManager_.getUnpatchedParamSet();
	if (unpatched != nullptr) {
		if (unpatched->getValue(params::UNPATCHED_REVERB_SEND_AMOUNT) > NEGATIVE_ONE_Q31) {
			tail = std::max(tail, 1.5 + static_cast<double>(ctx_->reverb.getRoomSize()) * 4.5);
		}
		if (unpatched->getValue(params::UNPATCHED_DELAY_AMOUNT) > NEGATIVE_ONE_Q31) {
			tail = std::max(tail, 2.0 + q31ToNormalized(unpatched->getValue(params::UNPATCHED_DELAY_AMOUNT)) * 4.0);
		}
	}
	tailLengthSeconds_.store(tail, std::memory_order_relaxed);
}

double FxProcessor::getTailLengthSeconds() const {
	return tailLengthSeconds_.load(std::memory_order_relaxed);
}

std::unique_ptr<ParsedFxPresetState> FxProcessor::parseFxXmlToSnapshot(std::string_view xml) {
	if (xml.empty()) {
		return nullptr;
	}
	const juce::String jXml(xml.data(), xml.size());
	auto root = juce::XmlDocument::parse(jXml);
	if (root == nullptr) {
		return nullptr;
	}

	auto snap = std::make_unique<ParsedFxPresetState>();
	juce::XmlElement* geEl = nullptr;

	if (root->hasTagName("delugeFxPreset")) {
		snap->runtime.inputTrimDb = static_cast<float>(root->getDoubleAttribute("inputTrimDb", 0.0));
		snap->runtime.outputTrimDb = static_cast<float>(root->getDoubleAttribute("outputTrimDb", 0.0));
		snap->runtime.dryWet = static_cast<float>(root->getDoubleAttribute("dryWet", 1.0));
		snap->runtime.masterBypass = root->getBoolAttribute("masterBypass", false);
		snap->runtime.wavefold = static_cast<float>(root->getDoubleAttribute("wavefold", 0.0));
		snap->runtime.compBypass = root->getBoolAttribute("compBypass", false);
		snap->runtime.sidechainDuckAmount = static_cast<float>(root->getDoubleAttribute("sidechainDuck", 0.0));
		snap->runtime.sidechainMidiDuckEnabled = root->getBoolAttribute("sidechainMidiTrig", false);
		snap->runtime.sidechainSyncLevel = std::clamp(root->getIntAttribute("sidechainSyncLevel", 0), 0, MAX_SYNC_LEVEL);
		snap->runtime.sidechainSyncType = std::clamp(root->getIntAttribute("sidechainSyncType", 0), 0, 2);

		if (auto* revEl = root->getChildByName("reverb")) {
			snap->reverbModel = revEl->getIntAttribute("model", 1);
			snap->reverbRoom = static_cast<float>(revEl->getDoubleAttribute("room", 0.6));
			snap->reverbDamp = static_cast<float>(revEl->getDoubleAttribute("damp", 0.72));
			snap->reverbWidth = static_cast<float>(revEl->getDoubleAttribute("width", 1.0));
			snap->reverbHpf = static_cast<float>(revEl->getDoubleAttribute("hpf", 0.0));
			snap->reverbLpf = static_cast<float>(revEl->getDoubleAttribute("lpf", 1.0));
		}
		geEl = root->getChildByName("globalEffectable");
	}
	else if (root->hasTagName("globalEffectable") || root->hasTagName("song")) {
		geEl = root.get();
	}
	else {
		return nullptr;
	}

	if (geEl == nullptr) {
		return nullptr;
	}

	const std::string geXml = geEl->toString().toStdString();
	snap->scratchCtx = std::make_unique<EngineContext>();
	snap->scratchSong = std::make_unique<Song>(snap->scratchCtx->song);
	{
		ScopedEngineContext scope(*snap->scratchCtx);
		Song* prevSong = currentSong;
		currentSong = snap->scratchSong.get();
		snap->fxHost = std::make_unique<VstFxHost>();
		if (snap->paramManager.setupUnpatched() != Error::NONE) {
			currentSong = prevSong;
			return nullptr;
		}
		GlobalEffectable::initParams(&snap->paramManager);

		MemoryXMLDeserializer reader(geXml);
		if (reader.openRootTag("globalEffectable", "song", true) != Error::NONE) {
			currentSong = prevSong;
			return nullptr;
		}
		char const* tagName = nullptr;
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			Error err = snap->fxHost->readTagFromFile(reader, tagName, &snap->paramManager, 0, nullptr,
			                                          snap->scratchSong.get());
			if (err != Error::NONE && err != Error::RESULT_TAG_UNUSED) {
				currentSong = prevSong;
				return nullptr;
			}
			if (err == Error::RESULT_TAG_UNUSED) {
				reader.exitTag(tagName);
			}
		}
		snap->runtime.clippingAmount = snap->fxHost->clippingAmount;
		const auto model = static_cast<deluge::dsp::Reverb::Model>(std::clamp(snap->reverbModel, 0, 2));
		snap->scratchCtx->reverb.setModel(model);
		snap->scratchCtx->reverb.setRoomSize(snap->reverbRoom);
		snap->scratchCtx->reverb.setDamping(snap->reverbDamp);
		snap->scratchCtx->reverb.setWidth(snap->reverbWidth);
		snap->scratchCtx->reverb.setHPF(snap->reverbHpf);
		snap->scratchCtx->reverb.setLPF(snap->reverbLpf);
		snap->serializedXml = serializeFxDoc(*snap->fxHost, snap->paramManager, *snap->scratchCtx,
		                                     *snap->scratchSong, snap->runtime);
		currentSong = prevSong;
	}

	return snap;
}

void FxProcessor::applySnapshotToLiveEngine(ParsedFxPresetState& snap) {
	fx_->lpfMode = snap.fxHost->lpfMode;
	fx_->hpfMode = snap.fxHost->hpfMode;
	fx_->filterRoute = snap.fxHost->filterRoute;
	fx_->clippingAmount = snap.fxHost->clippingAmount;
	fx_->modFXType_ = snap.fxHost->modFXType_;
	fx_->delay = snap.fxHost->delay;
	fx_->delay.discardBuffers();
	fx_->stutterConfig = snap.fxHost->stutterConfig;
	fx_->stutterConfig.useSongStutter = false;
	fx_->sidechain.cloneFrom(&snap.fxHost->sidechain);
	fx_->compressor.setup(snap.fxHost->compressor.getAttack(), snap.fxHost->compressor.getRelease(),
	                      snap.fxHost->compressor.getThreshold(), snap.fxHost->compressor.getRatio(),
	                      snap.fxHost->compressor.getSidechain(), snap.fxHost->compressor.getBlend(), 1.35f);
	fx_->compressor.reset();
	fx_->postReverbVolumeLastTime = paramNeutralValues[params::GLOBAL_VOLUME_POST_REVERB_SEND];
	ctx_->stutterer.endStutter(nullptr);

	paramManager_.swapParamCollectionsWith(&snap.paramManager);
	paramManager_.getUnpatchedParamSet()->kind = params::Kind::UNPATCHED_GLOBAL;

	runtime_ = snap.runtime;
	runtime_.stutterTrigger = false;
	runtime_.clippingAmount = fx_->clippingAmount;

	const auto model = static_cast<deluge::dsp::Reverb::Model>(std::clamp(snap.reverbModel, 0, 2));
	if (ctx_->reverb.getModel() != model) {
		ctx_->reverb.setModel(model);
	}
	ctx_->reverb.setRoomSize(snap.reverbRoom);
	ctx_->reverb.setDamping(snap.reverbDamp);
	ctx_->reverb.setWidth(snap.reverbWidth);
	ctx_->reverb.setHPF(snap.reverbHpf);
	ctx_->reverb.setLPF(snap.reverbLpf);

	paramBridge_.snapshotFromEngine(*fx_, paramManager_, *ctx_, runtime_);
	stageActiveMask_.store(0u, std::memory_order_relaxed);
	sidechainDuckGain_.store(1.0f, std::memory_order_relaxed);
	compGrDb_.store(0.0f, std::memory_order_relaxed);
}

void FxProcessor::applyPendingPresetOnAudioThread() {
	ParsedFxPresetState* snap = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
	if (snap != nullptr) {
		applySnapshotToLiveEngine(*snap);
		// Push onto lock-free intrusive retired list (zero allocs, zero locks, unbounded).
		ParsedFxPresetState* oldHead = retiredHead_.load(std::memory_order_relaxed);
		do {
			snap->nextRetired = oldHead;
		} while (!retiredHead_.compare_exchange_weak(oldHead, snap, std::memory_order_release,
		                                             std::memory_order_relaxed));
	}
}

void FxProcessor::destroyFxSnapshot(std::unique_ptr<ParsedFxPresetState> ptr) {
	if (!ptr) {
		return;
	}
	if (ptr->scratchCtx && ptr->fxHost) {
		ScopedEngineContext scope(*ptr->scratchCtx);
		Song* prevSong = currentSong;
		currentSong = ptr->scratchSong.get();
		ptr->fxHost->delay.discardBuffers();
		ptr->fxHost.reset();
		currentSong = prevSong;
	}
}

void FxProcessor::drainRetiredSnapshots() {
	ParsedFxPresetState* list = retiredHead_.exchange(nullptr, std::memory_order_acquire);
	while (list != nullptr) {
		ParsedFxPresetState* next = list->nextRetired;
		list->nextRetired = nullptr;
		destroyFxSnapshot(std::unique_ptr<ParsedFxPresetState>(list));
		list = next;
	}
}

void FxProcessor::handleAsyncUpdate() {
	if (!isTimerRunning()) {
		startTimerHz(30);
	}
	timerCallback();
}

void FxProcessor::timerCallback() {
	drainRetiredSnapshots();
	if (pendingPreset_.load(std::memory_order_acquire) != nullptr) {
		return;
	}
	if (paramBridge_.isSyncingFromPreset()) {
		paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	}
	if (!paramBridge_.isSyncingFromPreset() && pendingPreset_.load(std::memory_order_acquire) == nullptr
	    && retiredHead_.load(std::memory_order_acquire) == nullptr) {
		stopTimer();
	}
}

void FxProcessor::scheduleSyncPollOnMessageThread() {
	if (juce::MessageManager::getInstanceWithoutCreating() == nullptr) {
		return;
	}
	if (juce::MessageManager::getInstance()->isThisTheMessageThread()) {
		if (!isTimerRunning()) {
			startTimerHz(30);
		}
	}
	else {
		triggerAsyncUpdate();
	}
}

void FxProcessor::flushPendingPresetForTesting() {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	ParsedFxPresetState* snap = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
	if (snap != nullptr) {
		std::unique_ptr<ParsedFxPresetState> pPtr(snap);
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		applySnapshotToLiveEngine(*pPtr);
		currentSong = prevSong;
		destroyFxSnapshot(std::move(pPtr));
	}
	drainRetiredSnapshots();
	paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
}

Error FxProcessor::loadDelugeFxXmlPreset(std::string_view xml) {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	drainRetiredSnapshots();
	auto snap = parseFxXmlToSnapshot(xml);
	if (!snap) {
		return Error::FILE_CORRUPTED;
	}
	{
		std::lock_guard<std::mutex> lock(stateCacheMutex_);
		cachedFxXml_ = snap->serializedXml;
	}
	ParsedFxPresetState* prev = pendingPreset_.exchange(snap.release(), std::memory_order_acq_rel);
	destroyFxSnapshot(std::unique_ptr<ParsedFxPresetState>(prev));

	if (!isPrepared_.load(std::memory_order_acquire)) {
		ParsedFxPresetState* unconsumed = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
		if (unconsumed != nullptr) {
			std::unique_ptr<ParsedFxPresetState> pPtr(unconsumed);
			ScopedEngineContext scope(*ctx_);
			Song* prevSong = currentSong;
			currentSong = song_.get();
			applySnapshotToLiveEngine(*pPtr);
			currentSong = prevSong;
			destroyFxSnapshot(std::move(pPtr));
		}
		paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	}
	else {
		scheduleSyncPollOnMessageThread();
	}
	return Error::NONE;
}

void FxProcessor::resetToNeutral() {
	auto tmpCtx = std::make_unique<EngineContext>();
	auto tmpSong = std::make_unique<Song>(tmpCtx->song);
	std::string neutralXml;
	{
		ScopedEngineContext scope(*tmpCtx);
		Song* prevSong = currentSong;
		currentSong = tmpSong.get();
		auto tmpFx = std::make_unique<VstFxHost>();
		ParamManagerForTimeline tmpPm;
		tmpPm.setupUnpatched();
		GlobalEffectable::initParams(&tmpPm);
		tmpFx->prepare();
		tmpFx->lpfMode = FilterMode::TRANSISTOR_24DB;
		tmpFx->hpfMode = FilterMode::HPLADDER;
		tmpFx->filterRoute = FilterRoute::HIGH_TO_LOW;
		tmpFx->modFXType_ = ModFXType::NONE;
		auto* u = tmpPm.getUnpatchedParamSet();
		u->params[params::UNPATCHED_LPF_FREQ].setCurrentValueBasicForSetup(ONE_Q31);
		u->params[params::UNPATCHED_LPF_RES].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
		u->params[params::UNPATCHED_LPF_MORPH].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
		u->params[params::UNPATCHED_HPF_FREQ].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
		u->params[params::UNPATCHED_HPF_RES].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
		u->params[params::UNPATCHED_HPF_MORPH].setCurrentValueBasicForSetup(NEGATIVE_ONE_Q31);
		u->params[params::UNPATCHED_VOLUME].setCurrentValueBasicForSetup(0);
		u->params[params::UNPATCHED_PAN].setCurrentValueBasicForSetup(0);
		u->params[params::UNPATCHED_COMPRESSOR_THRESHOLD].setCurrentValueBasicForSetup(0);
		tmpFx->compressor.setThreshold(0);
		tmpCtx->reverb.setModel(deluge::dsp::Reverb::Model::MUTABLE);
		tmpCtx->reverb.setRoomSize(0.6f);
		tmpCtx->reverb.setDamping(0.72f);
		tmpCtx->reverb.setWidth(1.0f);
		tmpCtx->reverb.setHPF(0.0f);
		tmpCtx->reverb.setLPF(1.0f);
		FxParamBridge::FxRuntimeSettings rt{};
		neutralXml = serializeFxDoc(*tmpFx, tmpPm, *tmpCtx, *tmpSong, rt);
		currentSong = prevSong;
	}
	(void)loadDelugeFxXmlPreset(neutralXml);
}

std::string FxProcessor::exportDelugeFxXmlPreset() {
	std::string baseXml;
	{
		std::lock_guard<std::mutex> lock(stateCacheMutex_);
		baseXml = cachedFxXml_;
	}
	if (pendingPreset_.load(std::memory_order_acquire) != nullptr || paramBridge_.isSyncingFromPreset()) {
		return baseXml;
	}
	auto snap = parseFxXmlToSnapshot(baseXml);
	if (!snap) {
		return baseXml;
	}
	ScopedEngineContext scope(*snap->scratchCtx);
	Song* prevSong = currentSong;
	currentSong = snap->scratchSong.get();

	FxParamBridge tmpBridge;
	tmpBridge.bind(apvts_);
	tmpBridge.snapshotFromEngine(*snap->fxHost, snap->paramManager, *snap->scratchCtx, snap->runtime);
	tmpBridge.markSyncedForExport();
	tmpBridge.applyDirtyParamsToEngine(*snap->fxHost, snap->paramManager, *snap->scratchCtx, snap->runtime);

	std::string out = serializeFxDoc(*snap->fxHost, snap->paramManager, *snap->scratchCtx, *snap->scratchSong,
	                                 snap->runtime);
	currentSong = prevSong;
	return out;
}

void FxProcessor::getStateInformation(juce::MemoryBlock& destData) {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	drainRetiredSnapshots();
	if (pendingPreset_.load(std::memory_order_acquire) != nullptr
	    && !isPrepared_.load(std::memory_order_acquire)) {
		ParsedFxPresetState* snap = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
		if (snap != nullptr) {
			std::unique_ptr<ParsedFxPresetState> pPtr(snap);
			ScopedEngineContext scope(*ctx_);
			Song* prevSong = currentSong;
			currentSong = song_.get();
			applySnapshotToLiveEngine(*pPtr);
			currentSong = prevSong;
			destroyFxSnapshot(std::move(pPtr));
		}
		paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	}

	const std::string xml = exportDelugeFxXmlPreset();
	destData.replaceAll(xml.data(), xml.size());
}

void FxProcessor::setStateInformation(const void* data, int sizeInBytes) {
	if (data == nullptr || sizeInBytes <= 0) {
		return;
	}
	const std::string_view xml(static_cast<const char*>(data), static_cast<std::size_t>(sizeInBytes));
	(void)loadDelugeFxXmlPreset(xml);
}

juce::AudioProcessorEditor* FxProcessor::createEditor() {
	return new FxEditor(*this);
}

} // namespace deluge::vst

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
	return new deluge::vst::FxProcessor();
}
