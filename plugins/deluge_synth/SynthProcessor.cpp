#include "plugins/deluge_synth/SynthProcessor.h"
#include "plugins/deluge_synth/SynthEditor.h"

#include "common/denormal_guard.h"
#include "dsp/dx/dx7note.h"
#include "host_shim/model_stack_storage.h"
#include "host_shim/vst_state_envelope.h"
#include "host_shim/xml_memory_io.h"
#include "model/model_stack.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/multi_range/multi_wave_table_range.h"
#include "storage/multi_range/multisample_range.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>

namespace deluge::vst {

namespace params = deluge::modulation::params;

namespace {

std::string formatFirmwareBadge(const FirmwareVersion& fw) {
	const auto v = fw.version();
	std::ostringstream ss;
	if (fw.type() == FirmwareVersion::Type::COMMUNITY) {
		ss << 'c';
	}
	ss << static_cast<int>(v.major) << '.' << static_cast<int>(v.minor) << '.' << static_cast<int>(v.patch);
	return ss.str();
}

void swapSoundStateImpl(VstSound& src, VstSound& dst, ParamManagerForTimeline& srcPm,
                        ParamManagerForTimeline& dstPm, Song& dstSong,
                        std::unique_ptr<EmbeddedAudioBank>& liveAudioBank,
                        std::unique_ptr<EmbeddedAudioBank>& snapAudioBank) {
	dst.killAllVoices();
	dst.arpeggiator.reset();

	// Copy ModControllableAudio scalar settings WITHOUT copying Delay/ModFX/Grain backing slabs
	dst.lpfMode = src.lpfMode;
	dst.hpfMode = src.hpfMode;
	dst.filterRoute = src.filterRoute;
	dst.clippingAmount = src.clippingAmount;
	dst.bassFreq = src.bassFreq;
	dst.trebleFreq = src.trebleFreq;
	dst.sidechain.cloneFrom(&src.sidechain);
	dst.delay = src.delay;
	dst.delay.discardBuffers();
	dst.stutterConfig = src.stutterConfig;
	dst.stutterConfig.useSongStutter = false;
	dst.compressor.setup(src.compressor.getAttack(), src.compressor.getRelease(), src.compressor.getThreshold(),
	                     src.compressor.getRatio(), src.compressor.getSidechain(), src.compressor.getBlend(), 1.35f);
	dst.compressor.reset();
	dst.setModFXType(src.modFXType_);
	dst.clearModFXState();

	// Copy Sound-specific attributes
	dst.polyphonic = src.polyphonic;
	dst.maxVoiceCount = src.maxVoiceCount;
	dst.transpose = src.transpose;
	dst.cents = src.cents;
	dst.numUnison = src.numUnison;
	dst.unisonDetune = src.unisonDetune;
	dst.unisonStereoSpread = src.unisonStereoSpread;
	dst.synthMode = src.synthMode;
	dst.modulator1ToModulator0 = src.modulator1ToModulator0;
	dst.sideChainSendLevel = src.sideChainSendLevel;
	dst.oscillatorSync = src.oscillatorSync;
	dst.voicePriority = src.voicePriority;
	dst.oscRetriggerPhase = src.oscRetriggerPhase;
	dst.modulatorRetriggerPhase = src.modulatorRetriggerPhase;
	for (int m = 0; m < kNumModulators; ++m) {
		dst.modulatorTranspose[m] = src.modulatorTranspose[m];
		dst.modulatorCents[m] = src.modulatorCents[m];
	}
	for (int i = 0; i < LFO_COUNT; ++i) {
		dst.lfoConfig[i] = src.lfoConfig[i];
	}
	for (int k = 0; k < kNumModButtons; ++k) {
		for (int w = 0; w < kNumPhysicalModKnobs; ++w) {
			dst.modKnobs[k][w] = src.modKnobs[k][w];
		}
	}
	dst.arpSettings.cloneFrom(&src.arpSettings);

	// Swap Sources metadata, MultiRangeArray buffers, and DX7 patches O(1) without RT alloc/dealloc.
	for (int s = 0; s < kNumSources; ++s) {
		Source& ss = src.sources[s];
		Source& ds = dst.sources[s];
		ds.oscType = ss.oscType;
		ds.sampleControls = ss.sampleControls;
		ds.transpose = ss.transpose;
		ds.cents = ss.cents;
		ds.repeatMode = ss.repeatMode;
		ds.timeStretchAmount = ss.timeStretchAmount;
		ds.defaultRangeI = ss.defaultRangeI;
		ds.ranges.swapStateWith(&ss.ranges);
		std::swap(ds.ranges.elementSize, ss.ranges.elementSize);
		std::swap(ds.dxPatch, ss.dxPatch);
		ds.dxPatchChanged = false;
		ss.dxPatchChanged = false;
	}

	// Swap decoded Sample/WaveTable ownership O(1) so old bank retires inside snap for off-thread destruction.
	std::swap(liveAudioBank, snapAudioBank);

	// Swap ParamManager collections O(1) so old collections retire inside srcPm for off-thread destruction.
	dstPm.swapParamCollectionsWith(&srcPm);
	dstPm.getUnpatchedParamSet()->kind = params::Kind::UNPATCHED_SOUND;

	// Re-run doneReadingFromFile and full post-load patching on live dst
	dst.doneReadingFromFile();
	dst.globalSourceValues.fill(0);
	dst.sourcesChanged = 0;
	dst.monophonicExpressionValues.fill(0);
	dst.expressionSourcesChangedAtSynthLevel.reset();

	ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &dstSong, &dst, nullptr, &dstPm);
	auto* patchCableSet = dstPm.getPatchCableSet();
	auto* msPatch = ms->addParamCollectionAndId(patchCableSet, dstPm.getPatchCableSetSummary(), 0);
	patchCableSet->setupPatching(msPatch);
	dst.patcher.performInitialPatching(dst, dstPm);
	dst.reassessRenderSkippingStatus(ms->addSoundFlags());
}

void destroyParsedPatchState(std::unique_ptr<ParsedPatchState> state) {
	if (!state) {
		return;
	}
	if (state->scratchCtx && state->sound) {
		ScopedEngineContext scope(*state->scratchCtx);
		Song* prevSong = currentSong;
		currentSong = state->scratchSong.get();
		state->sound->killAllVoices();
		state->sound.reset();
		currentSong = prevSong;
	}
}

} // namespace

