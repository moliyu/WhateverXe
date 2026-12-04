#include "kern_tgl_wake_hpd_policy.hpp"

#include <cassert>
#include <cstdio>
#include <vector>

using namespace TGLWakeHPDPolicy;

static void testBinaryMatcher() {
	std::vector<uint8_t> img(MinFBImageSize, 0x90);
	memcpy(img.data() + SetFBPowerStateAddr, SetFBPowerStatePrologue, sizeof(SetFBPowerStatePrologue));
	memcpy(img.data() + InvokeHotplugAddr, InvokeHotplugPrologue, sizeof(InvokeHotplugPrologue));
	memcpy(img.data() + IsHPDLowAddr, IsHPDLowPrologue, sizeof(IsHPDLowPrologue));

	assert(matchesFramebuffer(img.data(), img.size(), SetFBPowerStateAddr, InvokeHotplugAddr, IsHPDLowAddr));
	assert(!matchesFramebuffer(img.data(), MinFBImageSize - 1, SetFBPowerStateAddr, InvokeHotplugAddr, IsHPDLowAddr));
	assert(!matchesFramebuffer(img.data(), img.size(), SetFBPowerStateAddr + 1, InvokeHotplugAddr, IsHPDLowAddr));

	img[InvokeHotplugAddr + 10] ^= 0xFF;
	assert(!matchesFramebuffer(img.data(), img.size(), SetFBPowerStateAddr, InvokeHotplugAddr, IsHPDLowAddr));
}

static void testHDMIStandbyPulseAndWakePassthrough() {
	State st {};
	const uint64_t t0 = 10000000000ULL;

	// Awake normal hotplug passes through untouched
	assert(!shouldSuppressHotplug(st, 3, 3, t0));
	assert(st.passthroughCount == 1);

	// Enter Doze on connected HDMI ddi=3
	assert(onEnterPowerTransition(st, 3, PowerWake, PowerDoze, true, 0x100, t0) == TransitionAction::EnteredDoze);
	assert((st.dozeMask & (1U << 3)) != 0);

	// 2.63s later: 295ms standby HPD pulse (Remove then Insert) suppressed with 0ms block
	assert(shouldSuppressHotplug(st, 3, 3, t0 + 2630000000ULL));
	assert(shouldSuppressHotplug(st, 3, 3, t0 + 2925000000ULL));
	assert(st.dozeSuppressedCount == 2);
	assert((st.suppressedMask & (1U << 3)) != 0);

	// Wake from Doze -> monitor still connected (hpdLowNow == false) -> no replay!
	const uint64_t tWake = t0 + 10000000000ULL;
	assert(onEnterPowerTransition(st, 3, PowerDoze, PowerWake, true, 0x100, tWake) == TransitionAction::WakingFromDoze);
	uint32_t replayMode = 0xDEAD;
	assert(!onExitWakeTransition(st, 3, false, tWake + 120000000ULL, replayMode));
	assert(st.replayedUnplugCount == 0);
	assert(st.dozeMask == 0);
	assert(st.suppressedMask == 0);

	// Inside 250ms post-wake tail -> suppressed
	assert(shouldSuppressHotplug(st, 3, 3, tWake + 200000000ULL));
	// After 250ms tail expires -> normal passthrough restored
	assert(!shouldSuppressHotplug(st, 3, 3, tWake + 400000000ULL));
	assert(st.passthroughCount == 2);
}

static void testRealUnplugDuringDozeReplaysOnWake() {
	State st {};
	const uint64_t t0 = 20000000000ULL;
	assert(onEnterPowerTransition(st, 3, PowerWake, PowerDoze, true, 0x100, t0) == TransitionAction::EnteredDoze);
	assert(shouldSuppressHotplug(st, 3, 4, t0 + 5000000000ULL));

	// User unplugged HDMI while asleep: on Wake completion, hpdLowNow is STILL true -> must replay!
	assert(onEnterPowerTransition(st, 3, PowerDoze, PowerWake, true, 0x100, t0 + 9000000000ULL) == TransitionAction::WakingFromDoze);
	uint32_t replayMode = 0;
	assert(onExitWakeTransition(st, 3, true, t0 + 9100000000ULL, replayMode));
	assert(replayMode == 4);
	assert(st.replayedUnplugCount == 1);
	// Post-replay window cleared immediately so subsequent events pass through
	assert(!shouldSuppressHotplug(st, 3, 4, t0 + 9101000000ULL));
}

