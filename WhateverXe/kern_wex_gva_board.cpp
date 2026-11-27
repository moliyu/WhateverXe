// Opt-in (-wex-gva-imac20 / -wex-gva-imac20-dec) board-id filter scoped exclusively
// to Apple's VideoToolbox XPC services so MacPro7,1 hosts retain native SMBIOS/AGDP/wake
// behavior while AppleGVA admits Intel UHD hardware decode (and optionally encode).
#include "kern_wex_gva_board.hpp"
#include "kern_wex_gva_board_policy.hpp"
#include <Headers/kern_api.hpp>
#include <Headers/kern_util.hpp>
#include <IOKit/IORegistryEntry.h>
#include <libkern/OSAtomic.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSSerialize.h>
#include <sys/proc.h>

namespace {
using CopyProperty = OSObject *(*)(const IORegistryEntry *, const char *);
CopyProperty originalCopyProperty {};
void *(*currentProcess)() {};
const char *(*signingIdentity)(void *) {};
int (*platformBinary)(void *) {};
int (*signatureValid)(void *) {};
WexGvaBoardPolicy::Mode activeMode {WexGvaBoardPolicy::Mode::Disabled};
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

OSObject *wrapCopyProperty(const IORegistryEntry *that, const char *aKey) {
	if (!ready || !WexGvaBoardPolicy::isBoardIdKey(aKey))
		return originalCopyProperty(that, aKey);

	char name[33] {};
	proc_selfname(name, sizeof(name));
	const auto service = WexGvaBoardPolicy::serviceForName(name);
	if (!WexGvaBoardPolicy::serviceEnabledForMode(activeMode, service))
		return originalCopyProperty(that, aKey);

	void *proc = currentProcess();
	if (!proc || !WexGvaBoardPolicy::signingAllowed(
			service, signingIdentity(proc), platformBinary(proc) != 0, signatureValid(proc) != 0))
		return originalCopyProperty(that, aKey);

	OSObject *orig = originalCopyProperty(that, aKey);
	if (auto *data = OSDynamicCast(OSData, orig)) {
		if (WexGvaBoardPolicy::isMacPro71BoardData(data->getBytesNoCopy(), data->getLength())) {
			if (auto *replacement = OSData::withBytes(
					WexGvaBoardPolicy::IMac201, sizeof(WexGvaBoardPolicy::IMac201))) {
				orig->release();
				const unsigned idx = service == WexGvaBoardPolicy::Service::Decoder ? 0U : 1U;
				OSIncrementAtomic(&hits[idx]);
				return replacement;
			}
		}
	}
	return orig;
}
}

void WexGvaBoard::processKernel(KernelPatcher &patcher) {
	auto *root = IORegistryEntry::getRegistryRoot();
	const bool fullArg = checkKernelArgument("-wex-gva-imac20");
	const bool decOnlyArg = checkKernelArgument("-wex-gva-imac20-dec");
	activeMode = WexGvaBoardPolicy::resolveMode(fullArg, decOnlyArg);
	const bool requested = activeMode != WexGvaBoardPolicy::Mode::Disabled;
	if (root) {
		root->setProperty("WEXGVABoardSpoofRequested", requested);
		if (requested)
			root->setProperty("WEXGVABoardSpoofMode", WexGvaBoardPolicy::modeName(activeMode));
	}
	if (!requested) return;

	currentProcess = reinterpret_cast<decltype(currentProcess)>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_current_proc"));
	patcher.clearError();
	signingIdentity = reinterpret_cast<decltype(signingIdentity)>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_csproc_get_identity"));
	patcher.clearError();
	platformBinary = reinterpret_cast<decltype(platformBinary)>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_csproc_get_platform_binary"));
	patcher.clearError();
	signatureValid = reinterpret_cast<decltype(signatureValid)>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_cs_valid"));
	patcher.clearError();

	const auto target = patcher.solveSymbol(
		KernelPatcher::KernelID, "__ZNK15IORegistryEntry12copyPropertyEPKc");
	patcher.clearError();

	// Guard against unexpected prologue layout so Lilu never relocates RIP-relative
	// instructions into the trampoline (18-byte PIC prologue verified on Tahoe x86_64).
	const uint8_t expectedPrologue[] {
		0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54,
		0x53, 0x48, 0x89, 0xFB, 0x48, 0x8B, 0x47, 0x10
	};
	const bool symbolsOK = currentProcess && signingIdentity && platformBinary && signatureValid &&
		target && memcmp(reinterpret_cast<const void *>(target), expectedPrologue, sizeof(expectedPrologue)) == 0;

	if (symbolsOK) {
		KernelPatcher::RouteRequest routes[] {
			{"__ZNK15IORegistryEntry12copyPropertyEPKc", wrapCopyProperty, originalCopyProperty}
		};
		ready = patcher.routeMultiple(KernelPatcher::KernelID, routes);
		patcher.clearError();
	}

	if (root) {
		root->setProperty("WEXGVABoardSpoofReady", ready);
		if (ready) {
			if (auto *ser = OSSerializer::forTarget(nullptr, serializeHits)) {
				root->setProperty("WEXGVABoardSpoofHits", ser);
				ser->release();
			}
		}
	}
	SYSLOG("wex", "GVA VideoToolbox XPC board filter mode=%s ready=%d",
	       WexGvaBoardPolicy::modeName(activeMode), ready);
}
