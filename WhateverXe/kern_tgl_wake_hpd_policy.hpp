// Opt-in ADL-S/TGL Doze/Wake transient HPD filter & DP-wake settle policy (-wex-tgl-wake-hpd-filter).
// Fixes multi-flash display reconfiguration on every wake caused by:
// 1) HDMI sink standby HPD pulse (~295 ms low->high ~2.6s after entering Doze)
//    triggering AGDP Event:Remove/Insert while in Doze and causing CoreDisplay
//    to issue SetFbStatusOnNextProbe(fb=1, 0->1) after wake.
// 2) Active DP-to-VGA bridge chip wake reset (~151 ms HPD low + 13x AUX timeout
//    during FB1 Doze->Wake), which both fires spurious HPD Remove/Insert and
//    causes the first Complete modeset to run before DP link training can succeed.
// Safety:
// - Never blocks the interrupt workloop (invokeHotplugHandler returns in 0 ms).
// - Only sleeps (bounded <= 350 ms, in 10 ms steps) on the framebuffer power thread
//   inside setDPPowerState(D0) when the first D0 write actually fails or HPD is low.
// - On Wake completion, if an HPD event was suppressed during Doze/Wake and HPD
//   is STILL low (genuine unplug while asleep), replays native invokeHotplugHandler.
// - Outside Doze and the 250 ms post-wake tail, 100% native passthrough.
#ifndef kern_tgl_wake_hpd_policy_hpp
#define kern_tgl_wake_hpd_policy_hpp

#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace TGLWakeHPDPolicy {

static constexpr const char *SetFBPowerStateSymbol =
	"__ZN21AppleIntelFramebuffer24setFramebufferPowerStateEj";
static constexpr const char *InvokeHotplugSymbol =
	"__ZN31AppleIntelFramebufferController20invokeHotplugHandlerEjN14AppleIntelPort8PortModeE";
static constexpr const char *IsHPDLowSymbol =
	"__ZN14AppleIntelPort8isHPDLowEv";

static constexpr size_t SetFBPowerStateAddr = 0x24DE8;
static constexpr size_t InvokeHotplugAddr   = 0x748D4;
static constexpr size_t IsHPDLowAddr        = 0x1B368;
static constexpr size_t MinFBImageSize      = 0x74EC0;

static constexpr uint8_t SetFBPowerStatePrologue[20] {
	0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50,
	0x41, 0x89, 0xF6, 0x49, 0x89, 0xFF, 0x48, 0xFF, 0x05, 0xF1
};

static constexpr uint8_t InvokeHotplugPrologue[24] {
	0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
	0x53, 0x48, 0x83, 0xEC, 0x28, 0x89, 0xD3, 0x41, 0x89, 0xF4, 0x49, 0x89
};

static constexpr uint8_t IsHPDLowPrologue[16] {
	0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56,
	0x53, 0x48, 0x83, 0xEC, 0x18, 0x48, 0xFF, 0x05
};

inline bool matchesFramebuffer(const uint8_t *image, size_t size,
                               size_t powerOff, size_t hotplugOff, size_t hpdLowOff) {
	if (!image || size < MinFBImageSize) return false;
	if (powerOff != SetFBPowerStateAddr || hotplugOff != InvokeHotplugAddr || hpdLowOff != IsHPDLowAddr) return false;
	if (memcmp(image + SetFBPowerStateAddr, SetFBPowerStatePrologue, sizeof(SetFBPowerStatePrologue)) != 0) return false;
	if (memcmp(image + InvokeHotplugAddr, InvokeHotplugPrologue, sizeof(InvokeHotplugPrologue)) != 0) return false;
	if (memcmp(image + IsHPDLowAddr, IsHPDLowPrologue, sizeof(IsHPDLowPrologue)) != 0) return false;
	return true;
}