static void testDPWakeSettleWaitShortLongAndUnplug() {
	State st {};

	// 1. Short sleep: initial D0 succeeds and HPD high -> 0ms delay, 0 hits
	uint32_t slept = 0;
	uint32_t retries = 0;
	uint32_t r1 = waitAndRetryDPWake(
		st, 0U,
		[]() { return false; },
		[&]() { ++retries; return 0U; },
		[&](uint32_t ms) { slept += ms; }
	);
	assert(r1 == 0U && slept == 0 && retries == 0 && st.dpWakeWaitHits == 0);

	// 2. Long sleep (151ms DP-VGA HPD-low wake pulse): waits until HPD high, settles 10ms, retries D0 -> succeeds!
	uint32_t clockMs = 0;
	retries = 0;
	uint32_t r2 = waitAndRetryDPWake(
		st, 0xE00002BCU,
		[&]() { return clockMs < 150U; },
		[&]() { ++retries; return (clockMs >= 160U) ? 0U : 0xE00002BCU; },
		[&](uint32_t ms) { clockMs += ms; }
	);
	assert(r2 == 0U);
	assert(retries == 1);
	assert(clockMs == 160U);
	assert(st.dpWakeWaitHits == 1);
	assert(st.dpWakeHpdRecovered == 1);
	assert(st.dpWakeRetrySuccess == 1);
	assert(st.dpWakeWaitMaxMs == 160U);

	// 3. Real unplug during sleep: HPD stays low -> bounded exit at 350ms
	clockMs = 0;
	retries = 0;
	uint32_t r3 = waitAndRetryDPWake(
		st, 0xE00002BCU,
		[]() { return true; },
		[&]() { ++retries; return 0xE00002BCU; },
		[&](uint32_t ms) { clockMs += ms; }
	);
	assert(r3 == 0xE00002BCU);
	assert(clockMs == DPWakeMaxWaitMs);
	assert(retries == 0);
	assert(st.dpWakeRetryFail == 1);
	assert(st.dpWakeWaitMaxMs == DPWakeMaxWaitMs);

	// 4. Snapshot check
	uint32_t words[LiveWords] {};
	snapshotLiveWords(st, true, true, words);
	assert(words[0] == LiveSchemaVersion);
	assert(words[1] == 3U);
	assert(words[10] == 2U); // dpWakeWaitHits
	assert(words[12] == 1U); // dpWakeRetrySuccess
	assert(words[13] == 1U); // dpWakeRetryFail
	assert(words[14] == DPWakeMaxWaitMs);
}

static void testFullSleepClearsState() {
	State st {};
	const uint64_t t0 = 5000000000ULL;
	assert(onEnterPowerTransition(st, 0, PowerWake, PowerDoze, true, 0x100, t0) == TransitionAction::EnteredDoze);
	assert(onEnterPowerTransition(st, 0, PowerDoze, PowerSleep, true, 0x100, t0 + 1000) == TransitionAction::ClearedForSleep);
	assert(st.dozeMask == 0 && st.suppressedMask == 0);
	assert(!shouldSuppressHotplug(st, 0, 1, t0 + 2000));
}

int main() {
	testBinaryMatcher();
	testHDMIStandbyPulseAndWakePassthrough();
	testRealUnplugDuringDozeReplaysOnWake();
	testDPWakeSettleWaitShortLongAndUnplug();
	testFullSleepClearsState();
	std::printf("PASS tgl_wake_hpd_policy\n");
	return 0;
}
