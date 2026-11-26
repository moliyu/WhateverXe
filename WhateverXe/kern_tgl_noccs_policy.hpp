// Opt-in -wex-noccs policy for AppleIntelTGLGraphics 16.0.0 (Tahoe 26.7.3).
// Intel TGL/ADL/RPL PRM Vol 14 ("SVSM: Dual Context - Invalidate hang") states
// CCS and RCS must not run in parallel on Gen12 LP. Apple's Info.plist sets
// EnableMultiContext=1 while IntelAccelerator::populateAccelConfig defaults to
// 0 when the key is absent. Double-qualify both the populateAccelConfig lookup
// site and the unique __TEXT,__cstring key before patching the first byte.
#ifndef kern_tgl_noccs_policy_hpp
#define kern_tgl_noccs_policy_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace TGLNoCCS {

constexpr size_t PopulateAccelConfigOffset = 0x270E8;
constexpr size_t LookupSiteOffset = 0x27488;
constexpr size_t LookupSiteNextRipOffset = LookupSiteOffset + 7;
constexpr size_t ExpectedKeyOffset = 0x94AC6;
constexpr size_t TextSegmentSize = 0xC8000;

// 0x27488: leaq 0x6d637(%rip), %rsi
// 0x2748f: movq %r12, %rdi
// 0x27492: xorl %edx, %edx
// 0x27494: callq utilGetProperty<unsigned int>
// 0x27499: andl %ebx, %eax
// 0x2749b: shlq $0x21, %rax
constexpr uint8_t LookupSiteBytes[23] {
	0x48, 0x8D, 0x35, 0x37, 0xD6, 0x06, 0x00,
	0x4C, 0x89, 0xE7,
	0x31, 0xD2,
	0xE8, 0x0D, 0x0C, 0x00, 0x00,
	0x21, 0xD8,
	0x48, 0xC1, 0xE0, 0x21,
};

constexpr size_t KeySize = 19; // "EnableMultiContext\0"
constexpr uint8_t KeyFind[KeySize] {
	'E','n','a','b','l','e','M','u','l','t','i','C','o','n','t','e','x','t','\0'
};
constexpr uint8_t KeyReplace[KeySize] {
	'_','n','a','b','l','e','M','u','l','t','i','C','o','n','t','e','x','t','\0'
};

inline size_t countKeyOccurrences(const uint8_t *image, size_t scanLen) {
	if (!image || scanLen < KeySize) return 0;
	size_t count = 0;
	const size_t limit = scanLen - KeySize;
	for (size_t i = 0; i <= limit; ++i) {
		if (image[i] == KeyFind[0] && memcmp(image + i, KeyFind, KeySize) == 0) {
			++count;
		}
	}
	return count;
}

inline bool qualify(const uint8_t *image, size_t imageSize, size_t populateAccelConfigOffset, size_t &targetOffsetOut) {
	targetOffsetOut = 0;
	if (!image) return false;
	if (populateAccelConfigOffset != PopulateAccelConfigOffset) return false;
	if (imageSize < ExpectedKeyOffset + KeySize) return false;
	if (LookupSiteOffset + sizeof(LookupSiteBytes) > imageSize) return false;
	if (memcmp(image + LookupSiteOffset, LookupSiteBytes, sizeof(LookupSiteBytes)) != 0) return false;

	int32_t disp = 0;
	memcpy(&disp, image + LookupSiteOffset + 3, sizeof(disp));
	const int64_t target = static_cast<int64_t>(LookupSiteNextRipOffset) + static_cast<int64_t>(disp);
	if (target < 0 || static_cast<uint64_t>(target) != ExpectedKeyOffset) return false;

	const size_t targetOffset = static_cast<size_t>(target);
	if (targetOffset + KeySize > imageSize) return false;
	if (memcmp(image + targetOffset, KeyFind, KeySize) != 0) return false;

	const size_t scanLen = imageSize < TextSegmentSize ? imageSize : TextSegmentSize;
	if (countKeyOccurrences(image, scanLen) != 1) return false;

	targetOffsetOut = targetOffset;
	return true;
}

} // namespace TGLNoCCS

#endif
