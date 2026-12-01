//
//  kern_tgl_hangwake_policy.hpp
//  WhateverXe
//
//  Byte-validated policy for balancing IntelAccelerator::gatherKeyRingData(type==1)
//  unbalanced GT SafeForceWake release in AppleIntelTGLGraphics 16.0.32.
//

#ifndef kern_tgl_hangwake_policy_hpp
#define kern_tgl_hangwake_policy_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace TGLHangWake {

constexpr size_t GatherKeyRingDataOffset = 0x2DBAC;
constexpr size_t SafeForceWakeOffset     = 0x28C2A;
constexpr size_t MaskSiteOffset          = 0x2DBF4;
constexpr size_t ExitSiteOffset          = 0x2E42A;
constexpr size_t JumpTableOffset         = 0x2E448;
constexpr size_t JumpTableType1Offset    = JumpTableOffset + 4;
constexpr size_t Type1TargetOffset       = 0x2E3D1;
constexpr size_t MinImageSize            = 0x2E460;

constexpr uint32_t EngineTypeUnbalanced  = 1;
constexpr uint32_t ForceWakeMaskGT       = 4;
constexpr int32_t  ExpectedType1Entry    = static_cast<int32_t>(Type1TargetOffset - JumpTableOffset);

// mov ebx, 4 ; lea rcx, [rip + 0x848] (jump table 0x2E448)
inline constexpr uint8_t MaskSiteBytes[12] {
	0xBB, 0x04, 0x00, 0x00, 0x00,
	0x48, 0x8D, 0x0D, 0x48, 0x08, 0x00, 0x00
};

// mov rdi, r12 ; xor esi, esi ; mov edx, ebx ; call SafeForceWake
inline constexpr uint8_t ExitSiteBytes[8] {
	0x4C, 0x89, 0xE7, 0x31, 0xF6, 0x89, 0xDA, 0xE8
};

inline bool qualify(const uint8_t *image, size_t size, size_t gatherOffset, size_t wakeOffset) {
	if (!image || size <= MinImageSize)
		return false;
	if (gatherOffset != GatherKeyRingDataOffset || wakeOffset != SafeForceWakeOffset)
		return false;
	if (memcmp(image + MaskSiteOffset, MaskSiteBytes, sizeof(MaskSiteBytes)) != 0)
		return false;
	if (memcmp(image + ExitSiteOffset, ExitSiteBytes, sizeof(ExitSiteBytes)) != 0)
		return false;
	int32_t entry1 = 0;
	memcpy(&entry1, image + JumpTableType1Offset, sizeof(entry1));
	return entry1 == ExpectedType1Entry;
}

inline bool shouldBalance(uint32_t type) {
	return type == EngineTypeUnbalanced;
}

}  // namespace TGLHangWake

#endif /* kern_tgl_hangwake_policy_hpp */
