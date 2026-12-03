#include "kern_tgl_hdmi_scdc.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <deque>
#include <utility>
#include <vector>

namespace {

struct MockGmbusIO {
	std::deque<uint32_t> gmbus2Seq;
	uint32_t gmbus3Read {0};
	uint32_t defaultGmbus2 {0};
	std::vector<std::pair<uint32_t, uint32_t>> writes;
	uint32_t totalDelayUs {0};

	uint32_t read32(uint32_t reg) {
		if (reg == TGLHDMISCDC::RegGmbus2) {
			if (!gmbus2Seq.empty()) {
				uint32_t v = gmbus2Seq.front();
				gmbus2Seq.pop_front();
				return v;
			}
			return defaultGmbus2;
		}
		if (reg == TGLHDMISCDC::RegGmbus3) return gmbus3Read;
		return 0;
	}

	void write32(uint32_t reg, uint32_t val) {
		writes.emplace_back(reg, val);
	}

	void delayUs(uint32_t us) {
		totalDelayUs += us;
	}
};

void fixChecksum(uint8_t block[128]) {
	uint8_t sum = 0;
	for (size_t i = 0; i < 127; ++i) sum = static_cast<uint8_t>(sum + block[i]);
	block[127] = static_cast<uint8_t>(0U - sum);
}

} // namespace

