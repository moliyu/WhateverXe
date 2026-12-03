#include "../WhateverXe/kern_tgl_blit_push_policy.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

static void testSubmitBlitMatching() {
	using namespace TGLBlitPushPolicy;

	std::vector<uint8_t> img(MinBlitImageSize, 0xCC);
	memcpy(img.data() + Blit3DEntryAddr, Blit3DEntryBytes, sizeof(Blit3DEntryBytes));
	memcpy(img.data() + DecisionSeamAddr, DecisionSeamBytes, sizeof(DecisionSeamBytes));

	assert(matchesSubmitBlit(img.data(), img.size(), SubmitBlitAddr));
	assert(!matchesSubmitBlit(nullptr, img.size(), SubmitBlitAddr));
	assert(!matchesSubmitBlit(img.data(), MinBlitImageSize - 1, SubmitBlitAddr));
	assert(!matchesSubmitBlit(img.data(), img.size(), SubmitBlitAddr + 1));

	// Verify exact jmp rel32 encoding: E9 AF FE FF FF 90 -> 0x2BE74 + 5 + (-0x151) == 0x2BD28
	assert(PatchReplace[0] == 0xE9);
	assert(PatchReplace[1] == 0xAF);
	assert(PatchReplace[2] == 0xFE);
	assert(PatchReplace[3] == 0xFF);
	assert(PatchReplace[4] == 0xFF);
	assert(PatchReplace[5] == 0x90);
	int32_t rel = 0;
	memcpy(&rel, PatchReplace + 1, sizeof(rel));
	assert(static_cast<size_t>(static_cast<int64_t>(PatchSiteAddr + 5) + rel) == Blit3DEntryAddr);

	// Mutating blit3d_supported guard before patch site must reject
	{
		auto bad = img;
		bad[DecisionSeamAddr + 3] ^= 0xFF; // je 0x2c218
		assert(!matchesSubmitBlit(bad.data(), bad.size(), SubmitBlitAddr));
	}
	// Mutating r14 restore right before patch site must reject
	{
		auto bad = img;
		bad[PatchSiteAddr - 1] ^= 0x01;
		assert(!matchesSubmitBlit(bad.data(), bad.size(), SubmitBlitAddr));
	}
	// Mutating 3D entry prologue must reject
	{
		auto bad = img;
		bad[Blit3DEntryAddr] ^= 0x01;
		assert(!matchesSubmitBlit(bad.data(), bad.size(), SubmitBlitAddr));
	}
	// Applying replacement makes subsequent match false (idempotency / tamper guard)
	{
		auto patched = img;
		memcpy(patched.data() + PatchSiteAddr, PatchReplace, sizeof(PatchReplace));
		assert(!matchesSubmitBlit(patched.data(), patched.size(), SubmitBlitAddr));
	}
}

static void testSubmitToRingMatching() {
	using namespace TGLBlitPushPolicy;

	std::vector<uint8_t> img(MinPushImageSize, 0xCC);
	memcpy(img.data() + SubmitToRingPushCallAddr, SubmitToRingWindowBytes, sizeof(SubmitToRingWindowBytes));

	assert(matchesSubmitToRing(img.data(), img.size(), SubmitToRingAddr));
	assert(!matchesSubmitToRing(nullptr, img.size(), SubmitToRingAddr));
	assert(!matchesSubmitToRing(img.data(), MinPushImageSize - 1, SubmitToRingAddr));
	assert(!matchesSubmitToRing(img.data(), img.size(), SubmitToRingAddr + 2));

	auto bad = img;
	bad[SubmitToRingPushRetAddr] ^= 0x01; // testb %al, %al
	assert(!matchesSubmitToRing(bad.data(), bad.size(), SubmitToRingAddr));
}