SynthProcessor::SynthProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts_(*this, nullptr, "DelugeSynthParams", SynthParamBridge::createParameterLayout()) {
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
		sound_ = std::make_unique<VstSound>();
		initializeDefaultPatchOnAudioState();
		currentSong = prevSong;
	}

	midiScratch_.reserve(BlockResampler::kMaxMidiEvents);
	resampler_.prepare(BlockResampler::Mode::SynthOutputOnly, 44100.0, 512);
	setLatencySamples(resampler_.getLatencySamples());
	updateTailLengthEstimate();
}

SynthProcessor::~SynthProcessor() {
	cancelPendingUpdate();
	stopTimer();
	if (auto* pending = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel)) {
		destroyParsedPatchState(std::unique_ptr<ParsedPatchState>(pending));
	}
	drainRetiredSnapshots();
	if (ctx_ && sound_) {
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		sound_->killAllVoices();
		sound_.reset();
		currentSong = prevSong;
	}
	liveAudioBank_.reset();
}

void SynthProcessor::initializeDefaultPatchOnAudioState() {
	if (paramManager_.setupWithPatching() != Error::NONE) {
		return;
	}
	VstSound::initParams(&paramManager_);
	sound_->setupAsDefaultSynth(&paramManager_);
	sound_->arpSettings.mode = ArpMode::OFF;
	sound_->stutterConfig.useSongStutter = false;
	paramManager_.ensureExpressionParamSetExists();

	ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), song_.get(), sound_.get(), nullptr,
	                                                          &paramManager_);
	auto* pcs = paramManager_.getPatchCableSet();
	pcs->setupPatching(ms->addParamCollectionAndId(pcs, paramManager_.getPatchCableSetSummary(), 0));
	sound_->patcher.performInitialPatching(*sound_, paramManager_);
	sound_->reassessRenderSkippingStatus(ms->addSoundFlags());

	paramBridge_.snapshotFromEngine(*sound_, paramManager_, *ctx_, mpeEnabled_, outputTrimDb_, arpBypass_,
	                                stutterTrigger_);
	paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	cachedPatchXml_ = MemoryXMLSerializer::serializeSoundPatch(*sound_, paramManager_, song_.get());
	cachedPatchName_ = "Init Default Synth";
	cachedFirmwareBadge_ = "c1.3.0";
	cachedWarnings_.clear();
	currentSynthMode_.store(static_cast<int>(sound_->synthMode), std::memory_order_relaxed);
}

void SynthProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	const int maxBlock = std::max(1, samplesPerBlock);
	resampler_.prepare(BlockResampler::Mode::SynthOutputOnly, sampleRate, maxBlock);
	setLatencySamples(resampler_.getLatencySamples());
	midiScratch_.reserve(BlockResampler::kMaxMidiEvents);

	{
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		sound_->prepare();
		ctx_->stutterer.prepare();
		applyPendingPresetOnAudioThread();
		currentSong = prevSong;
	}
	drainRetiredSnapshots();

	isPrepared_.store(true, std::memory_order_release);
}

void SynthProcessor::releaseResources() {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	isPrepared_.store(false, std::memory_order_release);
	if (ctx_ && sound_) {
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		sound_->killAllVoices();
		sound_->arpeggiator.reset();
		currentSong = prevSong;
	}
	for (auto& b : sustainedNotes_) {
		b.reset();
	}
	for (auto& b : heldPhysicalNotes_) {
		b.reset();
	}
	sustainPedalDown_.fill(false);
	resampler_.reset();
	drainRetiredSnapshots();
}

bool SynthProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
	const auto& out = layouts.getMainOutputChannelSet();
	return out == juce::AudioChannelSet::stereo();
}

void SynthProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
	ScopedNoDenormalsGuard noDenormals;

	const int numSamples = buffer.getNumSamples();
	const int totalCh = buffer.getNumChannels();
	for (int ch = 2; ch < totalCh; ++ch) {
		buffer.clear(ch, 0, numSamples);
	}
	if (numSamples <= 0 || totalCh < 2) {
		return;
	}

	// Update transport sync
	TransportSync::syncFromPlayHead(getPlayHead(), ctx_->transport);

	// Convert JUCE MidiBuffer into stack/pre-reserved TimedMidiEvent list (zero RT allocations)
	midiScratch_.clear();
	for (const auto meta : midiMessages) {
		if (midiScratch_.size() >= static_cast<std::size_t>(BlockResampler::kMaxMidiEvents)) {
			break;
		}
		const auto msg = meta.getMessage();
		const auto* raw = msg.getRawData();
		const int rawSize = msg.getRawDataSize();
		if (rawSize <= 0) {
			continue;
		}
		const uint8_t statusByte = raw[0];
		if (statusByte >= 0xF0u) {
			continue; // Ignore SysEx / system real-time on MIDI input
		}
		BlockResampler::TimedMidiEvent ev;
		ev.sampleOffset = meta.samplePosition;
		ev.status = statusByte;
		ev.channel = static_cast<uint8_t>(statusByte & 0x0Fu);
		ev.data1 = (rawSize >= 2) ? raw[1] : 0u;
		ev.data2 = (rawSize >= 3) ? raw[2] : 0u;
		midiScratch_.push_back(ev);
	}

	float* outL = buffer.getWritePointer(0);
	float* outR = buffer.getWritePointer(1);

	{
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();

		// Lock-free pending preset swap on audio thread
		applyPendingPresetOnAudioThread();

		// Apply dirty APVTS parameters (preserving XML q31_t for untouched params)
		paramBridge_.applyDirtyParamsToEngine(*sound_, paramManager_, *ctx_, *song_, mpeEnabled_, outputTrimDb_,
		                                      arpBypass_, stutterTrigger_);
		if (paramBridge_.hasPendingModeSync()) {
			scheduleSyncPollOnMessageThread();
		}

		resampler_.process(nullptr, nullptr, outL, outR, numSamples,
		                   std::span<const BlockResampler::TimedMidiEvent>(midiScratch_.data(), midiScratch_.size()),
		                   &SynthProcessor::internalChunkCallback, this);

		currentSynthMode_.store(static_cast<int>(sound_->synthMode), std::memory_order_relaxed);
		activeVoiceCount_.store(static_cast<int>(sound_->numActiveVoices()), std::memory_order_relaxed);
		updateTailLengthEstimate();

		currentSong = prevSong;
	}

	// Compute stereo peak for UI meters
	float peakL = 0.0f;
	float peakR = 0.0f;
	for (int i = 0; i < numSamples; ++i) {
		peakL = std::max(peakL, std::abs(outL[i]));
		peakR = std::max(peakR, std::abs(outR[i]));
	}
	outLevelL_.store(peakL, std::memory_order_relaxed);
	outLevelR_.store(peakR, std::memory_order_relaxed);
}

