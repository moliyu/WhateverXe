#include "kern_tgl_noccs_policy.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
	using namespace TGLNoCCS;

	// Build minimal valid __TEXT image covering TextSegmentSize.
	std::vector<uint8_t> img(TextSegmentSize, 0);
	memcpy(img.data() + LookupSiteOffset, LookupSiteBytes, sizeof(LookupSiteBytes));
	memcpy(img.data() + ExpectedKeyOffset, KeyFind, KeySize);

	// 1. Exact valid donor qualifies and resolves exact target offset.
	size_t target = 0;
	assert(qualify(img.data(), img.size(), PopulateAccelConfigOffset, target));
	assert(target == ExpectedKeyOffset);

	// 2. Replacement keeps exact length and NUL terminator; re-qualifying fails closed.
	static_assert(sizeof(KeyFind) == sizeof(KeyReplace), "length mismatch");
	assert(KeyFind[KeySize - 1] == '\0' && KeyReplace[KeySize - 1] == '\0');
	memcpy(img.data() + target, KeyReplace, KeySize);
	assert(!qualify(img.data(), img.size(), PopulateAccelConfigOffset, target));
	memcpy(img.data() + ExpectedKeyOffset, KeyFind, KeySize);

	// 3. Wrong populateAccelConfig symbol offset fails closed.
	assert(!qualify(img.data(), img.size(), PopulateAccelConfigOffset + 4, target));

	// 4. Short image fails closed.
	assert(!qualify(img.data(), ExpectedKeyOffset + KeySize - 1, PopulateAccelConfigOffset, target));

	// 5. Null image fails closed.
	assert(!qualify(nullptr, img.size(), PopulateAccelConfigOffset, target));

	// 6. Mismatched lookup instruction fails closed.
	img[LookupSiteOffset + 12] ^= 0xFF;
	assert(!qualify(img.data(), img.size(), PopulateAccelConfigOffset, target));
	img[LookupSiteOffset + 12] ^= 0xFF;

	// 7. Duplicate key string anywhere in __TEXT fails closed.
	memcpy(img.data() + 0x91000, KeyFind, KeySize);
	assert(!qualify(img.data(), img.size(), PopulateAccelConfigOffset, target));
	memset(img.data() + 0x91000, 0, KeySize);

	// 8. Image larger than TextSegmentSize still scans cleanly without reading past __TEXT.
	std::vector<uint8_t> big(TextSegmentSize + 0x20000, 0);
	memcpy(big.data() + LookupSiteOffset, LookupSiteBytes, sizeof(LookupSiteBytes));
	memcpy(big.data() + ExpectedKeyOffset, KeyFind, KeySize);
	assert(qualify(big.data(), big.size(), PopulateAccelConfigOffset, target));
	assert(target == ExpectedKeyOffset);

	puts("tgl_noccs_policy: ok");
	return 0;
}
