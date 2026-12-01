#include "kern_tgl_hangwake_policy.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
	using namespace TGLHangWake;

	std::vector<uint8_t> img(MinImageSize + 0x100, 0);
	memcpy(img.data() + MaskSiteOffset, MaskSiteBytes, sizeof(MaskSiteBytes));
	memcpy(img.data() + ExitSiteOffset, ExitSiteBytes, sizeof(ExitSiteBytes));
	const int32_t entry1 = ExpectedType1Entry;
	memcpy(img.data() + JumpTableType1Offset, &entry1, sizeof(entry1));

	// 1. Exact donor image qualifies.
	assert(qualify(img.data(), img.size(), GatherKeyRingDataOffset, SafeForceWakeOffset));

	// 2. Null or short image fails closed.
	assert(!qualify(nullptr, img.size(), GatherKeyRingDataOffset, SafeForceWakeOffset));
	assert(!qualify(img.data(), MinImageSize, GatherKeyRingDataOffset, SafeForceWakeOffset));

	// 3. Symbol offset mismatches fail closed.
	assert(!qualify(img.data(), img.size(), GatherKeyRingDataOffset + 1, SafeForceWakeOffset));
	assert(!qualify(img.data(), img.size(), GatherKeyRingDataOffset, SafeForceWakeOffset + 1));

	// 4. Mask site mutation fails closed.
	img[MaskSiteOffset + 1] ^= 0xFF;
	assert(!qualify(img.data(), img.size(), GatherKeyRingDataOffset, SafeForceWakeOffset));
	img[MaskSiteOffset + 1] ^= 0xFF;

	// 5. Exit site mutation fails closed.
	img[ExitSiteOffset + 7] ^= 0xFF;
	assert(!qualify(img.data(), img.size(), GatherKeyRingDataOffset, SafeForceWakeOffset));
	img[ExitSiteOffset + 7] ^= 0xFF;

	// 6. Jump table entry1 mutation fails closed.
	const int32_t badEntry = entry1 + 4;
	memcpy(img.data() + JumpTableType1Offset, &badEntry, sizeof(badEntry));
	assert(!qualify(img.data(), img.size(), GatherKeyRingDataOffset, SafeForceWakeOffset));
	memcpy(img.data() + JumpTableType1Offset, &entry1, sizeof(entry1));
	assert(qualify(img.data(), img.size(), GatherKeyRingDataOffset, SafeForceWakeOffset));

	// 7. Only engine type 1 requires GT forcewake balance.
	assert(!shouldBalance(0));
	assert(shouldBalance(1));
	assert(!shouldBalance(2));
	assert(!shouldBalance(3));
	assert(!shouldBalance(4));
	assert(!shouldBalance(5));

	puts("tgl_hangwake_policy: ok");
	return 0;
}