void SynthProcessor::internalChunkCallback(void* userData, std::span<const StereoSample> /*inAudio*/,
                                           std::span<StereoSample> outAudio,
                                           std::span<const BlockResampler::TimedMidiEvent> chunkEvents) {
	auto* self = static_cast<SynthProcessor*>(userData);
	self->processInternalChunk(outAudio, chunkEvents);
}

void SynthProcessor::processInternalChunk(std::span<StereoSample> outAudio,
                                          std::span<const BlockResampler::TimedMidiEvent> chunkEvents) {
	ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), song_.get(), sound_.get(), nullptr,
	                                                          &paramManager_);

	// Respect Arp Bypass toggle without clobbering arpSettings.mode when bypassed
	const ArpMode savedArpMode = sound_->arpSettings.mode;
	if (arpBypass_ && savedArpMode != ArpMode::OFF) {
		sound_->arpSettings.mode = ArpMode::OFF;
	}

	for (const auto& ev : chunkEvents) {
		handleMidiEvent(ev, ms);
	}

	// 1. Zero per-instance rendering and reverb buffers
	const std::size_t n = outAudio.size();
	std::fill_n(ctx_->renderingMemory.begin(), n, StereoSample{0, 0});
	std::fill_n(ctx_->reverbMemory.begin(), n, 0);

	// 2. Render Sound
	auto renderSpan = std::span<StereoSample>(ctx_->renderingMemory.data(), n);
	sound_->render(ms, renderSpan, ctx_->reverbMemory.data(), 0);

	// 3. Explicit post-Sound::render Reverb step (§2.6)
	int32_t revAmpL = ONE_Q31 >> 1;
	int32_t revAmpR = ONE_Q31 >> 1;
	if (ctx_->reverbPan != 0) {
		int32_t panL = 0;
		int32_t panR = 0;
		if (shouldDoPanning(ctx_->reverbPan, &panL, &panR)) {
			revAmpL = multiply_32x32_rshift32(panL, revAmpL) << 2;
			revAmpR = multiply_32x32_rshift32(panR, revAmpR) << 2;
		}
	}
	ctx_->reverb.setPanLevels(revAmpL, revAmpR);
	ctx_->reverb.process(std::span<int32_t>(ctx_->reverbMemory.data(), n), renderSpan);
	ctx_->audioSampleTimer += static_cast<uint32_t>(n);

	// Restore arp mode if bypassed
	if (arpBypass_ && savedArpMode != ArpMode::OFF) {
		sound_->arpSettings.mode = savedArpMode;
	}

	// 4. Output headroom scaling + trim -> outAudio (BlockResampler handles q31->float clamp)
	const double trimGain = (std::abs(outputTrimDb_) <= 0.01f)
	                            ? 1.0
	                            : std::pow(10.0, static_cast<double>(outputTrimDb_) / 20.0);
	const double totalGain = kDelugeSynthOutputScale * trimGain;
	for (std::size_t i = 0; i < n; ++i) {
		const double l = std::clamp(static_cast<double>(renderSpan[i].l) * totalGain, -2147483648.0, 2147483647.0);
		const double r = std::clamp(static_cast<double>(renderSpan[i].r) * totalGain, -2147483648.0, 2147483647.0);
		outAudio[i].l = static_cast<int32_t>(std::llround(l));
		outAudio[i].r = static_cast<int32_t>(std::llround(r));
	}
}

