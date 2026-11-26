#include "kern_wex_menubar_fix_policy.hpp"
#include <cassert>
#include <cstdio>

int main() {
	using namespace WexMenuBarFixPolicy;

	assert(isCandidatePageOffset(AllowsVibrancyPageOffset));
	assert(isCandidatePageOffset(RedrawSnapshotPageOffset));
	assert(!isCandidatePageOffset(0));
	assert(!isCandidatePageOffset(AllowsVibrancyPageOffset + PageSize));
	assert(!isCandidatePageOffset(RedrawSnapshotPageOffset - PageSize));

	// Patch 1: allowsVibrancy exact match and idempotence
	uint8_t page1[PageSize] {};
	assert(applyPagePatch(AllowsVibrancyPageOffset, page1, sizeof(page1)) == PatchKind::None);
	memcpy(page1 + AllowsVibrancyInPageOffset, AllowsVibrancyFind, sizeof(AllowsVibrancyFind));
	assert(applyPagePatch(AllowsVibrancyPageOffset, page1, sizeof(page1)) == PatchKind::AllowsVibrancy);
	assert(memcmp(page1 + AllowsVibrancyInPageOffset, AllowsVibrancyReplace, sizeof(AllowsVibrancyReplace)) == 0);
	assert(memcmp(page1 + AllowsVibrancyInPageOffset + sizeof(AllowsVibrancyReplace),
		AllowsVibrancyFind + sizeof(AllowsVibrancyReplace),
		sizeof(AllowsVibrancyFind) - sizeof(AllowsVibrancyReplace)) == 0);
	// Re-applying after patch must be a safe no-op
	assert(applyPagePatch(AllowsVibrancyPageOffset, page1, sizeof(page1)) == PatchKind::None);

	// Patch 2: _redrawReplicantSnapshot exact match and idempotence
	uint8_t page2[PageSize] {};
	assert(applyPagePatch(RedrawSnapshotPageOffset, page2, sizeof(page2)) == PatchKind::None);
	memcpy(page2 + RedrawSnapshotInPageOffset, RedrawSnapshotFind, sizeof(RedrawSnapshotFind));
	assert(applyPagePatch(RedrawSnapshotPageOffset, page2, sizeof(page2)) == PatchKind::RedrawSnapshot);
	assert(memcmp(page2 + RedrawSnapshotInPageOffset, RedrawSnapshotFind, RedrawSnapshotPatchDelta) == 0);
	assert(memcmp(page2 + RedrawSnapshotInPageOffset + RedrawSnapshotPatchDelta,
		RedrawSnapshotReplace, sizeof(RedrawSnapshotReplace)) == 0);
	assert(memcmp(page2 + RedrawSnapshotInPageOffset + RedrawSnapshotPatchDelta + sizeof(RedrawSnapshotReplace),
		RedrawSnapshotFind + RedrawSnapshotPatchDelta + sizeof(RedrawSnapshotReplace),
		sizeof(RedrawSnapshotFind) - RedrawSnapshotPatchDelta - sizeof(RedrawSnapshotReplace)) == 0);
	// Re-applying after patch must be a safe no-op
	assert(applyPagePatch(RedrawSnapshotPageOffset, page2, sizeof(page2)) == PatchKind::None);

	// Wrong page offset or short buffer must not patch
	uint8_t wrong[PageSize] {};
	memcpy(wrong + AllowsVibrancyInPageOffset, AllowsVibrancyFind, sizeof(AllowsVibrancyFind));
	assert(applyPagePatch(RedrawSnapshotPageOffset, wrong, sizeof(wrong)) == PatchKind::None);
	assert(applyPagePatch(AllowsVibrancyPageOffset, wrong, PageSize - 1) == PatchKind::None);
	assert(applyPagePatch(AllowsVibrancyPageOffset, nullptr, PageSize) == PatchKind::None);

	puts("wex_menubar_fix_policy: ok");
	return 0;
}
