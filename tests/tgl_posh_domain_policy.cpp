#include "kern_tgl_posh_domain_policy.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

static void encodeLea(std::vector<uint8_t> &img, size_t site, size_t target) {
	img[site] = 0x48;
	img[site + 1] = 0x8D;
	img[site + 2] = 0x35;
	const int32_t disp = static_cast<int32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(site + 7));
	memcpy(img.data() + site + 3, &disp, sizeof(disp));
}

int main() {
	// 1. TGLPOSHOff qualification tests
	{
		using namespace TGLPOSHOff;
		std::vector<uint8_t> img(MinImageSize + 0x100, 0);
		memcpy(img.data() + QueueCopyOffset, BeforeBytes, sizeof(BeforeBytes));
		memcpy(img.data() + InitCopyOffset, BeforeBytes, sizeof(BeforeBytes));
		encodeLea(img, QueueLoadOffset, QueueCopyOffset);
		encodeLea(img, InitLoadOffsets[0], InitCopyOffset);
		encodeLea(img, InitLoadOffsets[1], InitCopyOffset);

		assert(qualifyQueuePatch(img.data(), img.size()));
		assert(!qualifyQueuePatch(nullptr, img.size()));
		assert(!qualifyQueuePatch(img.data(), MinImageSize));

		// Mutate queue copy -> fail closed
		img[QueueCopyOffset + 2] = 0x0C;
		assert(!qualifyQueuePatch(img.data(), img.size()));
		img[QueueCopyOffset + 2] = 0x1C;
		assert(qualifyQueuePatch(img.data(), img.size()));

		// Mutate init copy -> fail closed
		img[InitCopyOffset + 2] = 0x0C;
		assert(!qualifyQueuePatch(img.data(), img.size()));
		img[InitCopyOffset + 2] = 0x1C;
		assert(qualifyQueuePatch(img.data(), img.size()));

		// Mutate LEA target -> fail closed
		encodeLea(img, QueueLoadOffset, InitCopyOffset);
		assert(!qualifyQueuePatch(img.data(), img.size()));
		encodeLea(img, QueueLoadOffset, QueueCopyOffset);
		assert(qualifyQueuePatch(img.data(), img.size()));
	}

	// 2. TGLPOSHOff LRC repair tests
	{
		using namespace TGLPOSHOff;
		std::vector<uint32_t> lrc(MinLRCSize / 4, 0);
		lrc[ControlRegOffset / 4] = ControlRegMagic;
		lrc[LRCARegOffset / 4] = LRCARegMagic;

		// Layout mismatch fails closed without modifying memory
		lrc[ControlRegOffset / 4] = 0x1234;
		lrc[ControlValOffset / 4] = 0x00100010u;
		lrc[LRCAValOffset / 4] = 0x402B3000u;
		assert(applyRepair(lrc.data(), MinLRCSize, 0x00, true, 0) == Declined);
		assert(lrc[ControlValOffset / 4] == 0x00100010u);
		assert(lrc[LRCAValOffset / 4] == 0x402B3000u);
		lrc[ControlRegOffset / 4] = ControlRegMagic;

		// Short buffer fails closed
		assert(applyRepair(lrc.data(), MinLRCSize - 4, 0x00, true, 0) == Declined);

		// New non-POSH context: zeroes inherited POSH_LRCA, leaves CTX_CTRL to native initWithOptions
		lrc[ControlValOffset / 4] = 0x00110011u;
		lrc[LRCAValOffset / 4] = 0x402B3000u;
		assert(applyRepair(lrc.data(), MinLRCSize, 0x00, false, 0) == NewNonPOSH);
		assert(lrc[ControlValOffset / 4] == 0x00110011u);
		assert(lrc[LRCAValOffset / 4] == 0);

		// Reset non-POSH context: clears CTX_CTRL bit 4 with mask bit 20 and zeroes POSH_LRCA
		lrc[ControlValOffset / 4] = 0x00010019u;
		lrc[LRCAValOffset / 4] = 0x402B3000u;
		assert(applyRepair(lrc.data(), MinLRCSize, 0x00, true, 0x484C4000u) == ResetNonPOSH);
		assert(lrc[ControlValOffset / 4] == 0x00110009u);
		assert(lrc[LRCAValOffset / 4] == 0);

		// Reset POSH context: restores saved POSH_LRCA
		lrc[ControlValOffset / 4] = 0x00110019u;
		lrc[LRCAValOffset / 4] = 0x402B3000u;
		assert(applyRepair(lrc.data(), MinLRCSize, POSHFlag, true, 0x484C4000u) == RelinkedPOSH);
		assert(lrc[LRCAValOffset / 4] == 0x484C4000u);
		assert(lrc[ControlValOffset / 4] == 0x00110019u);

		// New POSH context or reset with zero savedLRCA: untouched
		lrc[LRCAValOffset / 4] = 0x402B3000u;
		assert(applyRepair(lrc.data(), MinLRCSize, POSHFlag, false, 0x484C4000u) == KeptPOSH);
		assert(lrc[LRCAValOffset / 4] == 0x402B3000u);
		assert(applyRepair(lrc.data(), MinLRCSize, POSHFlag, true, 0) == KeptPOSH);
		assert(lrc[LRCAValOffset / 4] == 0x402B3000u);
	}

	// 3. TGLDomainRestore policy tests
	{
		using namespace TGLDomainRestore;
		assert(activeCount(false) == 3);
		assert(activeCount(true) == 9);
		assert(isRenderDomainEngine(0));
		assert(isRenderDomainEngine(1));
		assert(!isRenderDomainEngine(2));
		assert(!isRenderDomainEngine(3));

		uint32_t out = 0;
		assert(!recordValue(UINT32_MAX, false, out));
		assert(!recordValue(UINT32_MAX, true, out));
		assert(recordValue(0x10800010u, true, out) && out == 0x0010u);
		assert(encodeWriteValue(out, true) == 0xFFFF0010u);
		assert(recordValue(0x0000000Au, false, out) && out == 0x0Au);
		assert(encodeWriteValue(out, false) == 0x0Au);
		assert(recordValue(0xFFFFFFFAu, false, out) && out == 0xFFFFFFFAu);
		assert(encodeWriteValue(out, false) == 0xFFFFFFFAu);
	}

	puts("tgl_posh_domain_policy: ok");
	return 0;
}