void SynthProcessor::handleMidiEvent(const BlockResampler::TimedMidiEvent& ev, ModelStackWithThreeMainThings* ms) {
	const uint8_t msgType = ev.status & 0xF0u;
	const uint8_t ch = ev.channel & 0x0Fu;
	const int32_t fromChan = mpeEnabled_ ? static_cast<int32_t>(ch) : 16;

	if (msgType == 0x90u && ev.data2 > 0) {
		const int note = static_cast<int>(ev.data1 & 0x7Fu);
		heldPhysicalNotes_[ch].set(static_cast<std::size_t>(note));
		// If this note was sustained via pedal, retrigger cleanly by releasing the sustained state first
		if (sustainedNotes_[ch].test(static_cast<std::size_t>(note))) {
			sustainedNotes_[ch].reset(static_cast<std::size_t>(note));
			sound_->noteOff(ms, note);
		}
		const int16_t* mpePtr = mpeEnabled_ ? channelMpeValues_[ch].data() : zeroMPEValues;
		sound_->noteOn(ms, note, mpePtr, 0, 0, 0, static_cast<int32_t>(ev.data2), fromChan);
	}
	else if (msgType == 0x80u || (msgType == 0x90u && ev.data2 == 0)) {
		const int note = static_cast<int>(ev.data1 & 0x7Fu);
		heldPhysicalNotes_[ch].reset(static_cast<std::size_t>(note));
		if (sustainPedalDown_[ch]) {
			sustainedNotes_[ch].set(static_cast<std::size_t>(note));
		}
		else {
			sound_->noteOff(ms, note);
		}
	}
	else if (msgType == 0xE0u) { // Pitch Bend
		const uint32_t val14 = static_cast<uint32_t>(ev.data1 & 0x7Fu) | (static_cast<uint32_t>(ev.data2 & 0x7Fu) << 7);
		const int32_t val32 = (static_cast<int32_t>(val14) - 8192) << 18;
		if (mpeEnabled_) {
			channelMpeValues_[ch][X_PITCH_BEND] = static_cast<int16_t>(val32 >> 16);
			sound_->polyphonicExpressionEventOnChannelOrNote(val32, X_PITCH_BEND, ch, MIDICharacteristic::CHANNEL);
		}
		else {
			sound_->monophonicExpressionEvent(val32, X_PITCH_BEND);
		}
	}
	else if (msgType == 0xD0u) { // Channel Aftertouch
		const int32_t val32 = static_cast<int32_t>(ev.data1 & 0x7Fu) << 24;
		if (mpeEnabled_) {
			channelMpeValues_[ch][Z_PRESSURE] = static_cast<int16_t>(val32 >> 16);
			sound_->polyphonicExpressionEventOnChannelOrNote(val32, Z_PRESSURE, ch, MIDICharacteristic::CHANNEL);
		}
		else {
			sound_->monophonicExpressionEvent(val32, Z_PRESSURE);
		}
	}
	else if (msgType == 0xA0u) { // Polyphonic Aftertouch
		const int note = static_cast<int>(ev.data1 & 0x7Fu);
		const int32_t val32 = static_cast<int32_t>(ev.data2 & 0x7Fu) << 24;
		sound_->polyphonicExpressionEventOnChannelOrNote(val32, Z_PRESSURE, note, MIDICharacteristic::NOTE);
	}
	else if (msgType == 0xB0u) { // Control Change
		const uint8_t cc = ev.data1 & 0x7Fu;
		const uint8_t val = ev.data2 & 0x7Fu;
		if (cc == 64u) { // Sustain Pedal
			const bool down = (val >= 64u);
			const bool wasDown = sustainPedalDown_[ch];
			sustainPedalDown_[ch] = down;
			if (wasDown && !down) {
				// Release all notes held solely by sustain pedal on this channel
				for (int note = 0; note < 128; ++note) {
					if (sustainedNotes_[ch].test(static_cast<std::size_t>(note))) {
						sustainedNotes_[ch].reset(static_cast<std::size_t>(note));
						if (!heldPhysicalNotes_[ch].test(static_cast<std::size_t>(note))) {
							sound_->noteOff(ms, note);
						}
					}
				}
			}
		}
		else if (cc == 1u) { // Mod Wheel -> monophonic Y expression (unipolar)
			const int32_t val32 = static_cast<int32_t>(val) << 24;
			sound_->monophonicExpressionEvent(val32, Y_SLIDE_TIMBRE);
		}
		else if (cc == 74u) { // MPE Slide / CC74 (bipolar)
			const int32_t val32 = (static_cast<int32_t>(val) - 64) << 25;
			if (mpeEnabled_) {
				channelMpeValues_[ch][Y_SLIDE_TIMBRE] = static_cast<int16_t>(val32 >> 16);
				sound_->polyphonicExpressionEventOnChannelOrNote(val32, Y_SLIDE_TIMBRE, ch,
				                                                 MIDICharacteristic::CHANNEL);
			}
			else {
				sound_->monophonicExpressionEvent(val32, Y_SLIDE_TIMBRE);
			}
		}
		else if (cc == 120u) { // All Sound Off
			sustainPedalDown_[ch] = false;
			heldPhysicalNotes_[ch].reset();
			sustainedNotes_[ch].reset();
			sound_->killAllVoices();
			sound_->arpeggiator.reset();
		}
		else if (cc == 123u) { // All Notes Off
			sustainPedalDown_[ch] = false;
			heldPhysicalNotes_[ch].reset();
			sustainedNotes_[ch].reset();
			sound_->allNotesOff(ms);
		}
	}
}

void SynthProcessor::updateTailLengthEstimate() noexcept {
	double tail = 0.25;
	auto* patched = paramManager_.getPatchedParamSet();
	if (patched != nullptr) {
		const int32_t rel = patched->getValue(params::LOCAL_ENV_0_RELEASE);
		const double relNorm = q31ToNormalized(rel);
		tail = std::max(tail, 0.1 + relNorm * 4.0);

		const int32_t revAmt = patched->getValue(params::GLOBAL_REVERB_AMOUNT);
		if (revAmt > -2100000000) {
			tail = std::max(tail, 1.5 + static_cast<double>(ctx_->reverb.getRoomSize()) * 4.5);
		}
		const int32_t delFb = patched->getValue(params::GLOBAL_DELAY_FEEDBACK);
		if (delFb > -2100000000) {
			tail = std::max(tail, 2.0 + q31ToNormalized(delFb) * 4.0);
		}
	}
	tailLengthSeconds_.store(tail, std::memory_order_relaxed);
}

double SynthProcessor::getTailLengthSeconds() const {
	return tailLengthSeconds_.load(std::memory_order_relaxed);
}

