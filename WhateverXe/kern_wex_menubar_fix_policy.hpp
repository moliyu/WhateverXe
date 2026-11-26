#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace WexMenuBarFixPolicy {

enum class PatchKind : unsigned {
	None = 0,
	AllowsVibrancy = 1,
	RedrawSnapshot = 2,
};

static constexpr size_t PageSize = 4096U;

// Verified on macOS 26.7.3 (25G342) dyld_shared_cache_x86_64h AppKit:
// -[NSStatusItemReplicantImageView allowsVibrancy] @ file offset 0x7eaf2a5
static constexpr uint64_t AllowsVibrancyPageOffset = 0x7eaf000ULL;
static constexpr size_t AllowsVibrancyInPageOffset = 0x2a5U;
static constexpr uint8_t AllowsVibrancyFind[24] {
	0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56,
	0x41, 0x55, 0x41, 0x54, 0x53, 0x50, 0x48, 0x8B,
	0x35, 0x4E, 0x67, 0xA3, 0x38, 0x48, 0x8B, 0x1D,
};
// xorl %eax, %eax; retq  (return NO -> disables plusDIgnoreAlpha/plusLIgnoreAlpha)
static constexpr uint8_t AllowsVibrancyReplace[3] { 0x31, 0xC0, 0xC3 };

// -[NSStatusItem _redrawReplicantSnapshot:sourceView:] @ file offset 0x7a73792
// Replaces `callq *%r15; movsbl %al, %edx` (+11, 6 bytes) with `movl $1, %edx; nop`
// so sourceView snapshots at 100% active brightness before setSnapshotImage applies
// inactiveAlphaForAppearance: (0.5 light / 0.6 dark) once instead of double-dimming.
static constexpr uint64_t RedrawSnapshotPageOffset = 0x7a73000ULL;
static constexpr size_t RedrawSnapshotInPageOffset = 0x792U;
static constexpr size_t RedrawSnapshotPatchDelta = 11U;
static constexpr uint8_t RedrawSnapshotFind[30] {
	0x48, 0x8B, 0x7D, 0xB0, 0x48, 0x8B, 0xB5, 0x78,
	0xFF, 0xFF, 0xFF, 0x41, 0xFF, 0xD7, 0x0F, 0xBE,
	0xD0, 0x4C, 0x89, 0xEF, 0x48, 0x8B, 0xB5, 0x20,
	0xFF, 0xFF, 0xFF, 0x41, 0xFF, 0xD7,
};
static constexpr uint8_t RedrawSnapshotReplace[6] { 0xBA, 0x01, 0x00, 0x00, 0x00, 0x90 };

static_assert(AllowsVibrancyInPageOffset + sizeof(AllowsVibrancyFind) <= PageSize,
	"AllowsVibrancy signature must stay within one 4KB page");
static_assert(RedrawSnapshotInPageOffset + sizeof(RedrawSnapshotFind) <= PageSize,
	"RedrawSnapshot signature must stay within one 4KB page");
static_assert(RedrawSnapshotPatchDelta + sizeof(RedrawSnapshotReplace) <= sizeof(RedrawSnapshotFind),
	"RedrawSnapshot replacement must stay within signature bounds");

inline bool isCandidatePageOffset(uint64_t pageOffset) {
	return pageOffset == AllowsVibrancyPageOffset || pageOffset == RedrawSnapshotPageOffset;
}

inline PatchKind applyPagePatch(uint64_t pageOffset, uint8_t *page, size_t pageSize) {
	if (!page || pageSize < PageSize) return PatchKind::None;

	if (pageOffset == AllowsVibrancyPageOffset) {
		uint8_t *site = page + AllowsVibrancyInPageOffset;
		if (memcmp(site, AllowsVibrancyFind, sizeof(AllowsVibrancyFind)) == 0) {
			memcpy(site, AllowsVibrancyReplace, sizeof(AllowsVibrancyReplace));
			return PatchKind::AllowsVibrancy;
		}
		return PatchKind::None;
	}

	if (pageOffset == RedrawSnapshotPageOffset) {
		uint8_t *site = page + RedrawSnapshotInPageOffset;
		if (memcmp(site, RedrawSnapshotFind, sizeof(RedrawSnapshotFind)) == 0) {
			memcpy(site + RedrawSnapshotPatchDelta, RedrawSnapshotReplace, sizeof(RedrawSnapshotReplace));
			return PatchKind::RedrawSnapshot;
		}
		return PatchKind::None;
	}

	return PatchKind::None;
}

}
