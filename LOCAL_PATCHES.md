# Local Patches (`local/0.8.7-xeguc`)

This branch is based on upstream **WhateverXe 0.8.7** (`9092eb4`) and collects opt-in patches developed and tested on an **Alder Lake-S desktop (i7-12700K, Intel UHD Graphics 770 `0x4680`, macOS 26.7.3 Tahoe `25G342`, Graphics `0.4.6`, `MacPro7,1` SMBIOS, dual display: 4K@60Hz HDMI + 1080p@60Hz DP-VGA)**.

All behavioral patches are **opt-in via boot-args** (defaulting to stock upstream behavior unless enabled) except the external `XeGuC` cooperation hook, which activates only when `XeGuC.kext` is loaded without `-disablegfxfirmware`.

## 1. Active with `XeGuC` (GuC 70 Firmware Scheduler)

| Boot-arg / Feature | Commit | Purpose | IORegistry Telemetry |
|---|---|---|---|
| *(auto when `XeGuC` is present)* | `0c8a626` | Cooperates with external [`XeGuC`](https://github.com/moliyu/XeGuC/tree/local/0.1.0-sync-a560cc9) firmware scheduler while keeping `-disablegfxfirmware` host-scheduler mode intact. | `WEXXeGuCSeen` |
| `-wex-tgl-no-posh` | `320ae85` | Disables POSH/POCS pairing on runtime RCS contexts (`0xB0BC0`: `0x1C -> 0x0C`, keeping startup/golden `0xB09A4` intact) and clears/repairs LRC POSH fields (`CTX_CTRL` bit 4, `POSH_LRCA`) on `initWithOptions` and `beginReset` (also called by `XeGuC`'s `g15E7Fix`). | `TGLPOSHOff`, `TGLPOSHRepairReady`, `TGLPOSHRepairLive` |
| `-wex-hdmi-clock600` | `d2dbb37` | Raises ADL-S HDMI mode pixel-clock admission limit from 300 MHz to 600 MHz (for 4K@60Hz HDMI output). | `WEXHDMIClock600Ready` |
| `-wex-hdmi-scdc` | `d6da34b` | Parses HF-VSDB and performs HDMI 2.0 SCDC scrambling + 1/40 clock setup (`0x54:0x20 = 0x03`, `TRANS_DDI_FUNC_CTL` bit 0 & bit 4) when pixel clock > 340 MHz, clearing on display sleep. Fixes 4K HDMI black screen after deep display sleep. | `WEXHDMISCDCReady`, `TGLHDMISCDCLive` |
| `-wex-tgl-wake-hpd-filter` | `508c20d` | Filters transient Doze/Wake HPD pulses on connected ports and retries DP D0 / HPD up to 350 ms so slow active DP-VGA adapters settle cleanly on wake. | `TGLWakeHPDFilterReady`, `TGLWakeHPDFilterDPReady`, `TGLWakeHPDLive` |
| `-wex-gva-imac20` / `-wex-gva-imac20-dec` | `4d4f56c`, `2a95dce` | Narrowly overrides `board-id` (`MacPro7,1` -> `iMac20,1`) only for signed Apple `VTDecoderXPCService` (and `VTEncoderXPCService` with `-wex-gva-imac20`), enabling H.264/HEVC 8/10-bit hardware decode and H.264 hardware encode while keeping `MacPro7,1` SMBIOS and native AGDP. | `WEXGVABoardSpoofReady`, `WEXGVABoardSpoofMode`, `WEXGVABoardSpoofHits` |
| `-wex-tglva-pitch-fix` | `a3cd32f` | Works around the double-`SurfacePitch` relocation bug in `AppleIntelTGLGraphicsVADriver` (`MhwStateHeapG12::SetSurfaceState` leaving `(dwPitch - 1) << 3` in `MEDIA_SURFACE_STATE` DW2[20:3] before PatchList `patchOp=1`/`shift=3`, which kernel `patch_codechal_command_buffer` adds onto). Fixes `h264.gva` rate control, blurry text, and static-frame flicker without touching decode/PAK `MFX_SURFACE_STATE` entries. (See [WhateverXe#235](https://github.com/b00t0x/WhateverXe/issues/235).) | `WEXTGLVAPitchFixReady`, `WEXTGLVAPitchFixHits` |
| `-wex-hevc-enc` | *(local)* | Opt-in IORegistry admission (`IOGVAHEVCEncode="2"`, `IOGVACodec="Gen11"`) for paired userland `XeHEVCEncoder` (`/Library/GPUBundles/AppleIntelICLGraphicsVADriver.bundle`) enabling HuC-free Gen12 HEVC VDEnc+HCP hardware encode via `VTEncoderXPCService` / `AppleGVAHEVCEncoder`. Zero extra Lilu trampolines. | `WEXHEVCEncRequested`, `WEXHEVCEncReady` |
| `-wex-fix-menubar` | `d5dfcf7` | Memory-only AppKit shared-cache patch (`NSStatusItemReplicantImageView allowsVibrancy` and `_redrawReplicantSnapshot:sourceView:`) for macOS 26.7.3 Tahoe dual-display unfocused third-party menu bar icons disappearing / double-dimming. | `WEXMenuBarFixReady`, `WEXMenuBarFixHits` |

## 2. Host-Scheduler (`-disablegfxfirmware`) Patches

These are kept intact on this branch for host-scheduler fallback (`-disablegfxfirmware`):

| Boot-arg | Commit | Purpose |
|---|---|---|
| `-wex-tgl-gpurec` | `d2dbb37` | Port of register-only RCS/CCS shared-domain recovery in `resetGraphicsEngine` (from #109). |
| `-wex-tgl-rcs-replay-trace` | `4af2e7d` | Opt-in diagnostics tracing RCS reset / replay / `eventTimeout`. |
| *(RCS stamp completion)* | `995c255` | Extends 0.8.3+ single bounded post-reset stamp completion from `engine == 2 (BCS)` to `engine == 0 || 2 (RCS/BCS)`. |
| `-wex-noccs` | `3905b78` | Disables `EnableMultiContext` (CCS) in `AppleIntelTGLGraphics`, routing Metal compute back to RCS to avoid CCS/RCS co-hangs (#163). |
| `-wex-tgl-hangwake`, `-wex-tgl-orphanstamp` | `eeb1d4e` | Fixes `gatherKeyRingData` type-1 forcewake imbalance (#171), adds `TGLRC6Live` telemetry, and adds guarded orphan-stamp completion. |
| `-wex-tgl-domain-restore` | `320ae85` | Snapshots render-domain registers (`0x2050`, `0x2054`, `0x20B4`) at boot and restores them after render-domain `GDRST`. |
| `-wex-tgl-prefer-3d-blit`, `-wex-tgl-push-diag` | `ff7ad04` | Routes auto-selected 3D-capable small blits to RCS and adds `submitToRing` panic queue/dependency diagnostics (#40). |

## Current Daily `boot-args` (with `XeGuC`)

```text
keepsyms=1 -allow3d -igfxdvmt ctrsmt=full -wex-hdmi-clock600 -wex-hdmi-scdc -wex-tgl-wake-hpd-filter -wex-gva-imac20 -wex-fix-menubar -wex-tglva-pitch-fix -wex-tgl-no-posh
```