std::unique_ptr<ParsedPatchState> SynthProcessor::parseXmlToSnapshot(
    std::string_view xml, std::string_view patchName, std::shared_ptr<const EmbeddedAssetArchive> assetArchive) {
	if (xml.empty()) {
		return nullptr;
	}

	auto snap = std::make_unique<ParsedPatchState>();
	snap->assetArchive = std::move(assetArchive);
	std::string innerSoundXml;

	// Accept BOTH `<delugeVstState>` wrapper and raw `<sound>`/`<synth>` Deluge XML!
	// Parse root XML tag properly (skipping prolog/comments/whitespace) rather than substring matching,
	// so raw <sound> patches mentioning "delugeVstState" in comments/filenames are never misclassified.
	bool isWrapper = false;
	{
		std::size_t i = 0;
		while (i < xml.size()) {
			while (i < xml.size()
			       && (xml[i] == ' ' || xml[i] == '\t' || xml[i] == '\r' || xml[i] == '\n')) {
				++i;
			}
			if (i + 2 <= xml.size() && xml.substr(i, 2) == "<?") {
				const auto endPos = xml.find("?>", i + 2);
				if (endPos == std::string_view::npos) {
					break;
				}
				i = endPos + 2;
				continue;
			}
			if (i + 4 <= xml.size() && xml.substr(i, 4) == "<!--") {
				const auto endPos = xml.find("-->", i + 4);
				if (endPos == std::string_view::npos) {
					break;
				}
				i = endPos + 3;
				continue;
			}
			break;
		}
		if (i < xml.size() && xml[i] == '<') {
			constexpr std::string_view kWrapperTag = "<delugeVstState";
			if (xml.substr(i).starts_with(kWrapperTag)) {
				const std::size_t after = i + kWrapperTag.size();
				if (after == xml.size() || xml[after] == ' ' || xml[after] == '\t' || xml[after] == '\r'
				    || xml[after] == '\n' || xml[after] == '>' || xml[after] == '/') {
					isWrapper = true;
				}
			}
		}
	}

	if (isWrapper) {
		const juce::String juceXml(xml.data(), xml.size());
		auto parsed = juce::XmlDocument::parse(juceXml);
		if (parsed == nullptr || !parsed->hasTagName("delugeVstState")) {
			return nullptr;
		}
		snap->hasWrapperMeta = true;
		if (auto* vstEl = parsed->getChildByName("vstSettings")) {
			snap->mpeEnabled = vstEl->getBoolAttribute("mpe", false);
			snap->outputTrimDb = static_cast<float>(vstEl->getDoubleAttribute("outputTrimDb", 0.0));
			snap->arpBypass = vstEl->getBoolAttribute("arpBypass", false);
			snap->reverbModel = vstEl->getIntAttribute("reverbModel", 1);
			snap->reverbRoom = static_cast<float>(vstEl->getDoubleAttribute("reverbRoom", 0.6));
			snap->reverbDamp = static_cast<float>(vstEl->getDoubleAttribute("reverbDamp", 0.72));
			snap->reverbWidth = static_cast<float>(vstEl->getDoubleAttribute("reverbWidth", 1.0));
			snap->reverbHpf = static_cast<float>(vstEl->getDoubleAttribute("reverbHpf", 0.0));
			snap->reverbLpf = static_cast<float>(vstEl->getDoubleAttribute("reverbLpf", 1.0));
		}
		if (parsed->hasAttribute("patchName")) {
			snap->patchName = parsed->getStringAttribute("patchName").toStdString();
		}
		if (auto* soundEl = parsed->getChildByName("sound")) {
			innerSoundXml = soundEl->toString().toStdString();
		}
		else if (auto* synthEl = parsed->getChildByName("synth")) {
			innerSoundXml = synthEl->toString().toStdString();
		}
		else {
			return nullptr;
		}
	}
	else {
		innerSoundXml.assign(xml);
	}

	snap->scratchCtx = std::make_unique<EngineContext>();
	snap->scratchSong = std::make_unique<Song>(snap->scratchCtx->song);
	if (snap->assetArchive != nullptr && !snap->assetArchive->assets.empty()) {
		snap->audioBank = std::make_unique<EmbeddedAudioBank>();
	}
	{
		ScopedEngineContext scope(*snap->scratchCtx);
		Song* prevSong = currentSong;
		currentSong = snap->scratchSong.get();
		snap->sound = std::make_unique<VstSound>();
		auto res = loadSoundPatchFromXml(innerSoundXml, *snap->scratchCtx, *snap->scratchSong, *snap->sound,
		                                 snap->paramManager, false, snap->assetArchive.get(),
		                                 snap->audioBank.get());
		currentSong = prevSong;

		if (res.error != Error::NONE) {
			destroyParsedPatchState(std::move(snap));
			return nullptr;
		}
		snap->warnings = std::move(res.warnings);
		snap->firmwareVersionText = formatFirmwareBadge(res.firmwareVersion);
	}

	if (snap->scratchCtx && snap->sound) {
		ScopedEngineContext scope(*snap->scratchCtx);
		Song* prevSong = currentSong;
		currentSong = snap->scratchSong.get();
		snap->sourceXml = MemoryXMLSerializer::serializeSoundPatch(*snap->sound, snap->paramManager,
		                                                             snap->scratchSong.get());
		currentSong = prevSong;
	}
	if (!patchName.empty()) {
		snap->patchName.assign(patchName);
	}
	else if (snap->patchName == "Init Patch" && !snap->hasWrapperMeta) {
		snap->patchName = "Loaded XML";
	}
	return snap;
}

void SynthProcessor::applySnapshotToLiveEngine(ParsedPatchState& snap) {
	swapSoundStateImpl(*snap.sound, *sound_, snap.paramManager, paramManager_, *song_, liveAudioBank_, snap.audioBank);

	if (snap.hasWrapperMeta) {
		mpeEnabled_ = snap.mpeEnabled;
		outputTrimDb_ = snap.outputTrimDb;
		arpBypass_ = snap.arpBypass;
		const auto model = static_cast<deluge::dsp::Reverb::Model>(std::clamp(snap.reverbModel, 0, 2));
		if (ctx_->reverb.getModel() != model) {
			ctx_->reverb.setModel(model);
		}
		ctx_->reverb.setRoomSize(snap.reverbRoom);
		ctx_->reverb.setDamping(snap.reverbDamp);
		ctx_->reverb.setWidth(snap.reverbWidth);
		ctx_->reverb.setHPF(snap.reverbHpf);
		ctx_->reverb.setLPF(snap.reverbLpf);
	}
	else {
		mpeEnabled_ = false;
		arpBypass_ = false;
	}
	stutterTrigger_ = false;

	paramBridge_.snapshotFromEngine(*sound_, paramManager_, *ctx_, mpeEnabled_, outputTrimDb_, arpBypass_,
	                                stutterTrigger_);
	currentSynthMode_.store(static_cast<int>(sound_->synthMode), std::memory_order_relaxed);
	activeVoiceCount_.store(0, std::memory_order_relaxed);

	for (auto& b : sustainedNotes_) {
		b.reset();
	}
	for (auto& b : heldPhysicalNotes_) {
		b.reset();
	}
	sustainPedalDown_.fill(false);
}