static void testPushDiagRecordingAndPanicGuard() {
	using namespace TGLBlitPushPolicy;

	PushDiagLive live {};
	uint32_t words[LiveWords] {};

	// 1. Fast path (no wait, native succeeded) -> zero state mutations
	TGLPushWait::Result fast {};
	fast.decision = TGLPushWait::Decision::Native;
	fast.waited = false;
	fast.delegated = false;
	assert(!shouldRecordSlowPath(fast, true));
	record(live, fast, 2, true);
	snapshotLiveWords(live, true, true, true, words);
	assert(words[0] == LiveSchemaVersion);
	assert(words[1] == 7U);
	assert(words[2] == 0U && words[3] == 0U && words[5] == 0U && words[8] == 0xFFFFFFFFU && words[23] == LastNone);

	// 2. Slow path recovered wait
	TGLPushWait::Result rec {};
	rec.decision = TGLPushWait::Decision::Native;
	rec.waited = true;
	rec.sleeps = 420;
	rec.ownProgress = 1;
	rec.dependencyProgress = 3;
	rec.retiredProgress = 2;
	rec.first.index = 32;
	rec.first.retired = 10;
	rec.first.pushed = 9;
	rec.first.own = 100;
	rec.last.index = 32;
	rec.last.retired = 12;
	rec.last.pushed = 9;
	rec.last.own = 101;
	rec.last.dependent = true;
	rec.last.flags = 0x1000B;
	rec.last.dependency = 11;
	rec.last.target = 500;
	rec.last.observed = 499;
	record(live, rec, 2, true);
	snapshotLiveWords(live, true, true, false, words);
	assert(words[1] == 3U);
	assert(words[2] == 1U);  // waitedCount
	assert(words[3] == 1U);  // recoveredCount
	assert(words[7] == 420U); // maxSleeps
	assert(words[8] == 32U); // lastIndex
	assert(words[9] == 2U);  // lastEngine (BCS)
	assert(words[10] == 12U); // lastRetired
	assert(words[11] == 9U);  // lastPushed
	assert(words[12] == 101U); // lastOwnStamp
	assert(words[13] == (0x80000000U | 0x1000BU));
	assert(words[14] == 11U); // lastDepIndex
	assert(words[15] == 500U); // lastDepTarget
	assert(words[16] == 499U); // lastDepObserved
	assert(words[17] == 420U);
	assert(words[18] == 1U && words[19] == 3U && words[20] == 2U);
	assert(words[21] == 100U && words[22] == 10U);
	assert(words[23] == LastRecovered);

	// 3. NoProgress & panic return-address guard
	TGLPushWait::Result np = rec;
	np.decision = TGLPushWait::Decision::NoProgress;
	np.sleeps = 25000;
	const uintptr_t expectedRet = 0xFFFFFF7FA0043484ULL;
	assert(shouldEmitDiagnosticPanic(np, expectedRet, expectedRet));
	assert(!shouldEmitDiagnosticPanic(np, expectedRet + 4, expectedRet));
	assert(!shouldEmitDiagnosticPanic(np, expectedRet, 0));
	assert(!shouldEmitDiagnosticPanic(rec, expectedRet, expectedRet));

	record(live, np, 2, false);
	snapshotLiveWords(live, true, true, true, words);
	assert(words[2] == 2U);     // waitedCount
	assert(words[5] == 1U);     // noProgressCount
	assert(words[7] == 25000U); // maxSleeps updated
	assert(words[23] == LastNoProgress);

	// 4. Delegated wait
	TGLPushWait::Result del {};
	del.decision = TGLPushWait::Decision::Native;
	del.delegated = true;
	del.sleeps = 12;
	record(live, del, 0, true);
	snapshotLiveWords(live, true, false, false, words);
	assert(words[1] == 1U);
	assert(words[6] == 1U);     // delegatedCount
	assert(words[7] == 25000U); // maxSleeps stays at high-water mark
	assert(words[23] == LastDelegated);
}

int main() {
	testSubmitBlitMatching();
	testSubmitToRingMatching();
	testPushDiagRecordingAndPanicGuard();
	std::puts("PASS tgl_blit_push_policy: submitBlit 2D->3D guard/rel32, submitToRing window, push diag live & panic guard");
	return 0;
}
