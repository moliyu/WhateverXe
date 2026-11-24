// Opt-in experiment for the exact Display12 donor's native HDMI mode limit.
// This changes mode admission only: it does not implement HDMI 2.0 SCDC or
// prove that the hardware/sink can light up a high-clock mode.
#ifndef KERN_ADLS_HDMI_LIMIT_HPP
#define KERN_ADLS_HDMI_LIMIT_HPP
#include <stdint.h>
#include <stddef.h>
#include <string.h>
namespace ADLSHDMILimit {
constexpr size_t Function=0x2E232,Site=0x2E76D;
constexpr const char *Symbol="__ZN21AppleIntelFramebuffer13getOnlineInfoEP21AppleIntelDisplayPathPhS2_";
// Native port type == 2, followed by its 300 MHz assignment and branch.
constexpr uint8_t Find[]={0x83,0xF9,0x02,0x75,0x64,0x48,0xFF,0x05,0xBF,0xB2,0x0A,0x00,
    0x48,0xC7,0x83,0x68,0x43,0x00,0x00,0x00,0xA3,0xE1,0x11,0xE9,0xAD,0x02,0x00,0x00};
constexpr uint8_t Replace[]={0x83,0xF9,0x02,0x75,0x64,0x48,0xFF,0x05,0xBF,0xB2,0x0A,0x00,
    0x48,0xC7,0x83,0x68,0x43,0x00,0x00,0x00,0x46,0xC3,0x23,0xE9,0xAD,0x02,0x00,0x00};
static_assert(sizeof(Find)==sizeof(Replace),"In-place donor patch");
inline bool matches(const uint8_t *image,size_t size,size_t function) {
    return image && function==Function && size>Site+sizeof(Find) &&
        !memcmp(image+Site,Find,sizeof(Find));
}
}
#endif