void SynthProcessor::applyPendingPresetOnAudioThread() {
	ParsedPatchState* snap = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
	if (snap != nullptr) {
		applySnapshotToLiveEngine(*snap);
		// Push onto lock-free intrusive retired list (zero allocs, zero locks, unbounded).
		ParsedPatchState* oldHead = retiredHead_.load(std::memory_order_relaxed);
		do {
			snap->nextRetired = oldHead;
		} while (!retiredHead_.compare_exchange_weak(oldHead, snap, std::memory_order_release,
		                                             std::memory_order_relaxed));
	}
}

void SynthProcessor::drainRetiredSnapshots() {
	ParsedPatchState* list = retiredHead_.exchange(nullptr, std::memory_order_acquire);
	while (list != nullptr) {
		ParsedPatchState* next = list->nextRetired;
		list->nextRetired = nullptr;
		destroyParsedPatchState(std::unique_ptr<ParsedPatchState>(list));
		list = next;
	}
}

void SynthProcessor::handleAsyncUpdate() {
	if (!isTimerRunning()) {
		startTimerHz(30);
	}
	timerCallback();
}

void SynthProcessor::timerCallback() {
	drainRetiredSnapshots();
	if (pendingPreset_.load(std::memory_order_acquire) != nullptr) {
		return;
	}
	if (paramBridge_.isSyncingFromPreset()) {
		paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	}
	else if (paramBridge_.hasPendingModeSync()) {
		paramBridge_.syncModeFiltersToApvtsOnMessageThread(apvts_);
	}
	if (!paramBridge_.isSyncingFromPreset() && !paramBridge_.hasPendingModeSync()
	    && pendingPreset_.load(std::memory_order_acquire) == nullptr
	    && retiredHead_.load(std::memory_order_acquire) == nullptr) {
		stopTimer();
	}
}

void SynthProcessor::scheduleSyncPollOnMessageThread() {
	if (juce::MessageManager::getInstanceWithoutCreating() == nullptr) {
		return;
	}
	if (juce::MessageManager::getInstance()->isThisTheMessageThread()) {
		if (!isTimerRunning()) {
			startTimerHz(30);
		}
	}
	else {
		// Safe: AsyncUpdater tracks lifetime via WeakReference / cancelPendingUpdate() in ~SynthProcessor().
		triggerAsyncUpdate();
	}
}

void SynthProcessor::flushPendingPresetForTesting() {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	ParsedPatchState* snap = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
	if (snap != nullptr) {
		std::unique_ptr<ParsedPatchState> pPtr(snap);
		ScopedEngineContext scope(*ctx_);
		Song* prevSong = currentSong;
		currentSong = song_.get();
		applySnapshotToLiveEngine(*pPtr);
		currentSong = prevSong;
		destroyParsedPatchState(std::move(pPtr));
	}
	drainRetiredSnapshots();
	paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
}

Error SynthProcessor::loadDelugeXmlPreset(std::string_view xml, std::string_view patchName) {
	return loadDelugeState(xml, nullptr, patchName);
}

Error SynthProcessor::loadDelugeState(std::string_view xml, std::shared_ptr<const EmbeddedAssetArchive> assetArchive,
                                      std::string_view patchName) {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	drainRetiredSnapshots();
	auto snap = parseXmlToSnapshot(xml, patchName, std::move(assetArchive));
	if (!snap) {
		std::lock_guard<std::mutex> lock(stateSnapshotMutex_);
		lastErrorText_ = "Invalid or incompatible Deluge XML patch.";
		return Error::FILE_CORRUPTED;
	}

	{
		std::lock_guard<std::mutex> lock(stateSnapshotMutex_);
		// Unconditionally assign cachedAssetArchive_ so loading a plain v1 XML preset clears any stale archive.
		cachedAssetArchive_ = snap->assetArchive;
		cachedPatchXml_ = snap->sourceXml;
		cachedPatchName_ = snap->patchName;
		cachedFirmwareBadge_ = snap->firmwareVersionText;
		cachedWarnings_ = snap->warnings;
		lastErrorText_.clear();
		pendingWrapperMeta_ = snap->hasWrapperMeta;
		pendingMpeEnabled_ = snap->mpeEnabled;
		pendingOutputTrimDb_ = snap->outputTrimDb;
		pendingArpBypass_ = snap->arpBypass;
		pendingReverbModel_ = snap->reverbModel;
		pendingReverbRoom_ = snap->reverbRoom;
		pendingReverbDamp_ = snap->reverbDamp;
		pendingReverbWidth_ = snap->reverbWidth;
		pendingReverbHpf_ = snap->reverbHpf;
		pendingReverbLpf_ = snap->reverbLpf;
	}

	ParsedPatchState* prev = pendingPreset_.exchange(snap.release(), std::memory_order_acq_rel);
	if (prev != nullptr) {
		destroyParsedPatchState(std::unique_ptr<ParsedPatchState>(prev));
	}

	// If audio is not running (e.g. offline test / suspended host), apply immediately while holding nonRtStateMutex_
	if (!isPrepared_.load(std::memory_order_acquire)) {
		ParsedPatchState* unconsumed = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
		if (unconsumed != nullptr) {
			std::unique_ptr<ParsedPatchState> pPtr(unconsumed);
			ScopedEngineContext scope(*ctx_);
			Song* prevSong = currentSong;
			currentSong = song_.get();
			applySnapshotToLiveEngine(*pPtr);
			currentSong = prevSong;
			destroyParsedPatchState(std::move(pPtr));
		}
		paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	}
	else {
		scheduleSyncPollOnMessageThread();
	}
	return Error::NONE;
}

