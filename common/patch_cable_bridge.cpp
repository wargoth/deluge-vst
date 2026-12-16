#include "common/patch_cable_bridge.h"

#include "host_shim/model/song/song.h"
#include "host_shim/model_stack_storage.h"
#include "model/model_stack.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound.h"
#include <algorithm>
#include <cstring>

namespace deluge::vst {

namespace {

bool isDestinationModAllowed(Sound& sound, ParamManagerForTimeline& pm, PatchSource source, ParamDescriptor dest) noexcept {
	if (source == PatchSource::NONE || source == PatchSource::SOON || source == PatchSource::NOT_AVAILABLE) {
		return false;
	}
	if (dest.isNull()) {
		return false;
	}
	const int32_t p = dest.getJustTheParam();
	if (p < 0 || p >= deluge::modulation::params::GLOBAL_NONE) {
		return false;
	}
	auto* pcs = pm.getPatchCableSetAllowJibberish();
	if (pcs == nullptr) {
		return false;
	}
	if (!dest.isJustAParam()) {
		// 2nd-order depth-controlling cable: verify target primary cable exists and its top-level source is allowed.
		const PatchSource topSource = dest.getTopLevelSource();
		if (topSource == PatchSource::NONE || topSource == PatchSource::NOT_AVAILABLE) {
			return false;
		}
		if (source >= kFirstLocalSource && p >= deluge::modulation::params::FIRST_GLOBAL) {
			return false;
		}
		const ParamDescriptor targetDesc = dest.getDestination();
		if (pcs->getPatchCableIndex(dest.getBottomLevelSource(), targetDesc, nullptr, false) == 255) {
			return false;
		}
		return sound.maySourcePatchToParam(topSource, static_cast<uint8_t>(p), &pm) != PatchCableAcceptance::DISALLOWED;
	}
	return sound.maySourcePatchToParam(source, static_cast<uint8_t>(p), &pm) != PatchCableAcceptance::DISALLOWED;
}

} // namespace

PatchCableBridge::~PatchCableBridge() {
	drainRetiredNodes();
}

bool PatchCableBridge::pushCommand(const ModCommand& cmd) noexcept {
	const std::size_t head = commandQueue_.head.load(std::memory_order_relaxed);
	const std::size_t nextHead = (head + 1u) % kCommandQueueCapacity;
	if (nextHead == commandQueue_.tail.load(std::memory_order_acquire)) {
		return false;
	}
	commandQueue_.buffer[head] = cmd;
	commandQueue_.head.store(nextHead, std::memory_order_release);
	return true;
}

bool PatchCableBridge::popCommand(ModCommand& out) noexcept {
	const std::size_t tail = commandQueue_.tail.load(std::memory_order_relaxed);
	if (tail == commandQueue_.head.load(std::memory_order_acquire)) {
		return false;
	}
	out = commandQueue_.buffer[tail];
	commandQueue_.tail.store((tail + 1u) % kCommandQueueCapacity, std::memory_order_release);
	return true;
}

void PatchCableBridge::clearPendingCommandsOnConsumer() noexcept {
	ModCommand discard;
	while (popCommand(discard)) {
	}
}

void PatchCableBridge::publishSnapshot(const ParamManagerForTimeline& pm, uint64_t presetGen,
                                         uint64_t appliedCommandSeq, bool hasLocalEdits) noexcept {
	PatchCableSnapshot snap;
	snap.presetGen = presetGen;
	snap.appliedCommandSeq = appliedCommandSeq;
	snap.hasLocalEdits = hasLocalEdits;

	auto& mutablePm = const_cast<ParamManagerForTimeline&>(pm);
	auto* pcs = mutablePm.getPatchCableSetAllowJibberish();
	if (pcs != nullptr) {
		const uint8_t count = std::min<uint8_t>(pcs->numPatchCables, static_cast<uint8_t>(kMaxNumPatchCables));
		const uint8_t usableCount = std::min<uint8_t>(pcs->numUsablePatchCables, count);
		snap.numCables = count;
		snap.numUsable = usableCount;
		for (uint8_t i = 0; i < count; ++i) {
			const PatchCable& c = pcs->patchCables[i];
			PatchCableEntry& dst = snap.cables[i];
			dst.source = c.from;
			dst.destinationDescriptor = c.destinationParamDescriptor.data;
			dst.polarity = c.polarity;
			dst.amountQ31 = c.param.currentValue;
			dst.usable = (i < usableCount);
		}
	}

	publishRawSnapshot(snap);
}

void PatchCableBridge::publishRawSnapshot(const PatchCableSnapshot& snap) noexcept {
	snapshots_[writerSlot_] = snap;
	writerSlot_ = readySlot_.exchange(writerSlot_, std::memory_order_acq_rel);
	hasNewSnapshot_.store(true, std::memory_order_release);
}

PatchCableSnapshot PatchCableBridge::readSnapshot() const {
	std::lock_guard<std::mutex> lock(readerMutex_);
	if (hasNewSnapshot_.exchange(false, std::memory_order_acq_rel)) {
		readerSlot_ = readySlot_.exchange(readerSlot_, std::memory_order_acq_rel);
	}
	return snapshots_[readerSlot_];
}

bool PatchCableBridge::canSourcePatchToDescriptor(Sound& sound, ParamManagerForTimeline& pm, PatchSource source,
                                                  ParamDescriptor dest) noexcept {
	return isDestinationModAllowed(sound, pm, source, dest);
}

bool PatchCableBridge::retireCableNodesIfNonNull(PatchCable& cable) noexcept {
	if (cable.param.nodes.get() == nullptr) {
		return true;
	}
	const std::size_t head = retiredRing_.head.load(std::memory_order_relaxed);
	const std::size_t nextHead = (head + 1u) % kRetiredRingCapacity;
	if (nextHead == retiredRing_.tail.load(std::memory_order_acquire)) {
		// Ring is full: cannot safely free on RT; caller should keep cable or reject.
		return false;
	}
	cable.param.nodes.swapStateWith(&retiredRing_.buffer[head]);
	retiredRing_.head.store(nextHead, std::memory_order_release);
	return true;
}

bool PatchCableBridge::deleteCableSafe(Sound& sound, ParamManagerForTimeline& pm, Song& song, uint8_t cableIndex,
                                       bool runSetupPatching) noexcept {
	auto* pcs = pm.getPatchCableSetAllowJibberish();
	if (pcs == nullptr || cableIndex >= pcs->numPatchCables) {
		return false;
	}

	PatchCable& target = pcs->patchCables[cableIndex];
	const bool isPrimary = target.destinationParamDescriptor.isJustAParam();
	ParamDescriptor depthTargetDesc = target.destinationParamDescriptor;
	if (isPrimary) {
		depthTargetDesc.addSource(target.from);
	}

	// Pre-check that retiredRing_ has capacity for the primary cable's nodes plus all orphaned depth cables' nodes
	// before mutating or retiring anything, so partial cascade deletes cannot occur.
	std::size_t neededSlots = (target.param.nodes.get() != nullptr) ? 1u : 0u;
	if (isPrimary) {
		for (int32_t d = 0; d < static_cast<int32_t>(pcs->numPatchCables); ++d) {
			if (d != cableIndex && pcs->patchCables[d].destinationParamDescriptor == depthTargetDesc
			    && pcs->patchCables[d].param.nodes.get() != nullptr) {
				++neededSlots;
			}
		}
	}
	if (neededSlots > (kRetiredRingCapacity - 1u - retiredNodeCountApprox())) {
		return false;
	}

	// Detach automation nodes before PatchCableSet::deletePatchCable() calls deleteAutomationBasicForSetup()
	if (!retireCableNodesIfNonNull(pcs->patchCables[cableIndex])) {
		return false;
	}

	ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
	auto* msPatch = ms->addParamCollectionAndId(pcs, pm.getPatchCableSetSummary(), 0);
	pcs->deletePatchCable(msPatch, cableIndex);

	// Cascade-delete any orphaned 2nd-order depth cables targeting the deleted primary cable.
	// Note: deletePatchCable() calls setupPatching() which shuffles patchCables[], so rescan from 0 after each deletion.
	if (isPrimary) {
		bool deletedAnyDepth = true;
		while (deletedAnyDepth) {
			deletedAnyDepth = false;
			for (uint8_t d = 0; d < pcs->numPatchCables; ++d) {
				if (pcs->patchCables[d].destinationParamDescriptor == depthTargetDesc) {
					(void)retireCableNodesIfNonNull(pcs->patchCables[d]);
					pcs->deletePatchCable(msPatch, d);
					deletedAnyDepth = true;
					break;
				}
			}
		}
	}

	if (runSetupPatching) {
		pcs->setupPatching(msPatch);
		sound.patcher.performInitialPatching(sound, pm);
		sound.reassessRenderSkippingStatus(ms->addSoundFlags());
	}
	return true;
}

bool PatchCableBridge::applyCommandToEngine(const ModCommand& cmd, Sound& sound, ParamManagerForTimeline& pm,
                                            Song& song, bool runSetupPatching, bool& outDidModifyEngine) noexcept {
	outDidModifyEngine = false;
	auto* pcs = pm.getPatchCableSetAllowJibberish();
	if (pcs == nullptr) {
		return false;
	}

	ParamDescriptor destDesc(static_cast<int32_t>(cmd.destDescriptor));
	if (destDesc.isNull()) {
		return false;
	}

	ModelStackStorage msStorage;
	auto* ms = setupModelStackWithThreeMainThingsButNoNoteRow(msStorage.raw(), &song, &sound, nullptr, &pm);
	auto* msPatch = ms->addParamCollectionAndId(pcs, pm.getPatchCableSetSummary(), 0);

	switch (cmd.kind) {
	case ModCommand::Kind::UpsertCable: {
		if (cmd.amountQ31 == 0) {
			const uint8_t existing = pcs->getPatchCableIndex(cmd.from, destDesc, nullptr, false);
			if (existing != 255) {
				if (deleteCableSafe(sound, pm, song, existing, runSetupPatching)) {
					outDidModifyEngine = true;
					return true;
				}
				return false;
			}
			return false;
		}
		if (!isDestinationModAllowed(sound, pm, cmd.from, destDesc)) {
			return false;
		}
		uint8_t idx = pcs->getPatchCableIndex(cmd.from, destDesc, nullptr, false);
		if (idx == 255) {
			if (pcs->numPatchCables >= kMaxNumPatchCables) {
				return false;
			}
			idx = pcs->getPatchCableIndex(cmd.from, destDesc, nullptr, true);
			if (idx == 255) {
				return false;
			}
			// New slot from getPatchCableIndex already had initAmount(0) called; set target amount and polarity.
			pcs->patchCables[idx].param.setCurrentValueBasicForSetup(
			    std::clamp<int32_t>(cmd.amountQ31, -1073741824, 1073741824));
			if (cmd.setPolarity && PatchCable::hasPolarity(cmd.from)) {
				pcs->patchCables[idx].polarity = cmd.polarity;
			}
		}
		else {
			// Preserve existing automation nodes when updating depth, or just update currentValue!
			pcs->patchCables[idx].param.setCurrentValueBasicForSetup(
			    std::clamp<int32_t>(cmd.amountQ31, -1073741824, 1073741824));
			if (cmd.setPolarity && PatchCable::hasPolarity(cmd.from)) {
				pcs->patchCables[idx].polarity = cmd.polarity;
			}
		}
		outDidModifyEngine = true;
		if (runSetupPatching) {
			pcs->setupPatching(msPatch);
			sound.patcher.performInitialPatching(sound, pm);
			sound.reassessRenderSkippingStatus(ms->addSoundFlags());
		}
		return true;
	}
	case ModCommand::Kind::DeleteCable: {
		const uint8_t existing = pcs->getPatchCableIndex(cmd.from, destDesc, nullptr, false);
		if (existing == 255) {
			return false;
		}
		if (deleteCableSafe(sound, pm, song, existing, runSetupPatching)) {
			outDidModifyEngine = true;
			return true;
		}
		return false;
	}
	case ModCommand::Kind::ClearAllForDestination: {
		bool removedAny = false;
		for (int32_t iter = 0; iter < kMaxNumPatchCables; ++iter) {
			uint8_t matchIdx = 255;
			for (uint8_t i = 0; i < pcs->numPatchCables; ++i) {
				if (pcs->patchCables[i].destinationParamDescriptor == destDesc) {
					matchIdx = i;
					break;
				}
			}
			if (matchIdx == 255) {
				break;
			}
			if (!deleteCableSafe(sound, pm, song, matchIdx, false)) {
				break;
			}
			removedAny = true;
		}
		if (removedAny) {
			outDidModifyEngine = true;
			if (runSetupPatching) {
				pcs->setupPatching(msPatch);
				sound.patcher.performInitialPatching(sound, pm);
				sound.reassessRenderSkippingStatus(ms->addSoundFlags());
			}
		}
		return removedAny;
	}
	}
	return false;
}

void PatchCableBridge::applyCommandToSnapshot(const ModCommand& cmd, PatchCableSnapshot& snap) noexcept {
	ParamDescriptor destDesc(static_cast<int32_t>(cmd.destDescriptor));
	if (destDesc.isNull()) {
		return;
	}

	auto removeAt = [&snap](uint8_t idx) {
		if (idx >= snap.numCables) {
			return;
		}
		const PatchCableEntry removed = snap.cables[idx];
		for (uint8_t j = idx; j + 1 < snap.numCables; ++j) {
			snap.cables[j] = snap.cables[j + 1];
		}
		snap.numCables--;
		snap.cables[snap.numCables] = PatchCableEntry{};
		if (snap.numUsable > snap.numCables) {
			snap.numUsable = snap.numCables;
		}

		ParamDescriptor removedDesc(static_cast<int32_t>(removed.destinationDescriptor));
		if (removedDesc.isJustAParam()) {
			removedDesc.addSource(removed.source);
			for (int32_t d = static_cast<int32_t>(snap.numCables) - 1; d >= 0; --d) {
				if (snap.cables[d].destinationDescriptor == removedDesc.data) {
					for (uint8_t j = static_cast<uint8_t>(d); j + 1 < snap.numCables; ++j) {
						snap.cables[j] = snap.cables[j + 1];
					}
					snap.numCables--;
					snap.cables[snap.numCables] = PatchCableEntry{};
				}
			}
		}
	};

	switch (cmd.kind) {
	case ModCommand::Kind::UpsertCable: {
		const int32_t clampedAmt = std::clamp<int32_t>(cmd.amountQ31, -1073741824, 1073741824);
		for (uint8_t i = 0; i < snap.numCables; ++i) {
			if (snap.cables[i].source == cmd.from && snap.cables[i].destinationDescriptor == cmd.destDescriptor) {
				if (clampedAmt == 0) {
					removeAt(i);
				}
				else {
					snap.cables[i].amountQ31 = clampedAmt;
					if (cmd.setPolarity && PatchCable::hasPolarity(cmd.from)) {
						snap.cables[i].polarity = cmd.polarity;
					}
				}
				snap.hasLocalEdits = true;
				snap.appliedCommandSeq = std::max(snap.appliedCommandSeq, cmd.seq);
				return;
			}
		}
		if (clampedAmt != 0 && snap.numCables < kMaxNumPatchCables) {
			PatchCableEntry& entry = snap.cables[snap.numCables++];
			entry.source = cmd.from;
			entry.destinationDescriptor = cmd.destDescriptor;
			entry.amountQ31 = clampedAmt;
			entry.polarity = (cmd.setPolarity && PatchCable::hasPolarity(cmd.from))
			                     ? cmd.polarity
			                     : PatchCable::getDefaultPolarity(cmd.from);
			entry.usable = true;
			snap.hasLocalEdits = true;
			snap.appliedCommandSeq = std::max(snap.appliedCommandSeq, cmd.seq);
		}
		break;
	}
	case ModCommand::Kind::DeleteCable: {
		for (uint8_t i = 0; i < snap.numCables; ++i) {
			if (snap.cables[i].source == cmd.from && snap.cables[i].destinationDescriptor == cmd.destDescriptor) {
				removeAt(i);
				snap.hasLocalEdits = true;
				snap.appliedCommandSeq = std::max(snap.appliedCommandSeq, cmd.seq);
				return;
			}
		}
		break;
	}
	case ModCommand::Kind::ClearAllForDestination: {
		bool removedAny = false;
		for (int32_t i = static_cast<int32_t>(snap.numCables) - 1; i >= 0; --i) {
			if (i >= static_cast<int32_t>(snap.numCables)) {
				continue;
			}
			if (snap.cables[i].destinationDescriptor == cmd.destDescriptor) {
				removeAt(static_cast<uint8_t>(i));
				removedAny = true;
			}
		}
		if (removedAny) {
			snap.hasLocalEdits = true;
		}
		snap.appliedCommandSeq = std::max(snap.appliedCommandSeq, cmd.seq);
		break;
	}
	}
}

void PatchCableBridge::drainRetiredNodes() noexcept {
	std::size_t tail = retiredRing_.tail.load(std::memory_order_relaxed);
	const std::size_t head = retiredRing_.head.load(std::memory_order_acquire);
	while (tail != head) {
		retiredRing_.buffer[tail].empty();
		tail = (tail + 1u) % kRetiredRingCapacity;
		retiredRing_.tail.store(tail, std::memory_order_release);
	}
}

std::size_t PatchCableBridge::retiredNodeCountApprox() const noexcept {
	const std::size_t head = retiredRing_.head.load(std::memory_order_acquire);
	const std::size_t tail = retiredRing_.tail.load(std::memory_order_acquire);
	return (head >= tail) ? (head - tail) : (kRetiredRingCapacity - tail + head);
}

} // namespace deluge::vst
