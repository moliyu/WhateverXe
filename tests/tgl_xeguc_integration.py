#!/usr/bin/env python3
"""Verify XeGuC firmware-mode cooperation policy and host-mode preservation."""
from pathlib import Path
import subprocess, tempfile

root = Path(__file__).resolve().parents[1]
xe = (root / "WhateverXe/kern_xe.cpp").read_text()

# Ensure stock host-mode arrays and gates remain intact.
assert 'const uint8_t ffDopReplace[] {0xBA,2,0,3,0,0x89,0x90,0xEC,0x20,0,0,0xBA,0,0,1,0,0x90};' in xe
assert 'const uint8_t ffDopReplaceGuC[] {0xBA,3,0,3,0,0x89,0x90,0xEC,0x20,0,0,0xBA,1,0,1,0,0x90};' in xe
assert 'if (checkKernelArgument("-disablegfxfirmware")) {' in xe
assert 'WEXXeGuCSched4' in xe and 'WEXXeGuCFBGFMPPFM' in xe and 'WEXXeGuCWaitFB' in xe and 'WEXXeGuCGtWa' in xe

code = r'''
#include <cassert>
#include <cstring>
#include "kern_xeguc_policy.hpp"

int main() {
    // statusActive
    assert(!XEGUC::statusActive(nullptr, false));
    assert(!XEGUC::statusActive("", false));
    assert(!XEGUC::statusActive("Off (-disablegfxfirmware)", false));
    assert(!XEGUC::statusActive("Loaded", true));
    assert(XEGUC::statusActive("Loaded", false));
    assert(XEGUC::statusActive("Armed", false));
    assert(XEGUC::statusActive("Swapped70 70.49.5 (wait 0 ms)", false));

    // shouldInstallHostRPS
    assert(XEGUC::shouldInstallHostRPS(true, false, false, false));
    assert(!XEGUC::shouldInstallHostRPS(true, false, false, true));
    assert(!XEGUC::shouldInstallHostRPS(false, true, false, false));  // SLPC owns frequency
    assert(XEGUC::shouldInstallHostRPS(false, true, true, false));    // -xeguc-noslpc falls back to HostRPS
    assert(!XEGUC::shouldInstallHostRPS(false, true, true, true));    // -wex-no-host-rps overrides
    assert(!XEGUC::shouldInstallHostRPS(false, false, false, false));

    // shouldEnableFBIRQ
    assert(XEGUC::shouldEnableFBIRQ(true, false));
    assert(XEGUC::shouldEnableFBIRQ(false, true));
    assert(!XEGUC::shouldEnableFBIRQ(false, false));

    // semaphoreRouteCount
    assert(XEGUC::semaphoreRouteCount(false, 4) == 4);
    assert(XEGUC::semaphoreRouteCount(true, 4) == 2);
    assert(XEGUC::semaphoreRouteCount(true, 1) == 1);

    // buildContextBatch: host mode matches stock 9-word batch verbatim
    uint32_t hostBatch[32] {};
    const uint32_t expectedHost[9] {0, 0x11000005u, 0x7304u, 0x02000200u, 0x6604u, 0xE0040000u, 0xE4F4u, 0x40004000u, 0x05000000u};
    assert(XEGUC::buildContextBatch(hostBatch, false) == 9);
    assert(memcmp(hostBatch, expectedHost, sizeof(expectedHost)) == 0);

    // buildContextBatch: GuC 70 mode adds 6 WA pairs + MI_ARB_ON_OFF + MI_BATCH_BUFFER_END
    uint32_t gucBatch[32] {};
    const unsigned nb = XEGUC::buildContextBatch(gucBatch, true);
    assert(nb == 22);
    assert(gucBatch[1] == (0x11000000u | 17u));
    assert(gucBatch[8] == 0x20E0u && gucBatch[9] == 0x40004000u);
    assert(gucBatch[10] == 0x2580u && gucBatch[11] == 0x00060002u);
    assert(gucBatch[18] == 0x20D8u && gucBatch[19] == 0x00400040u);
    assert(gucBatch[20] == 0x04000001u);
    assert(gucBatch[21] == 0x05000000u);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as td:
    src = Path(td) / "test.cpp"
    exe = Path(td) / "test"
    src.write_text(code)
    subprocess.run(["xcrun", "clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root / "WhateverXe"), str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("tgl_xeguc_integration: PASS")
