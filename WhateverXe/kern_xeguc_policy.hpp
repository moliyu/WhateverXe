//
//  kern_xeguc_policy.hpp
//  WhateverXe
//
//  Pure policy helpers for cooperating with an external XeGuC.kext (GuC 70
//  firmware scheduler, SLPC, GuC RC6) when -disablegfxfirmware is absent.
//  When -disablegfxfirmware is present or XeGuC is absent/Off, every helper
//  preserves the stock host-scheduler behavior unchanged.
//

#ifndef kern_xeguc_policy_hpp
#define kern_xeguc_policy_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace XEGUC {

inline bool statusActive(const char *status, bool disableGfxFirmware) {
	if (disableGfxFirmware || !status || !status[0])
		return false;
	return strncmp(status, "Off", 3) != 0;
}

inline bool shouldInstallHostRPS(bool disableGfxFirmware, bool xegucMode, bool xegucNoSlpc, bool noHostRps) {
	if (noHostRps)
		return false;
	return disableGfxFirmware || (xegucMode && xegucNoSlpc);
}

inline bool shouldEnableFBIRQ(bool disableGfxFirmware, bool xegucMode) {
	return disableGfxFirmware || xegucMode;
}

inline size_t semaphoreRouteCount(bool xegucMode, size_t totalRoutes) {
	if (xegucMode && totalRoutes > 2)
		return 2;
	return totalRoutes;
}

inline unsigned buildContextBatch(uint32_t out[32], bool guc70) {
	out[0] = 0;
	out[1] = 0;
	out[2] = 0x7304; out[3] = 0x02000200;
	out[4] = 0x6604; out[5] = 0xE0040000;
	out[6] = 0xE4F4; out[7] = 0x40004000;
	unsigned nb = 8;
	if (guc70) {
		out[nb++] = 0x20E0; out[nb++] = 0x40004000; // FF_SLICE_CS_CHICKEN1 per-context preemption
		out[nb++] = 0x2580; out[nb++] = 0x00060002; // CS_CHICKEN1 GPGPU thread-group preemption
		out[nb++] = 0xE18C; out[nb++] = 0x80008000; // GEN10_SAMPLER_MODE ENABLE_SMALLPL
		out[nb++] = 0x7018; out[nb++] = 0x20002000; // HIZ_CHICKEN Wa_1806527549
		out[nb++] = 0x7300; out[nb++] = 0x00400040; // COMMON_SLICE_CHICKEN4 Wa_1606376872
		out[nb++] = 0x20D8; out[nb++] = 0x00400040; // GEN12_CS_DEBUG_MODE2 Wa_18022495364
	}
	out[1] = 0x11000000u | (nb - 3u); // MI_LOAD_REGISTER_IMM
	if (guc70)
		out[nb++] = 0x04000001u; // MI_ARB_ON_OFF | MI_ARB_ENABLE
	out[nb++] = 0x05000000u;     // MI_BATCH_BUFFER_END
	return nb;
}

}  // namespace XEGUC

#endif /* kern_xeguc_policy_hpp */
