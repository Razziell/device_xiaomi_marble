/*
 * Copyright (C) 2018, 2020 The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Device-owned replacement for the Lineage/Pixel Power/InteractionHandler policy.
 * ADPF is intentionally unsupported. Provenance is recorded in the external
 * EVOX_AI/marble-power-hal.md project guide.
 */
#pragma once
#include "GoodixPolicy.h"
#include "RequestedModes.h"

#include <chrono>
#include <condition_variable>
#include <map>
#include <thread>
#include <cstdint>
#include <mutex>
#include <optional>
#include <set>
#include <string>

namespace marble::power {

// The adapter owns no HAL state; unit tests replace it without touching sysfs.
class HintBackend {
  public:
    virtual ~HintBackend() = default;
    virtual bool supports(const std::string& hint) const = 0;
    virtual bool start(const std::string& hint) = 0;
    virtual bool startFor(const std::string& hint, std::chrono::milliseconds duration) = 0;
    virtual bool end(const std::string& hint) = 0;
};

struct InteractionConfig {
    int64_t minMs = 300;
    int64_t maxMs = 1500;
    int64_t offsetMs = 0;
    // Both extras are off unless the product enables them.
    // INTERACTION vote started by a real screen-off -> screen-on transition.
    int64_t wakeBoostMs = 0;
    // Advertise Boost::DISPLAY_UPDATE_IMMINENT. Clients cache the answer, so
    // this is fixed for the lifetime of the service.
    bool displayUpdateBoost = false;
    // Boost only a display update that follows this long without any request
    // (see DisplayUpdatePolicy.h); 0 boosts every request.
    int64_t displayUpdateQuietMs = 1200;
};

// SurfaceFlinger sends DISPLAY_UPDATE_IMMINENT on the first update after 80ms
// without one. The vote only has to cover that first frame.
inline constexpr auto kDisplayUpdateBoost = std::chrono::milliseconds(100);
inline constexpr const char* kDisplayUpdateHint = "DISPLAY_UPDATE_IMMINENT";

class HintController {
  public:
    explicit HintController(HintBackend& backend, InteractionConfig config = {},
                            RequestedModeStore* modeStore = nullptr);
    ~HintController();

    // Private vendor session API, serialized with standard modes and boosts.
    uint64_t openPerfOwner();
    void closePerfOwner(uint64_t owner);
    int acquirePerf(uint64_t owner, int handle, int durationMs, const std::string& profile);
    int acquireGoodix(uint64_t owner, int handle, int durationMs, GoodixAccess access);
    int releasePerf(uint64_t owner, int handle);
    bool supportsMode(const std::string& name) const;
    bool supportsBoost(const std::string& name) const;
    // Startup only, before exposing Binder: restore the complete requested set
    // before reconciliation, without transient hints or off-epoch admission.
    bool restoreModes();
    bool setMode(const std::string& name, bool enabled);
    bool setBoost(const std::string& name, int32_t durationMs);
    std::string dump() const;

    // Negative input is cancellation, never clamped into a positive boost.
    static int64_t interactionDurationMs(int32_t durationMs, InteractionConfig config);

  private:
    bool saveModesLocked();
    bool reconcileLocked();
    void noteModeFailureLocked(bool reconciled);
    void startTimerLocked();
    bool boostsBlockedLocked() const;
    bool saverLocked() const;
    bool setDisplayUpdateBoostLocked(int32_t durationMs);
    void startWakeBoostLocked();
    void startRenderingVoteLocked();
    void cancelRenderingVoteLocked();
    bool wantedLocked(const std::string& name) const;
    bool reconcilePerfLocked();
    void expirePerfLocked();
    void runPerfTimer();
    bool clearPerfLocked();
    int acquirePerfLocked(uint64_t owner, int handle, int durationMs,
                          const std::string& profile, bool allowScreenOff = false);

    HintBackend& mBackend;
    const InteractionConfig mConfig;
    RequestedModeStore* const mModeStore;
    std::string mSavedModes;
    uint64_t mModeSaveFailures = 0;
    uint64_t mModeReconcileFailures = 0;
    unsigned mModeRetryPending = 0;
    unsigned mSaveRetryPending = 0;
    std::set<std::string> mPendingEnds;
    bool mPerfCancelPending = false;
    mutable std::mutex mMutex;
    std::set<std::string> mRequested;
    std::set<std::string> mApplied;
    bool mInteractiveKnown = false;
    std::chrono::steady_clock::time_point mInteractionDeadline{};
    // Separate from mInteractionDeadline, which also includes wake boosts.
    std::optional<std::chrono::steady_clock::time_point> mRenderingInput;
    bool mRenderingMayBeActive = false;
    uint64_t mRenderingEnqueued = 0;
    uint64_t mRenderingFailures = 0;
    uint64_t mInteractionEnqueued = 0;
    uint64_t mInteractionCoalesced = 0;
    uint64_t mWakeBoosts = 0;
    uint64_t mDisplayUpdateEnqueued = 0;
    uint64_t mDisplayUpdateQuietSkipped = 0;
    uint64_t mDisplayUpdateSkipped = 0;
    // Last request of any outcome, not the last boost.
    std::optional<std::chrono::steady_clock::time_point> mDisplayUpdateRequest;
    // A finite hint (see kTransientHints) may hold a vote not cancelled yet.
    // Initially true: the first blocking mode call after startup cancels.
    bool mTransientMayBeActive = true;

    struct PerfLock {
        uint64_t owner;
        std::string profile;
        std::chrono::steady_clock::time_point deadline;
    };
    struct PerfOwner {
        std::chrono::steady_clock::time_point window{};
        unsigned requests = 0;
    };
    std::map<uint64_t, PerfOwner> mPerfOwners;
    std::map<int, PerfLock> mPerfLocks;
    std::map<std::string, std::chrono::steady_clock::time_point> mPerfApplied;
    uint64_t mNextPerfOwner = 1;
    int64_t mNextPerfHandle = 1; // Never reuse handles within one service lifetime.
    std::condition_variable mPerfCv;
    std::thread mPerfThread;
    bool mPerfStop = false;
    uint64_t mPerfAccepted = 0;
    uint64_t mPerfRejected = 0;
    // Global across owners, reset only on a real transition into known screen-off.
    // Consumed before backend enqueue; failed/partial writes do not refund it.
    bool mGoodixScreenOffUsed = true;
    // Keys are fixed internal reason names, never caller-supplied strings.
    std::map<std::string, uint64_t> mGoodixStats;
};

}  // namespace marble::power