void SynthProcessor::resetToInitPatch() {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	drainRetiredSnapshots();
	auto snap = std::make_unique<ParsedPatchState>();
	snap->scratchCtx = std::make_unique<EngineContext>();
	snap->scratchSong = std::make_unique<Song>(snap->scratchCtx->song);
	{
		ScopedEngineContext scope(*snap->scratchCtx);
		Song* prevSong = currentSong;
		currentSong = snap->scratchSong.get();
		snap->sound = std::make_unique<VstSound>();
		snap->paramManager.setupWithPatching();
		VstSound::initParams(&snap->paramManager);
		snap->sound->setupAsDefaultSynth(&snap->paramManager);
		snap->sound->arpSettings.mode = ArpMode::OFF;
		snap->paramManager.ensureExpressionParamSetExists();
		ModelStackStorage msStorage;
		auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), snap->scratchSong.get(),
		                                                          snap->sound.get(), nullptr, &snap->paramManager);
		auto* pcs = snap->paramManager.getPatchCableSet();
		pcs->setupPatching(ms->addParamCollectionAndId(pcs, snap->paramManager.getPatchCableSetSummary(), 0));
		snap->sound->patcher.performInitialPatching(*snap->sound, snap->paramManager);
		snap->sound->reassessRenderSkippingStatus(ms->addSoundFlags());
		snap->sourceXml = MemoryXMLSerializer::serializeSoundPatch(*snap->sound, snap->paramManager,
		                                                             snap->scratchSong.get());
		currentSong = prevSong;
	}
	snap->patchName = "Init Default Synth";
	snap->firmwareVersionText = "c1.3.0";

	{
		std::lock_guard<std::mutex> lock(stateSnapshotMutex_);
		cachedAssetArchive_.reset();
		cachedPatchXml_ = snap->sourceXml;
		cachedPatchName_ = snap->patchName;
		cachedFirmwareBadge_ = snap->firmwareVersionText;
		cachedWarnings_.clear();
		lastErrorText_.clear();
		pendingWrapperMeta_ = false;
	}

	ParsedPatchState* prev = pendingPreset_.exchange(snap.release(), std::memory_order_acq_rel);
	if (prev != nullptr) {
		destroyParsedPatchState(std::unique_ptr<ParsedPatchState>(prev));
	}
	if (!isPrepared_.load(std::memory_order_acquire)) {
		ParsedPatchState* unconsumed = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
		if (unconsumed != nullptr) {
			std::unique_ptr<ParsedPatchState> pPtr(unconsumed);
			ScopedEngineContext scope(*ctx_);
			Song* prevSong = currentSong;
			currentSong = song_.get();
			applySnapshotToLiveEngine(*pPtr);
			currentSong = prevSong;
			destroyParsedPatchState(std::move(pPtr));
		}
		paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	}
	else {
		scheduleSyncPollOnMessageThread();
	}
}

std::string SynthProcessor::exportDelugeXmlPreset() {
	std::string baseXml;
	{
		std::lock_guard<std::mutex> lock(stateSnapshotMutex_);
		baseXml = cachedPatchXml_;
	}
	if (baseXml.empty()) {
		return {};
	}
	// If APVTS has not yet synced to the latest loaded preset, return the exact loaded XML directly.
	if (paramBridge_.isSyncingFromPreset()) {
		return baseXml;
	}
	auto tmpCtx = std::make_unique<EngineContext>();
	auto tmpSong = std::make_unique<Song>(tmpCtx->song);
	ScopedEngineContext scope(*tmpCtx);
	Song* prevSong = currentSong;
	currentSong = tmpSong.get();
	auto tmpSound = std::make_unique<VstSound>();
	ParamManagerForTimeline tmpPm;
	// Export needs only XML structure + parameter values; skipping embedded WAV/AIFF decoding and wavetable FFTs
	// avoids multi-hundred-millisecond work on every DAW auto-save while preserving fileName and zone metadata.
	auto res = loadSoundPatchFromXml(baseXml, *tmpCtx, *tmpSong, *tmpSound, tmpPm, true, nullptr, nullptr);
	if (res.error != Error::NONE) {
		tmpSound->killAllVoices();
		tmpSound.reset();
		currentSong = prevSong;
		return baseXml;
	}
	const bool mpeNow = (apvts_.getRawParameterValue("mpe_enabled")->load(std::memory_order_relaxed) >= 0.5f);
	const float trimNow = apvts_.getRawParameterValue("output_trim")->load(std::memory_order_relaxed);
	const bool arpBypassNow = (apvts_.getRawParameterValue("arp_bypass")->load(std::memory_order_relaxed) >= 0.5f);

	SynthParamBridge tmpBridge;
	tmpBridge.bind(apvts_);
	tmpBridge.snapshotFromEngine(*tmpSound, tmpPm, *tmpCtx, mpeNow, trimNow, arpBypassNow, false);
	tmpBridge.markSyncedForExport();
	bool dummyMpe = mpeNow;
	float dummyTrim = trimNow;
	bool dummyArp = arpBypassNow;
	bool dummyStut = false;
	tmpBridge.applyDirtyParamsToEngine(*tmpSound, tmpPm, *tmpCtx, *tmpSong, dummyMpe, dummyTrim, dummyArp, dummyStut);

	std::string outXml = MemoryXMLSerializer::serializeSoundPatch(*tmpSound, tmpPm, tmpSong.get());
	tmpSound->killAllVoices();
	tmpSound.reset();
	currentSong = prevSong;
	return outXml;
}

