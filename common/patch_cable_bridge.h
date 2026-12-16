#pragma once

#include "definitions_cxx.hpp"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_node_vector.h"
#include "modulation/patch/patch_cable.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

class ParamManagerForTimeline;
class Song;
class Sound;

namespace deluge::vst {

struct PatchCableEntry {
	PatchSource source{PatchSource::NONE};
	uint32_t destinationDescriptor{0};
	Polarity polarity{Polarity::BIPOLAR};
	int32_t amountQ31{0};
	bool usable{false};
};

struct PatchCableSnapshot {
	std::array<PatchCableEntry, kMaxNumPatchCables> cables{};
	uint8_t numCables{0};
	uint8_t numUsable{0};
	uint64_t presetGen{0};
	uint64_t appliedCommandSeq{0};
	bool hasLocalEdits{false};
};

struct ModCommand {
	enum class Kind : uint8_t {
		UpsertCable,
		DeleteCable,
		ClearAllForDestination,
	};

	Kind kind{Kind::UpsertCable};
	uint64_t presetGen{0};
	uint64_t seq{0};
	PatchSource from{PatchSource::NONE};
	uint32_t destDescriptor{0};
	int32_t amountQ31{0};
	Polarity polarity{Polarity::BIPOLAR};
	bool setPolarity{false};
};

/// Lock-free audio <-> UI/host bridge for Deluge `PatchCableSet`:
/// - Wait-free 3-slot triple-buffer published on the audio thread (or offline under `nonRtStateMutex_`).
/// - Non-RT `readSnapshot()` serialized by `readerMutex_` so UI timer & host `getStateInformation()` are 100% TSan-safe.
/// - 64-slot SPSC `ModCommandQueue` (non-RT producer -> RT audio consumer) with `presetGen` stale-command rejection.
/// - 128-slot lock-free retired `LazyParamNodeVector` ring buffer so RT deletions/inits never free heap memory on RT.
class PatchCableBridge {
public:
	static constexpr std::size_t kCommandQueueCapacity = 64;
	static constexpr std::size_t kRetiredRingCapacity = 128;

	PatchCableBridge() = default;
	~PatchCableBridge();

	PatchCableBridge(const PatchCableBridge&) = delete;
	PatchCableBridge& operator=(const PatchCableBridge&) = delete;

	/// Enqueues a modulation command (non-RT producer; caller must serialize concurrent non-RT producers).
	[[nodiscard]] bool pushCommand(const ModCommand& cmd) noexcept;

	/// Pops the next queued modulation command on the audio consumer thread.
	[[nodiscard]] bool popCommand(ModCommand& out) noexcept;

	/// Discards any unconsumed commands in the SPSC queue (audio thread or offline while audio is idle).
	void clearPendingCommandsOnConsumer() noexcept;

	/// Captures `PatchCableSet` state and publishes it wait-free into the triple-buffer.
	/// Callable on the audio thread or offline when audio is not active.
	void publishSnapshot(const ParamManagerForTimeline& pm, uint64_t presetGen, uint64_t appliedCommandSeq,
	                     bool hasLocalEdits) noexcept;

	/// Publishes an already-constructed snapshot wait-free into the triple-buffer.
	void publishRawSnapshot(const PatchCableSnapshot& snap) noexcept;

	/// Reads the latest snapshot safely from any non-RT thread (UI timer, host worker, tests).
	[[nodiscard]] PatchCableSnapshot readSnapshot() const;

	/// Validates whether `source` may patch to `dest` on `sound` / `pm`.
	/// Checks `Sound::maySourcePatchToParam != DISALLOWED` and, for 2nd-order depth cables, verifies target cable existence.
	[[nodiscard]] static bool canSourcePatchToDescriptor(Sound& sound, ParamManagerForTimeline& pm, PatchSource source,
	                                                     ParamDescriptor dest) noexcept;

	/// Applies a single `ModCommand` onto `sound` / `pm` / `song` on the RT audio thread (or offline),
	/// detaching any non-null `LazyParamNodeVector` into `retiredRing_` instead of freeing on RT.
	/// Sets `outDidModifyEngine` true if `PatchCableSet` changed and needs `setupPatching()` + initial patching.
	bool applyCommandToEngine(const ModCommand& cmd, Sound& sound, ParamManagerForTimeline& pm, Song& song,
	                          bool runSetupPatching, bool& outDidModifyEngine) noexcept;

	/// Applies `cmd` onto a non-RT `PatchCableSnapshot` copy (used to replay unconsumed shadow commands on save/export).
	static void applyCommandToSnapshot(const ModCommand& cmd, PatchCableSnapshot& snap) noexcept;

	/// Frees any retired `LazyParamNodeVector` nodes on a non-RT thread.
	void drainRetiredNodes() noexcept;

	[[nodiscard]] std::size_t retiredNodeCountApprox() const noexcept;

private:
	bool retireCableNodesIfNonNull(PatchCable& cable) noexcept;
	bool deleteCableSafe(Sound& sound, ParamManagerForTimeline& pm, Song& song, uint8_t cableIndex,
	                     bool runSetupPatching) noexcept;

	// Triple-buffer slots (wait-free single writer, mutex-serialized non-RT readers)
	std::array<PatchCableSnapshot, 3> snapshots_{};
	mutable std::atomic<uint8_t> readySlot_{0};
	mutable std::atomic<bool> hasNewSnapshot_{false};
	uint8_t writerSlot_{1};
	mutable uint8_t readerSlot_{2};
	mutable std::mutex readerMutex_;

	// Lock-free SPSC command ring (64-slot Lamport ring, 63 usable slots)
	struct CommandRing {
		std::array<ModCommand, kCommandQueueCapacity> buffer{};
		std::atomic<std::size_t> head{0}; // producer writes
		std::atomic<std::size_t> tail{0}; // consumer reads
	} commandQueue_;

	// Lock-free SPSC retired LazyParamNodeVector ring (RT audio producer -> non-RT drain consumer)
	struct RetiredRing {
		std::array<LazyParamNodeVector, kRetiredRingCapacity> buffer{};
		std::atomic<std::size_t> head{0}; // RT producer writes
		std::atomic<std::size_t> tail{0}; // non-RT consumer frees
	} retiredRing_;
};

} // namespace deluge::vst
