// Opt-in (-wex-fix-menubar) in-memory AppKit dyld_shared_cache patch via Lilu's
// _cs_validate_page hook (same mechanism as RestrictEvents) fixing two macOS 26.7.3
// Tahoe inactive dual-display menu bar status item bugs:
//   1. NSStatusItemReplicantImageView.allowsVibrancy returns YES -> plusDIgnoreAlpha
//      vanishes to 0 across flattened transparent layer-25 windows on light wallpapers.
//   2. NSStatusItem._redrawReplicantSnapshot double-dims template/text icons (26% x 50%/60%)
//      because setSnapshotImage ignores needsInactiveTemplateStyling.
#include "kern_wex_menubar_fix.hpp"
#include "kern_wex_menubar_fix_policy.hpp"
#include <Headers/kern_api.hpp>
#include <Headers/kern_user.hpp>
#include <Headers/kern_util.hpp>
#include <IOKit/IORegistryEntry.h>
#include <libkern/OSAtomic.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSSerialize.h>
#include <sys/vnode.h>

namespace {
using CsValidatePageBigSur = void (*)(vnode_t vp, memory_object_t pager,
	memory_object_offset_t page_offset, const void *data,
	int *validated_p, int *tainted_p, int *nx_p);

mach_vm_address_t orgCsValidatePage {};
bool ready {};
volatile SInt32 hits[2] {};

bool serializeHits(void *, void *, OSSerialize *serializer) {
	uint32_t out[2] {
		static_cast<uint32_t>(__atomic_load_n(&hits[0], __ATOMIC_RELAXED)),
		static_cast<uint32_t>(__atomic_load_n(&hits[1], __ATOMIC_RELAXED)),
	};
	auto *data = OSData::withBytes(out, sizeof(out));
	if (!data) return false;
	const bool ok = data->serialize(serializer);
	data->release();
	return ok;
}

__attribute__((noinline))
void maybePatchSharedCachePage(vnode_t vp, uint64_t pageOffset, const void *data,
		const int *validated_p, const int *tainted_p) {
	if (!vp || !data) return;
	if (validated_p && !*validated_p) return;
	if (tainted_p && *tainted_p) return;

	char path[256] {};
	int pathlen = static_cast<int>(sizeof(path));
	if (vn_getpath(vp, path, &pathlen) != 0) return;
	if (!UserPatcher::matchSharedCachePath(path)) return;

	const auto applied = WexMenuBarFixPolicy::applyPagePatch(
		pageOffset, static_cast<uint8_t *>(const_cast<void *>(data)), PAGE_SIZE);
	if (applied == WexMenuBarFixPolicy::PatchKind::AllowsVibrancy) {
		OSIncrementAtomic(&hits[0]);
	} else if (applied == WexMenuBarFixPolicy::PatchKind::RedrawSnapshot) {
		OSIncrementAtomic(&hits[1]);
	}
}

void wrapCsValidatePage(vnode_t vp, memory_object_t pager,
		memory_object_offset_t page_offset, const void *data,
		int *validated_p, int *tainted_p, int *nx_p) {
	FunctionCast(wrapCsValidatePage, orgCsValidatePage)(
		vp, pager, page_offset, data, validated_p, tainted_p, nx_p);
	if (UNLIKELY(ready && WexMenuBarFixPolicy::isCandidatePageOffset(static_cast<uint64_t>(page_offset)))) {
		maybePatchSharedCachePage(vp, static_cast<uint64_t>(page_offset), data, validated_p, tainted_p);
	}
}
}

void WexMenuBarFix::processKernel(KernelPatcher &patcher) {
	auto *root = IORegistryEntry::getRegistryRoot();
	const bool requested = checkKernelArgument("-wex-fix-menubar");
	if (root) root->setProperty("WEXMenuBarFixRequested", requested);
	if (!requested) return;

	if (getKernelVersion() >= KernelVersion::BigSur) {
		KernelPatcher::RouteRequest routes[] {
			{"_cs_validate_page", wrapCsValidatePage, orgCsValidatePage}
		};
		ready = patcher.routeMultiple(KernelPatcher::KernelID, routes);
		patcher.clearError();
	}

	if (root) {
		root->setProperty("WEXMenuBarFixReady", ready);
		if (ready) {
			if (auto *ser = OSSerializer::forTarget(nullptr, serializeHits)) {
				root->setProperty("WEXMenuBarFixHits", ser);
				ser->release();
			}
		}
	}
	SYSLOG("wex", "MenuBar replicant fix ready=%d", ready);
}