static constexpr uint32_t MaxDDIs             = 9U;
static constexpr uint32_t PowerSleep          = 0U;
static constexpr uint32_t PowerDoze           = 1U;
static constexpr uint32_t PowerWake           = 2U;
static constexpr uint64_t WakeWindowDuringNs  = 800000000ULL;
static constexpr uint64_t WakeWindowTailNs    = 250000000ULL;
static constexpr uint32_t DPWakePollStepMs    = 10U;
static constexpr uint32_t DPWakeMaxWaitMs     = 350U;
static constexpr uint32_t DPWakeSettleMs      = 10U;
static constexpr uint32_t DPWakeRetryGapMs    = 30U;

static constexpr uint32_t LiveSchemaVersion   = 1U;
static constexpr size_t   LiveWords           = 20U;

enum class TransitionAction : uint32_t {
	None = 0,
	EnteredDoze = 1,
	WakingFromDoze = 2,
	ClearedForSleep = 3
};

struct State {
	uint32_t dozeMask {};
	uint32_t suppressedMask {};
	uint32_t savedMode[MaxDDIs] {};
	uintptr_t wakingThread[MaxDDIs] {};
	uint64_t wakeWindowUntilNs[MaxDDIs] {};

	// Read-only telemetry counters
	uint32_t dozeEnteredCount {};
	uint32_t wakeStartedCount {};
	uint32_t dozeSuppressedCount {};
	uint32_t wakeSuppressedCount {};
	uint32_t passthroughCount {};
	uint32_t replayedUnplugCount {};
	uint32_t dpWakeWaitHits {};
	uint32_t dpWakeHpdRecovered {};
	uint32_t dpWakeRetrySuccess {};
	uint32_t dpWakeRetryFail {};
	uint32_t dpWakeWaitMaxMs {};
	uint32_t lastSuppressedDDI {0xFFFFFFFFU};
	uint32_t lastWakeDDI {0xFFFFFFFFU};
	uint32_t lastDPWakeWaitMs {};
	uint32_t lastDPWakeResult {};
};