void SynthProcessor::getStateInformation(juce::MemoryBlock& destData) {
	std::lock_guard<std::mutex> stateLock(nonRtStateMutex_);
	drainRetiredSnapshots();
	if (pendingPreset_.load(std::memory_order_acquire) != nullptr
	    && !isPrepared_.load(std::memory_order_acquire)) {
		ParsedPatchState* snap = pendingPreset_.exchange(nullptr, std::memory_order_acq_rel);
		if (snap != nullptr) {
			std::unique_ptr<ParsedPatchState> pPtr(snap);
			ScopedEngineContext scope(*ctx_);
			Song* prevSong = currentSong;
			currentSong = song_.get();
			applySnapshotToLiveEngine(*pPtr);
			currentSong = prevSong;
			destroyParsedPatchState(std::move(pPtr));
		}
		paramBridge_.syncSnapshotToApvtsOnMessageThread(apvts_);
	}

	std::string patchNameCopy;
	std::string baseXmlCopy;
	std::shared_ptr<const EmbeddedAssetArchive> archiveCopy;
	bool usePendingMeta = false;
	bool mpeNow = false;
	float trimNow = 0.0f;
	bool arpBypassNow = false;
	int revModel = 1;
	float revRoom = 0.6f;
	float revDamp = 0.72f;
	float revWidth = 1.0f;
	float revHpf = 0.0f;
	float revLpf = 1.0f;
	{
		std::lock_guard<std::mutex> lock(stateSnapshotMutex_);
		archiveCopy = cachedAssetArchive_;
		patchNameCopy = cachedPatchName_;
		baseXmlCopy = cachedPatchXml_;
		usePendingMeta = (pendingPreset_.load(std::memory_order_acquire) != nullptr
		                  || paramBridge_.isSyncingFromPreset())
		                 && pendingWrapperMeta_;
		if (usePendingMeta) {
			mpeNow = pendingMpeEnabled_;
			trimNow = pendingOutputTrimDb_;
			arpBypassNow = pendingArpBypass_;
			revModel = pendingReverbModel_;
			revRoom = pendingReverbRoom_;
			revDamp = pendingReverbDamp_;
			revWidth = pendingReverbWidth_;
			revHpf = pendingReverbHpf_;
			revLpf = pendingReverbLpf_;
		}
	}

	if (!usePendingMeta) {
		mpeNow = (apvts_.getRawParameterValue("mpe_enabled")->load(std::memory_order_relaxed) >= 0.5f);
		trimNow = apvts_.getRawParameterValue("output_trim")->load(std::memory_order_relaxed);
		arpBypassNow = (apvts_.getRawParameterValue("arp_bypass")->load(std::memory_order_relaxed) >= 0.5f);
		revModel = static_cast<int>(std::lround(apvts_.getRawParameterValue("reverb_model")->load()));
		revRoom = apvts_.getRawParameterValue("reverb_room")->load();
		revDamp = apvts_.getRawParameterValue("reverb_damp")->load();
		revWidth = apvts_.getRawParameterValue("reverb_width")->load();
		revHpf = apvts_.getRawParameterValue("reverb_hpf")->load();
		revLpf = apvts_.getRawParameterValue("reverb_lpf")->load();
	}

	const std::string soundXml =
	    (pendingPreset_.load(std::memory_order_acquire) != nullptr) ? baseXmlCopy : exportDelugeXmlPreset();

	std::string body = soundXml;
	if (auto pos = body.find("<sound"); pos != std::string::npos) {
		body = body.substr(pos);
	}

	auto escapeXmlAttr = [](std::string_view text) {
		std::string out;
		out.reserve(text.size() + 8);
		for (char c : text) {
			switch (c) {
			case '&':
				out.append("&amp;");
				break;
			case '<':
				out.append("&lt;");
				break;
			case '>':
				out.append("&gt;");
				break;
			case '"':
				out.append("&quot;");
				break;
			case '\'':
				out.append("&apos;");
				break;
			default:
				out.push_back(c);
				break;
			}
		}
		return out;
	};

	std::ostringstream ss;
	ss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
	ss << "<delugeVstState version=\"1\" patchName=\"" << escapeXmlAttr(patchNameCopy) << "\">\n";
	ss << "<vstSettings mpe=\"" << (mpeNow ? 1 : 0) << "\" outputTrimDb=\"" << trimNow << "\" arpBypass=\""
	   << (arpBypassNow ? 1 : 0) << "\" reverbModel=\"" << revModel << "\" reverbRoom=\"" << revRoom
	   << "\" reverbDamp=\"" << revDamp << "\" reverbWidth=\"" << revWidth << "\" reverbHpf=\"" << revHpf
	   << "\" reverbLpf=\"" << revLpf << "\" />\n";
	ss << body << "\n</delugeVstState>\n";

	const std::string full = ss.str();
	if (archiveCopy && !archiveCopy->assets.empty()) {
		std::string envErr;
		const std::vector<uint8_t> framed = serializeStateEnvelope(full, archiveCopy->assets, &envErr);
		if (framed.empty()) {
			std::lock_guard<std::mutex> lock(stateSnapshotMutex_);
			lastErrorText_ = envErr.empty() ? "Failed to serialize DVST v2 state envelope." : envErr;
			return;
		}
		destData.replaceAll(framed.data(), framed.size());
		return;
	}
	destData.replaceAll(full.data(), full.size());
}

void SynthProcessor::setStateInformation(const void* data, int sizeInBytes) {
	if (data == nullptr || sizeInBytes <= 0) {
		return;
	}
	const std::span<const uint8_t> rawBytes(static_cast<const uint8_t*>(data),
	                                        static_cast<std::size_t>(sizeInBytes));
	ParsedStateEnvelope env;
	std::string envErr;
	if (!parseStateEnvelope(rawBytes, env, &envErr, false)) {
		std::lock_guard<std::mutex> lock(stateSnapshotMutex_);
		lastErrorText_ = envErr.empty() ? "Malformed DVST state envelope." : envErr;
		return;
	}
	std::shared_ptr<const EmbeddedAssetArchive> archive;
	if (!env.assets.empty()) {
		auto mutableArchive = std::make_shared<EmbeddedAssetArchive>();
		mutableArchive->assets = std::move(env.assets);
		archive = std::move(mutableArchive);
	}
	(void)loadDelugeState(env.xml, std::move(archive));
}

std::string SynthProcessor::getPatchName() const {
	std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(stateSnapshotMutex_));
	return cachedPatchName_;
}

std::string SynthProcessor::getFirmwareBadge() const {
	std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(stateSnapshotMutex_));
	return cachedFirmwareBadge_;
}

std::vector<std::string> SynthProcessor::getWarnings() const {
	std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(stateSnapshotMutex_));
	return cachedWarnings_;
}

std::string SynthProcessor::getLastErrorText() const {
	std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(stateSnapshotMutex_));
	return lastErrorText_;
}

juce::AudioProcessorEditor* SynthProcessor::createEditor() {
	return new SynthEditor(*this);
}

} // namespace deluge::vst

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
	return new deluge::vst::SynthProcessor();
}
