// Opt-in ADL-S/TGL blit-routing & scheduler-push diagnostic policy.
// 1) -wex-tgl-prefer-3d-blit: steers ONLY auto-selected blits where both
//    blit2d_supported and blit3d_supported returned true away from BCS 2D Blit
//    (blt2d_source_copy / blt2d_fast_copy) onto native RCS 3D Blit (0x2bd28).
//    Overlapping self-copies, 2D-only formats (blit3d_supported == false), and
//    explicit 2D hints stay untouched on native BCS.
// 2) -wex-tgl-push-diag: wraps IGScheduler5::push via its vtable slot without
//    altering XE::installTGLSchedulerPush or XE::wrapTGLSchedulerPush, records
//    slow-path backpressure telemetry into TGLPushWaitLive (IORegistry), and
//    only when Decision::NoProgress is returning directly to submitToRing's
//    unconditional panic branch (0x43484) emits a diagnostic PANIC containing
//    the exact engine/stamp/queue/dependency snapshot.
#ifndef kern_tgl_blit_push_policy_hpp
#define kern_tgl_blit_push_policy_hpp

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "kern_tgl_push_wait.hpp"

namespace TGLBlitPushPolicy {

// --- 1. IntelAccelerator::submitBlit 2D->3D preference (-wex-tgl-prefer-3d-blit) ---
static constexpr const char *SubmitBlitSymbol =
	"__ZN16IntelAccelerator10submitBlitEP15blit3d_params_tRK8IGVectorI11rect_pair_t25IGIOMallocAllocatorPolicyEP11IGAccelTaskb";
static constexpr size_t SubmitBlitAddr   = 0x2BC8E;
static constexpr size_t Blit3DEntryAddr  = 0x2BD28;
static constexpr size_t DecisionSeamAddr = 0x2BE60;
static constexpr size_t PatchSiteAddr    = 0x2BE74;
static constexpr size_t MinBlitImageSize = 0x2C260;

// 0x2bd28: movq %r15, %rdi; movl $1, %esi; callq IGAccelTask::getBlit3DContext(bool)
static constexpr uint8_t Blit3DEntryBytes[13] {
	0x4C, 0x89, 0xFF,
	0xBE, 0x01, 0x00, 0x00, 0x00,
	0xE8, 0xDF, 0xC3, 0xFD, 0xFF
};

// 0x2be60..0x2be7a:
//   2be60: testb %r14b, %r14b
//   2be63: je    0x2c218            (blit3d_supported == false -> MUST stay 2D Blit)
//   2be69: movl  $0x2, %esi
//   2be6e: testb %al, %al
//   2be70: movq  -0x30(%rbp), %r14  (restores params ptr expected by 0x2bd28)
//   2be74: jne   0x2bf0c            (patch site: replaced with jmp 0x2bd28; nop)
static constexpr uint8_t DecisionSeamBytes[26] {
	0x45, 0x84, 0xF6,
	0x0F, 0x84, 0xAF, 0x03, 0x00, 0x00,
	0xBE, 0x02, 0x00, 0x00, 0x00,
	0x84, 0xC0,
	0x4C, 0x8B, 0x75, 0xD0,
	0x0F, 0x85, 0x92, 0x00, 0x00, 0x00
};

static constexpr uint8_t PatchFind[6] {
	0x0F, 0x85, 0x92, 0x00, 0x00, 0x00
};

static constexpr int32_t Blit3DRel32 =
	static_cast<int32_t>(static_cast<int64_t>(Blit3DEntryAddr) - static_cast<int64_t>(PatchSiteAddr + 5));
static_assert(Blit3DRel32 == -0x151, "unexpected submitBlit jmp rel32 displacement");

static constexpr uint8_t PatchReplace[6] {
	0xE9,
	static_cast<uint8_t>(static_cast<uint32_t>(Blit3DRel32) & 0xFFU),
	static_cast<uint8_t>((static_cast<uint32_t>(Blit3DRel32) >> 8) & 0xFFU),
	static_cast<uint8_t>((static_cast<uint32_t>(Blit3DRel32) >> 16) & 0xFFU),
	static_cast<uint8_t>((static_cast<uint32_t>(Blit3DRel32) >> 24) & 0xFFU),
	0x90
};

inline bool matchesSubmitBlit(const uint8_t *image, size_t size, size_t symOff) {
	if (!image || size < MinBlitImageSize || symOff != SubmitBlitAddr) return false;
	if (memcmp(image + Blit3DEntryAddr, Blit3DEntryBytes, sizeof(Blit3DEntryBytes)) != 0) return false;
	if (memcmp(image + DecisionSeamAddr, DecisionSeamBytes, sizeof(DecisionSeamBytes)) != 0) return false;
	if (memcmp(image + PatchSiteAddr, PatchFind, sizeof(PatchFind)) != 0) return false;
	return true;
}

// --- 2. IGScheduler5::push vtable diagnostic wrapper (-wex-tgl-push-diag) ---
static constexpr const char *Scheduler5VtableSymbol = "__ZTV12IGScheduler5";
static constexpr const char *Scheduler5PushSymbol   = "__ZN12IGScheduler54pushEP17IGHardwareContextjjbb";
static constexpr size_t Scheduler5PushAddr          = 0x38C52;
static constexpr size_t Scheduler5VtablePushOffset  = 0x158; // vtable_ptr (+0x10) + 0x148

static constexpr const char *SubmitToRingSymbol     = "__ZN20IGHardwareRingBuffer12submitToRingEv";
static constexpr size_t SubmitToRingAddr            = 0x432E8;
static constexpr size_t SubmitToRingPushCallAddr    = 0x4347E;
static constexpr size_t SubmitToRingPushRetAddr     = 0x43484;
static constexpr size_t MinPushImageSize            = 0x434A2;

// 0x4347e..0x434a1:
//   4347e: callq *0x148(%rax)
//   43484: testb %al, %al
//   43486: je    0x4349c
//   43488: movl  $0, 0x4c(%rbx)
//   4348f: movb  $0, 0x6c(%rbx)
//   43493..4349b: epilogue + retq
//   4349c: callq 0x90a84 <submitToRing.cold.1> (unconditional panic)
static constexpr uint8_t SubmitToRingWindowBytes[35] {
	0xFF, 0x90, 0x48, 0x01, 0x00, 0x00,
	0x84, 0xC0,
	0x74, 0x14,
	0xC7, 0x43, 0x4C, 0x00, 0x00, 0x00, 0x00,
	0xC6, 0x43, 0x6C, 0x00,
	0x5B, 0x41, 0x5C, 0x41, 0x5E, 0x41, 0x5F, 0x5D, 0xC3,
	0xE8, 0xE3, 0xD5, 0x04, 0x00
};

inline bool matchesSubmitToRing(const uint8_t *image, size_t size, size_t symOff) {
	if (!image || size < MinPushImageSize || symOff != SubmitToRingAddr) return false;
	return memcmp(image + SubmitToRingPushCallAddr, SubmitToRingWindowBytes, sizeof(SubmitToRingWindowBytes)) == 0;
}

static constexpr uint32_t LiveSchemaVersion = 1U;
static constexpr size_t   LiveWords         = 24U;

enum LastDecisionCode : uint32_t {
	LastNone       = 0U,
	LastRecovered  = 1U,
	LastNoProgress = 2U,
	LastDelegated  = 3U,
	LastNativeFail = 4U
};

struct PushDiagLive {
	uint32_t waitedCount {};
	uint32_t recoveredCount {};
	uint32_t nativeFailCount {};
	uint32_t noProgressCount {};
	uint32_t delegatedCount {};
	uint32_t maxSleeps {};
	uint32_t lastIndex {0xFFFFFFFFU};
	uint32_t lastEngine {0xFFU};
	uint32_t lastRetired {};
	uint32_t lastPushed {};
	uint32_t lastOwnStamp {};
	uint32_t lastDepFlags {};
	uint32_t lastDepIndex {};
	uint32_t lastDepTarget {};
	uint32_t lastDepObserved {};
	uint32_t lastSleeps {};
	uint32_t lastOwnProgress {};
	uint32_t lastDepProgress {};
	uint32_t lastRetiredProgress {};
	uint32_t lastFirstOwnStamp {};
	uint32_t lastFirstRetired {};
	uint32_t lastDecision {LastNone};
};

inline bool shouldRecordSlowPath(const TGLPushWait::Result &r, bool nativeReturnedTrue) {
	return r.waited || r.delegated || r.decision == TGLPushWait::Decision::NoProgress || !nativeReturnedTrue;
}

inline bool shouldEmitDiagnosticPanic(const TGLPushWait::Result &r, uintptr_t callerRetAddr, uintptr_t expectedSubmitToRingRet) {
	return r.decision == TGLPushWait::Decision::NoProgress &&
	       expectedSubmitToRingRet != 0 &&
	       callerRetAddr == expectedSubmitToRingRet;
}

inline void updateMaxAtomic(uint32_t &slot, uint32_t value) {
	uint32_t cur = __atomic_load_n(&slot, __ATOMIC_RELAXED);
	while (value > cur &&
	       !__atomic_compare_exchange_n(&slot, &cur, value, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
	}
}

inline void record(PushDiagLive &live, const TGLPushWait::Result &r, uint32_t engine, bool nativeReturnedTrue) {
	if (!shouldRecordSlowPath(r, nativeReturnedTrue)) return;

	if (r.waited) __atomic_fetch_add(&live.waitedCount, 1U, __ATOMIC_RELAXED);
	if (r.delegated) __atomic_fetch_add(&live.delegatedCount, 1U, __ATOMIC_RELAXED);

	uint32_t dec = LastNone;
	if (r.decision == TGLPushWait::Decision::NoProgress) {
		__atomic_fetch_add(&live.noProgressCount, 1U, __ATOMIC_RELAXED);
		dec = LastNoProgress;
	} else if (!nativeReturnedTrue) {
		__atomic_fetch_add(&live.nativeFailCount, 1U, __ATOMIC_RELAXED);
		dec = LastNativeFail;
	} else if (r.delegated) {
		dec = LastDelegated;
	} else if (r.waited) {
		__atomic_fetch_add(&live.recoveredCount, 1U, __ATOMIC_RELAXED);
		dec = LastRecovered;
	}

	updateMaxAtomic(live.maxSleeps, r.sleeps);
	__atomic_store_n(&live.lastIndex, r.last.index, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastEngine, engine, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastRetired, static_cast<uint32_t>(r.last.retired), __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastPushed, static_cast<uint32_t>(r.last.pushed), __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastOwnStamp, r.last.own, __ATOMIC_RELAXED);
	const uint32_t depFlags = (r.last.dependent ? 0x80000000U : 0U) | (r.last.flags & 0x7FFFFFFFU);
	__atomic_store_n(&live.lastDepFlags, depFlags, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastDepIndex, r.last.dependency, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastDepTarget, r.last.target, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastDepObserved, r.last.observed, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastSleeps, r.sleeps, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastOwnProgress, r.ownProgress, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastDepProgress, r.dependencyProgress, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastRetiredProgress, r.retiredProgress, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastFirstOwnStamp, r.first.own, __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastFirstRetired, static_cast<uint32_t>(r.first.retired), __ATOMIC_RELAXED);
	__atomic_store_n(&live.lastDecision, dec, __ATOMIC_RELAXED);
}

inline void snapshotLiveWords(const PushDiagLive &live, bool diagReady, bool panicHookReady, bool prefer3DReady, uint32_t out[LiveWords]) {
	out[0]  = LiveSchemaVersion;
	out[1]  = (diagReady ? 1U : 0U) | (panicHookReady ? 2U : 0U) | (prefer3DReady ? 4U : 0U);
	out[2]  = __atomic_load_n(&live.waitedCount, __ATOMIC_RELAXED);
	out[3]  = __atomic_load_n(&live.recoveredCount, __ATOMIC_RELAXED);
	out[4]  = __atomic_load_n(&live.nativeFailCount, __ATOMIC_RELAXED);
	out[5]  = __atomic_load_n(&live.noProgressCount, __ATOMIC_RELAXED);
	out[6]  = __atomic_load_n(&live.delegatedCount, __ATOMIC_RELAXED);
	out[7]  = __atomic_load_n(&live.maxSleeps, __ATOMIC_RELAXED);
	out[8]  = __atomic_load_n(&live.lastIndex, __ATOMIC_RELAXED);
	out[9]  = __atomic_load_n(&live.lastEngine, __ATOMIC_RELAXED);
	out[10] = __atomic_load_n(&live.lastRetired, __ATOMIC_RELAXED);
	out[11] = __atomic_load_n(&live.lastPushed, __ATOMIC_RELAXED);
	out[12] = __atomic_load_n(&live.lastOwnStamp, __ATOMIC_RELAXED);
	out[13] = __atomic_load_n(&live.lastDepFlags, __ATOMIC_RELAXED);
	out[14] = __atomic_load_n(&live.lastDepIndex, __ATOMIC_RELAXED);
	out[15] = __atomic_load_n(&live.lastDepTarget, __ATOMIC_RELAXED);
	out[16] = __atomic_load_n(&live.lastDepObserved, __ATOMIC_RELAXED);
	out[17] = __atomic_load_n(&live.lastSleeps, __ATOMIC_RELAXED);
	out[18] = __atomic_load_n(&live.lastOwnProgress, __ATOMIC_RELAXED);
	out[19] = __atomic_load_n(&live.lastDepProgress, __ATOMIC_RELAXED);
	out[20] = __atomic_load_n(&live.lastRetiredProgress, __ATOMIC_RELAXED);
	out[21] = __atomic_load_n(&live.lastFirstOwnStamp, __ATOMIC_RELAXED);
	out[22] = __atomic_load_n(&live.lastFirstRetired, __ATOMIC_RELAXED);
	out[23] = __atomic_load_n(&live.lastDecision, __ATOMIC_RELAXED);
}

} // namespace TGLBlitPushPolicy

#endif