inline void updateMaxAtomic(uint32_t &slot, uint32_t value) {
	uint32_t cur = __atomic_load_n(&slot, __ATOMIC_RELAXED);
	while (value > cur &&
	       !__atomic_compare_exchange_n(&slot, &cur, value, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
	}
}

inline TransitionAction onEnterPowerTransition(State &st, uint32_t ddi,
                                               uint32_t prevState, uint32_t newState,
                                               bool connected, uintptr_t threadId, uint64_t nowNs) {
	if (ddi >= MaxDDIs) return TransitionAction::None;
	const uint32_t bit = 1U << ddi;

	if (newState == PowerSleep) {
		__atomic_fetch_and(&st.dozeMask, ~bit, __ATOMIC_RELEASE);
		__atomic_fetch_and(&st.suppressedMask, ~bit, __ATOMIC_RELEASE);
		__atomic_store_n(&st.wakingThread[ddi], 0, __ATOMIC_RELEASE);
		__atomic_store_n(&st.wakeWindowUntilNs[ddi], 0, __ATOMIC_RELEASE);
		return TransitionAction::ClearedForSleep;
	}

	if (prevState == PowerWake && newState == PowerDoze) {
		if (!connected) return TransitionAction::None;
		__atomic_fetch_and(&st.suppressedMask, ~bit, __ATOMIC_RELEASE);
		__atomic_store_n(&st.wakingThread[ddi], 0, __ATOMIC_RELEASE);
		__atomic_store_n(&st.wakeWindowUntilNs[ddi], 0, __ATOMIC_RELEASE);
		__atomic_fetch_or(&st.dozeMask, bit, __ATOMIC_RELEASE);
		__atomic_fetch_add(&st.dozeEnteredCount, 1U, __ATOMIC_RELAXED);
		return TransitionAction::EnteredDoze;
	}

	if (prevState == PowerDoze && newState == PowerWake) {
		__atomic_store_n(&st.wakeWindowUntilNs[ddi], nowNs + WakeWindowDuringNs, __ATOMIC_RELEASE);
		__atomic_store_n(&st.wakingThread[ddi], threadId, __ATOMIC_RELEASE);
		__atomic_store_n(&st.lastWakeDDI, ddi, __ATOMIC_RELAXED);
		__atomic_fetch_add(&st.wakeStartedCount, 1U, __ATOMIC_RELAXED);
		return TransitionAction::WakingFromDoze;
	}

	return TransitionAction::None;
}

inline bool shouldSuppressHotplug(State &st, uint32_t ddi, uint32_t mode, uint64_t nowNs) {
	if (ddi >= MaxDDIs) return false;
	const uint32_t bit = 1U << ddi;

	const bool inDoze = (__atomic_load_n(&st.dozeMask, __ATOMIC_ACQUIRE) & bit) != 0U;
	const bool inWake = __atomic_load_n(&st.wakingThread[ddi], __ATOMIC_ACQUIRE) != 0U ||
	                    nowNs < __atomic_load_n(&st.wakeWindowUntilNs[ddi], __ATOMIC_ACQUIRE);

	if (inWake) {
		__atomic_store_n(&st.savedMode[ddi], mode, __ATOMIC_RELAXED);
		__atomic_fetch_or(&st.suppressedMask, bit, __ATOMIC_RELEASE);
		__atomic_store_n(&st.lastSuppressedDDI, ddi, __ATOMIC_RELAXED);
		__atomic_fetch_add(&st.wakeSuppressedCount, 1U, __ATOMIC_RELAXED);
		return true;
	}
	if (inDoze) {
		__atomic_store_n(&st.savedMode[ddi], mode, __ATOMIC_RELAXED);
		__atomic_fetch_or(&st.suppressedMask, bit, __ATOMIC_RELEASE);
		__atomic_store_n(&st.lastSuppressedDDI, ddi, __ATOMIC_RELAXED);
		__atomic_fetch_add(&st.dozeSuppressedCount, 1U, __ATOMIC_RELAXED);
		return true;
	}

	__atomic_fetch_add(&st.passthroughCount, 1U, __ATOMIC_RELAXED);
	return false;
}

inline bool isDPWakeWaitingThread(const State &st, uint32_t ddi, uintptr_t threadId) {
	if (ddi >= MaxDDIs || threadId == 0) return false;
	return __atomic_load_n(&st.wakingThread[ddi], __ATOMIC_ACQUIRE) == threadId;
}

inline bool onExitWakeTransition(State &st, uint32_t ddi, bool hpdLowNow, uint64_t nowNs, uint32_t &replayModeOut) {
	if (ddi >= MaxDDIs) return false;
	const uint32_t bit = 1U << ddi;

	__atomic_fetch_and(&st.dozeMask, ~bit, __ATOMIC_RELEASE);
	__atomic_store_n(&st.wakingThread[ddi], 0, __ATOMIC_RELEASE);
	const bool wasSuppressed = (__atomic_fetch_and(&st.suppressedMask, ~bit, __ATOMIC_ACQ_REL) & bit) != 0U;

	if (wasSuppressed && hpdLowNow) {
		__atomic_store_n(&st.wakeWindowUntilNs[ddi], 0, __ATOMIC_RELEASE);
		replayModeOut = __atomic_load_n(&st.savedMode[ddi], __ATOMIC_RELAXED);
		__atomic_fetch_add(&st.replayedUnplugCount, 1U, __ATOMIC_RELAXED);
		return true;
	}

	__atomic_store_n(&st.wakeWindowUntilNs[ddi], nowNs + WakeWindowTailNs, __ATOMIC_RELEASE);
	return false;
}

template <typename IsLowFn, typename RetryD0Fn, typename SleepMsFn>
inline uint32_t waitAndRetryDPWake(State &st, uint32_t initialResult,
                                   IsLowFn isHpdLow, RetryD0Fn retryD0, SleepMsFn sleepMs) {
	const bool initialLow = isHpdLow();
	if (initialResult == 0U && !initialLow) return 0U;

	__atomic_fetch_add(&st.dpWakeWaitHits, 1U, __ATOMIC_RELAXED);
	uint32_t elapsedMs = 0U;
	uint32_t sinceLastRetryMs = 0U;
	bool sawLow = initialLow;
	bool recoveredHigh = false;
	uint32_t result = initialResult;

	while (elapsedMs < DPWakeMaxWaitMs) {
		if (isHpdLow()) {
			sawLow = true;
			sleepMs(DPWakePollStepMs);
			elapsedMs += DPWakePollStepMs;
			sinceLastRetryMs += DPWakePollStepMs;
			continue;
		}
		if (sawLow) {
			recoveredHigh = true;
			sleepMs(DPWakeSettleMs);
			elapsedMs += DPWakeSettleMs;
			result = retryD0();
			sinceLastRetryMs = 0U;
			if (result == 0U && !isHpdLow()) break;
			sawLow = isHpdLow();
			continue;
		}
		// HPD not yet low (may dip a few ms after first AUX timeout)
		if (sinceLastRetryMs >= DPWakeRetryGapMs) {
			result = retryD0();
			sinceLastRetryMs = 0U;
			if (result == 0U && !isHpdLow()) break;
			if (isHpdLow()) sawLow = true;
		} else {
			sleepMs(DPWakePollStepMs);
			elapsedMs += DPWakePollStepMs;
			sinceLastRetryMs += DPWakePollStepMs;
		}
	}

	if (recoveredHigh) __atomic_fetch_add(&st.dpWakeHpdRecovered, 1U, __ATOMIC_RELAXED);
	if (result == 0U) __atomic_fetch_add(&st.dpWakeRetrySuccess, 1U, __ATOMIC_RELAXED);
	else __atomic_fetch_add(&st.dpWakeRetryFail, 1U, __ATOMIC_RELAXED);
	updateMaxAtomic(st.dpWakeWaitMaxMs, elapsedMs);
	__atomic_store_n(&st.lastDPWakeWaitMs, elapsedMs, __ATOMIC_RELAXED);
	__atomic_store_n(&st.lastDPWakeResult, result, __ATOMIC_RELAXED);
	return result;
}

inline void snapshotLiveWords(const State &st, bool ready, bool dpHookReady, uint32_t out[LiveWords]) {
	out[0]  = LiveSchemaVersion;
	out[1]  = (ready ? 1U : 0U) | (dpHookReady ? 2U : 0U);
	out[2]  = __atomic_load_n(&st.dozeMask, __ATOMIC_ACQUIRE);
	out[3]  = __atomic_load_n(&st.suppressedMask, __ATOMIC_ACQUIRE);
	out[4]  = __atomic_load_n(&st.dozeEnteredCount, __ATOMIC_RELAXED);
	out[5]  = __atomic_load_n(&st.wakeStartedCount, __ATOMIC_RELAXED);
	out[6]  = __atomic_load_n(&st.dozeSuppressedCount, __ATOMIC_RELAXED);
	out[7]  = __atomic_load_n(&st.wakeSuppressedCount, __ATOMIC_RELAXED);
	out[8]  = __atomic_load_n(&st.passthroughCount, __ATOMIC_RELAXED);
	out[9]  = __atomic_load_n(&st.replayedUnplugCount, __ATOMIC_RELAXED);
	out[10] = __atomic_load_n(&st.dpWakeWaitHits, __ATOMIC_RELAXED);
	out[11] = __atomic_load_n(&st.dpWakeHpdRecovered, __ATOMIC_RELAXED);
	out[12] = __atomic_load_n(&st.dpWakeRetrySuccess, __ATOMIC_RELAXED);
	out[13] = __atomic_load_n(&st.dpWakeRetryFail, __ATOMIC_RELAXED);
	out[14] = __atomic_load_n(&st.dpWakeWaitMaxMs, __ATOMIC_RELAXED);
	out[15] = __atomic_load_n(&st.lastSuppressedDDI, __ATOMIC_RELAXED);
	out[16] = __atomic_load_n(&st.lastWakeDDI, __ATOMIC_RELAXED);
	out[17] = __atomic_load_n(&st.lastDPWakeWaitMs, __ATOMIC_RELAXED);
	out[18] = __atomic_load_n(&st.lastDPWakeResult, __ATOMIC_RELAXED);
	out[19] = 0U;
}

} // namespace TGLWakeHPDPolicy

#endif