int main() {
	using namespace TGLHDMISCDC;

	// 1. Real 4K HDMI 2.0 monitor CTA-861 extension (TXD 0x5304, HF-VSDB 600MHz + SCDC_Present)
	{
		uint8_t realExt[128] = {
			0x02, 0x03, 0x50, 0xF1, 0x59, 0x01, 0x60, 0x00, 0x00, 0x00, 0x10, 0x00, 0x04, 0x03, 0x02, 0x13,
			0x1F, 0x00, 0x00, 0x00, 0x00, 0x5A, 0x59, 0x00, 0x00, 0x00, 0x1D, 0x1E, 0x61, 0x12, 0x23, 0x09,
			0x7F, 0x07, 0x83, 0x01, 0x00, 0x00, 0x6A, 0x03, 0x0C, 0x00, 0x10, 0x00, 0x38, 0x78, 0x20, 0x00,
			0x00, 0x67, 0xD8, 0x5D, 0xC4, 0x01, 0x78, 0x80, 0x03, 0xE3, 0x05, 0xE3, 0x01, 0xE2, 0x0F, 0x17,
			0xE6, 0x06, 0x07, 0x01, 0x61, 0x60, 0x11, 0x68, 0x1A, 0x00, 0x00, 0x01, 0x01, 0x30, 0x3C, 0xE6,
			0x56, 0x5E, 0x00, 0xA0, 0xA0, 0xA0, 0x29, 0x50, 0x30, 0x20, 0x35, 0x00, 0x00, 0x00, 0x00, 0x00,
			0x00, 0x1E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x49
		};
		SinkCaps caps;
		assert(parseCtaExtension(realExt, sizeof(realExt), caps));
		assert(caps.foundHfVsdb);
		assert(caps.scdcPresent);
		assert(!caps.rrCapable);
		assert(!caps.lte340Scramble);
		assert(caps.version == 1);
		assert(caps.maxTmdsMHz == 600);
		assert(caps.flagsByte == 0x80);

		// Corrupt checksum -> fail closed
		realExt[127] ^= 0x01;
		assert(!parseCtaExtension(realExt, sizeof(realExt), caps));
		assert(!caps.scdcPresent);
		realExt[127] ^= 0x01;

		// Clear SCDC_Present bit in HF-VSDB (byte 55 = 0x80 -> 0x00)
		realExt[55] = 0x00;
		fixChecksum(realExt);
		assert(parseCtaExtension(realExt, sizeof(realExt), caps));
		assert(caps.foundHfVsdb);
		assert(!caps.scdcPresent);
	}

	// 2. HDMI 1.4-only CTA extension (no HF-VSDB)
	{
		uint8_t hdmi14[128] {};
		hdmi14[0] = 0x02;
		hdmi14[1] = 0x03;
		hdmi14[2] = 0x0C; // 8 bytes of data blocks
		hdmi14[4] = 0x67; // Vendor-specific, len 7
		hdmi14[5] = 0x03; hdmi14[6] = 0x0C; hdmi14[7] = 0x00; // HDMI 1.4 OUI
		fixChecksum(hdmi14);
		SinkCaps caps;
		assert(!parseCtaExtension(hdmi14, sizeof(hdmi14), caps));
		assert(!caps.foundHfVsdb && !caps.scdcPresent);
	}

	// 3. Threshold & TRANS_DDI_FUNC_CTL policy
	{
		assert(!needsHighRateScdc(148500000ULL, true));
		assert(!needsHighRateScdc(340000000ULL, true));
		assert(needsHighRateScdc(340001000ULL, true));
		assert(needsHighRateScdc(533280000ULL, true));
		assert(needsHighRateScdc(594000000ULL, true));
		assert(!needsHighRateScdc(533280000ULL, false));
		assert(!needsHighRateScdc(700000000ULL, true));

		// HDMI mode (bits 26:24 == 0)
		assert(applyTransDdiBits(0xA0010302U, true)  == 0xA0010313U);
		assert(applyTransDdiBits(0xA0010313U, false) == 0xA0010302U);
		// DVI mode (bits 26:24 == 1) and DP SST (bits 26:24 == 2) untouched
		assert(applyTransDdiBits(0x81000000U, true) == 0x81000000U);
		assert(applyTransDdiBits(0x82000000U, true) == 0x82000000U);
	}

	// 4. GMBUS SCDC write happy path (reg 0x20 = 0x03 on pin 9)
	{
		MockGmbusIO io;
		io.gmbus2Seq = {
			Gmbus2InUse,                     // acquireInUse succeeds
			Gmbus2Active,                    // waitEvent poll 1: still active
			Gmbus2HwWaitPhase | Gmbus2Active,// waitEvent poll 2: ACK + HW_WAIT_PHASE
			Gmbus2Active,                    // waitIdle poll 1: still stopping
			0U                               // waitIdle poll 2: idle
		};
		uint32_t tries = 0, lastSt = 0;
		const Status st = writeByteWithRetry(io, 9, ScdcRegTmdsConfig, ScdcTmdsHighRateEnable, 3, tries, lastSt);
		assert(st == StatusOk);
		assert(tries == 1);

		bool sawGmbus0Pin = false, sawGmbus3Data = false, sawGmbus1Cmd = false, sawStop = false, sawRelease = false;
		for (const auto &w : io.writes) {
			if (w.first == RegGmbus0 && w.second == 9U) sawGmbus0Pin = true;
			if (w.first == RegGmbus3 && w.second == 0x0320U) sawGmbus3Data = true;
			if (w.first == RegGmbus1 && w.second == 0x420200A8U) sawGmbus1Cmd = true;
			if (w.first == RegGmbus1 && w.second == 0x48000000U) sawStop = true;
			if (w.first == RegGmbus2 && w.second == Gmbus2InUse) sawRelease = true;
		}
		assert(sawGmbus0Pin && sawGmbus3Data && sawGmbus1Cmd && sawStop && sawRelease);
		assert(io.writes.back().first == RegGmbus2 && io.writes.back().second == Gmbus2InUse);
	}

	// 5. GMBUS SCDC write retries once after NAK and succeeds on attempt 2
	{
		MockGmbusIO io;
		io.gmbus2Seq = {
			Gmbus2InUse,        // acquire
			Gmbus2Satoer,       // attempt 1 NAK
			0U,                 // attempt 1 waitIdle
			Gmbus2HwWaitPhase,  // attempt 2 ACK
			0U                  // attempt 2 waitIdle
		};
		uint32_t tries = 0, lastSt = 0;
		const Status st = writeByteWithRetry(io, 9, ScdcRegTmdsConfig, ScdcTmdsHighRateEnable, 5, tries, lastSt);
		assert(st == StatusOk);
		assert(tries == 2);
		assert(io.totalDelayUs >= RetryDelayUs);
		assert(io.writes.back().first == RegGmbus2 && io.writes.back().second == Gmbus2InUse);
	}

	// 6. GMBUS SCDC write fails closed on persistent NAK and releases INUSE
	{
		MockGmbusIO io;
		io.gmbus2Seq = {
			Gmbus2InUse,
			Gmbus2Satoer, 0U,
			Gmbus2Satoer, 0U,
			Gmbus2Satoer, 0U
		};
		uint32_t tries = 0, lastSt = 0;
		const Status st = writeByteWithRetry(io, 9, ScdcRegTmdsConfig, ScdcTmdsHighRateEnable, 3, tries, lastSt);
		assert(st == StatusNak);
		assert(tries == 3);
		assert(io.writes.back().first == RegGmbus2 && io.writes.back().second == Gmbus2InUse);
	}

	// 7. Dead BAR (0xFFFFFFFF) fails immediately without writing anything
	{
		MockGmbusIO io;
		io.defaultGmbus2 = 0xFFFFFFFFU;
		uint32_t tries = 0, lastSt = 0;
		const Status st = writeByteWithRetry(io, 9, ScdcRegTmdsConfig, ScdcTmdsHighRateEnable, 3, tries, lastSt);
		assert(st == StatusDeadBar);
		assert(tries == 0);
		assert(io.writes.empty());
	}

	// 8. Busy INUSE fails closed without releasing another owner's INUSE
	{
		MockGmbusIO io;
		io.defaultGmbus2 = 0U; // bit 15 never set -> owned by someone else
		uint32_t tries = 0, lastSt = 0;
		const Status st = writeByteWithRetry(io, 9, ScdcRegTmdsConfig, ScdcTmdsHighRateEnable, 3, tries, lastSt);
		assert(st == StatusBusy);
		assert(tries == 0);
		assert(io.writes.empty());
	}

	// 9. GMBUS SCDC indexed read (reg 0x40 -> 0x0F)
	{
		MockGmbusIO io;
		io.gmbus3Read = 0x0000000FU;
		io.gmbus2Seq = {
			Gmbus2InUse,
			Gmbus2HwRdy,
			Gmbus2HwWaitPhase,
			0U
		};
		uint8_t val = 0;
		uint32_t lastSt = 0;
		const Status st = readByteWithRetry(io, 9, ScdcRegStatusFlags0, val, 2, lastSt);
		assert(st == StatusOk);
		assert(val == 0x0FU);
		bool sawIndexedReadCmd = false;
		for (const auto &w : io.writes) {
			if (w.first == RegGmbus1 && w.second == 0x460140A9U) sawIndexedReadCmd = true;
		}
		assert(sawIndexedReadCmd);
		assert(io.writes.back().first == RegGmbus2 && io.writes.back().second == Gmbus2InUse);
	}

	std::printf("tgl_hdmi_scdc: all assertions passed\n");
	return 0;
}
