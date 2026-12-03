// Opt-in HDMI 2.0 SCDC (>340 MHz scrambling + 1/40 TMDS bit clock ratio) for ADL-S.
// Pure policy, CTA-861 HF-VSDB parser, TRANS_DDI_FUNC_CTL bit helper, and bounded
// Intel Gen12 GMBUS transfer state machine (Linux v6.12 intel_gmbus.c / intel_ddi.c).
// Fail-closed: if sink does not advertise SCDC_Present or does not ACK 0x54, native
// unscrambled LightUpTMDS behavior is preserved untouched.
#ifndef KERN_TGL_HDMI_SCDC_HPP
#define KERN_TGL_HDMI_SCDC_HPP

#include <stddef.h>
#include <stdint.h>

namespace TGLHDMISCDC {

constexpr uint64_t HighRateThresholdHz = 340000000ULL;
constexpr uint64_t MaxSanityClockHz    = 650000000ULL;

// TRANS_DDI_FUNC_CTL (0x60400 + 0x1000 * pipe) HDMI 2.0 bits (Intel PRM / i915_reg.h).
constexpr uint32_t TransDdiModeMask         = 7U << 24;
constexpr uint32_t TransDdiModeHDMI         = 0U << 24;
constexpr uint32_t TransDdiHighTmdsRateBit  = 1U << 4; // 1/40 TMDS bit clock ratio
constexpr uint32_t TransDdiScramblingBit    = 1U << 0; // HDMI 2.0 scrambling
constexpr uint32_t TransDdiScdcMask         = TransDdiHighTmdsRateBit | TransDdiScramblingBit;

// HDMI 2.0 SCDC 7-bit I2C slave address and register offsets.
constexpr uint8_t ScdcI2CAddr7              = 0x54U;
constexpr uint8_t ScdcRegSinkVersion        = 0x01U;
constexpr uint8_t ScdcRegTmdsConfig         = 0x20U;
constexpr uint8_t ScdcRegScramblerStatus    = 0x21U;
constexpr uint8_t ScdcRegStatusFlags0       = 0x40U;
constexpr uint8_t ScdcTmdsHighRateEnable    = 0x03U; // bit0=Scrambling_Enable | bit1=TMDS_Bit_Clock_Ratio(1/40)
constexpr uint8_t ScdcTmdsDisable           = 0x00U;

// Gen12 PCH GMBUS MMIO registers.
constexpr uint32_t RegGmbus0                = 0xC5100U;
constexpr uint32_t RegGmbus1                = 0xC5104U;
constexpr uint32_t RegGmbus2                = 0xC5108U;
constexpr uint32_t RegGmbus3                = 0xC510CU;
constexpr uint32_t RegGmbus4                = 0xC5110U;
constexpr uint32_t RegGmbus5                = 0xC5120U;
constexpr uint32_t MinBarSize               = 0xC5124U;

constexpr uint32_t Gmbus1SwClrInt           = 1U << 31;
constexpr uint32_t Gmbus1SwRdy              = 1U << 30;
constexpr uint32_t Gmbus1CycleWait          = 1U << 25;
constexpr uint32_t Gmbus1CycleIndex         = 2U << 25;
constexpr uint32_t Gmbus1CycleStop          = 4U << 25;
constexpr uint32_t Gmbus1ByteCountShift     = 16U;
constexpr uint32_t Gmbus1SlaveIndexShift    = 8U;
constexpr uint32_t Gmbus1SlaveAddrShift     = 1U;
constexpr uint32_t Gmbus1SlaveRead          = 1U;

constexpr uint32_t Gmbus2InUse              = 1U << 15;
constexpr uint32_t Gmbus2HwWaitPhase        = 1U << 14;
constexpr uint32_t Gmbus2HwRdy              = 1U << 11;
constexpr uint32_t Gmbus2Satoer             = 1U << 10;
constexpr uint32_t Gmbus2Active             = 1U << 9;

constexpr uint32_t MaxAcquirePolls          = 200U; // 200 * 100us = 20ms max
constexpr uint32_t AcquirePollUs            = 100U;
constexpr uint32_t MaxEventPolls            = 200U; // 200 * 50us  = 10ms max
constexpr uint32_t MaxIdlePolls             = 100U; // 100 * 50us  = 5ms max
constexpr uint32_t EventPollUs              = 50U;
constexpr uint32_t RetryDelayUs             = 2000U;
constexpr uint32_t PostEnableSettleUs       = 2000U; // HDMI 2.0 spec: min 1ms after TMDS_Config write

constexpr uint32_t LiveSchemaVersion        = 1U;
constexpr size_t   LiveWords                = 24U;

enum Status : uint32_t {
	StatusOk      = 0,
	StatusBusy    = 1,
	StatusNak     = 2,
	StatusTimeout = 3,
	StatusBadArgs = 4,
	StatusDeadBar = 5
};

struct SinkCaps {
	bool foundHfVsdb {false};
	bool scdcPresent {false};
	bool rrCapable {false};
	bool lte340Scramble {false};
	uint8_t version {0};
	uint8_t flagsByte {0};
	uint32_t maxTmdsMHz {0};
};

inline bool validEdidChecksum(const uint8_t *block, size_t len) {
	if (!block || len < 128U) return false;
	uint8_t sum = 0;
	for (size_t i = 0; i < 128U; ++i) sum = static_cast<uint8_t>(sum + block[i]);
	return sum == 0U;
}

// Parse CTA-861 EDID extension block (128 bytes) for HDMI Forum VSDB (OUI C4-5D-D8).
inline bool parseCtaExtension(const uint8_t *block, size_t len, SinkCaps &out) {
	out = {};
	if (!validEdidChecksum(block, len)) return false;
	if (block[0] != 0x02U || block[1] < 0x03U) return false;
	const size_t dtdOffset = block[2];
	if (dtdOffset < 4U || dtdOffset > 127U) return false;

	size_t pos = 4U;
	while (pos < dtdOffset) {
		const uint8_t header = block[pos];
		const uint8_t tag = static_cast<uint8_t>((header >> 5) & 0x07U);
		const size_t dblen = static_cast<size_t>(header & 0x1FU);
		if (pos + 1U + dblen > dtdOffset) break;

		if (tag == 3U && dblen >= 6U) {
			const uint8_t *p = block + pos + 1U;
			// IEEE OUI 0xC45DD8 stored little-endian: D8 5D C4.
			if (p[0] == 0xD8U && p[1] == 0x5DU && p[2] == 0xC4U && p[3] >= 1U) {
				out.foundHfVsdb    = true;
				out.version        = p[3];
				out.maxTmdsMHz     = static_cast<uint32_t>(p[4]) * 5U;
				out.flagsByte      = p[5];
				out.scdcPresent    = (p[5] & 0x80U) != 0U;
				out.rrCapable      = (p[5] & 0x40U) != 0U;
				out.lte340Scramble = (p[5] & 0x08U) != 0U;
				return true;
			}
		}
		pos += 1U + dblen;
	}
	return false;
}

inline bool needsHighRateScdc(uint64_t pixelClockHz, bool scdcPresent) {
	return scdcPresent && pixelClockHz > HighRateThresholdHz && pixelClockHz <= MaxSanityClockHz;
}

inline uint32_t applyTransDdiBits(uint32_t regVal, bool enableHighRate) {
	// Never mutate non-HDMI (DVI/DP/MST) transcoder mode values.
	if ((regVal & TransDdiModeMask) != TransDdiModeHDMI) return regVal;
	return enableHighRate ? ((regVal & ~TransDdiScdcMask) | TransDdiScdcMask)
	                      : (regVal & ~TransDdiScdcMask);
}

inline bool validGmbusPin(uint32_t pin) {
	return pin >= 1U && pin <= 15U;
}

template <class IO>
inline void resetBus(IO &io) {
	io.write32(RegGmbus1, Gmbus1SwClrInt);
	io.write32(RegGmbus1, 0U);
	io.write32(RegGmbus4, 0U);
	io.write32(RegGmbus5, 0U);
}

template <class IO>
inline Status acquireInUse(IO &io, uint32_t &lastStatus) {
	for (uint32_t i = 0; i < MaxAcquirePolls; ++i) {
		const uint32_t st = io.read32(RegGmbus2);
		lastStatus = st;
		if (st == 0xFFFFFFFFU) return StatusDeadBar;
		if ((st & Gmbus2InUse) != 0U) return StatusOk;
		io.delayUs(AcquirePollUs);
	}
	return StatusBusy;
}

template <class IO>
inline void releaseInUse(IO &io) {
	io.write32(RegGmbus0, 0U);
	io.write32(RegGmbus2, Gmbus2InUse);
}

template <class IO>
inline bool waitIdle(IO &io, uint32_t &lastStatus) {
	for (uint32_t i = 0; i < MaxIdlePolls; ++i) {
		const uint32_t st = io.read32(RegGmbus2);
		lastStatus = st;
		if (st == 0xFFFFFFFFU) return false;
		if ((st & Gmbus2Active) == 0U) return true;
		io.delayUs(EventPollUs);
	}
	return false;
}

template <class IO>
inline Status waitEvent(IO &io, uint32_t wantBit, uint32_t &lastStatus) {
	for (uint32_t i = 0; i < MaxEventPolls; ++i) {
		const uint32_t st = io.read32(RegGmbus2);
		lastStatus = st;
		if (st == 0xFFFFFFFFU) return StatusDeadBar;
		if ((st & Gmbus2Satoer) != 0U) return StatusNak;
		if ((st & wantBit) != 0U) return StatusOk;
		io.delayUs(EventPollUs);
	}
	return StatusTimeout;
}

// Single 2-byte I2C write [reg, val] to 7-bit 0x54 (caller holds GMBUS2.INUSE).
template <class IO>
inline Status writeByteLocked(IO &io, uint32_t pin, uint8_t reg, uint8_t val, uint32_t &lastStatus) {
	if (!validGmbusPin(pin)) return StatusBadArgs;
	resetBus(io);
	io.write32(RegGmbus0, pin); // 100 kHz, selected pin
	io.write32(RegGmbus3, static_cast<uint32_t>(reg) | (static_cast<uint32_t>(val) << 8));
	const uint32_t cmd = Gmbus1SwRdy | Gmbus1CycleWait | (2U << Gmbus1ByteCountShift) |
	                     (static_cast<uint32_t>(ScdcI2CAddr7) << Gmbus1SlaveAddrShift);
	io.write32(RegGmbus1, cmd);

	const Status st = waitEvent(io, Gmbus2HwWaitPhase, lastStatus);
	if (st == StatusOk) {
		io.write32(RegGmbus1, Gmbus1SwRdy | Gmbus1CycleStop);
		(void)waitIdle(io, lastStatus);
		io.write32(RegGmbus0, 0U);
		return StatusOk;
	}
	if (st == StatusNak) (void)waitIdle(io, lastStatus);
	resetBus(io);
	io.write32(RegGmbus0, 0U);
	return st;
}

// Single indexed 1-byte I2C read from [reg] on 7-bit 0x54 (caller holds GMBUS2.INUSE).
template <class IO>
inline Status readByteLocked(IO &io, uint32_t pin, uint8_t reg, uint8_t &outVal, uint32_t &lastStatus) {
	outVal = 0U;
	if (!validGmbusPin(pin)) return StatusBadArgs;
	resetBus(io);
	io.write32(RegGmbus0, pin);
	const uint32_t cmd = Gmbus1SwRdy | Gmbus1CycleIndex | Gmbus1CycleWait |
	                     (1U << Gmbus1ByteCountShift) |
	                     (static_cast<uint32_t>(reg) << Gmbus1SlaveIndexShift) |
	                     (static_cast<uint32_t>(ScdcI2CAddr7) << Gmbus1SlaveAddrShift) |
	                     Gmbus1SlaveRead;
	io.write32(RegGmbus1, cmd);

	Status st = waitEvent(io, Gmbus2HwRdy, lastStatus);
	if (st != StatusOk) {
		if (st == StatusNak) (void)waitIdle(io, lastStatus);
		resetBus(io);
		io.write32(RegGmbus0, 0U);
		return st;
	}
	outVal = static_cast<uint8_t>(io.read32(RegGmbus3) & 0xFFU);

	st = waitEvent(io, Gmbus2HwWaitPhase, lastStatus);
	if (st == StatusOk) {
		io.write32(RegGmbus1, Gmbus1SwRdy | Gmbus1CycleStop);
		(void)waitIdle(io, lastStatus);
		io.write32(RegGmbus0, 0U);
		return StatusOk;
	}
	if (st == StatusNak) (void)waitIdle(io, lastStatus);
	resetBus(io);
	io.write32(RegGmbus0, 0U);
	return st;
}

template <class IO>
inline Status writeByteWithRetry(IO &io, uint32_t pin, uint8_t reg, uint8_t val,
                                 uint32_t maxAttempts, uint32_t &attemptsUsed, uint32_t &lastStatus) {
	attemptsUsed = 0U;
	lastStatus = 0U;
	if (!validGmbusPin(pin) || maxAttempts == 0U) return StatusBadArgs;
	const Status acq = acquireInUse(io, lastStatus);
	if (acq != StatusOk) return acq;

	Status st = StatusTimeout;
	for (uint32_t attempt = 1U; attempt <= maxAttempts; ++attempt) {
		attemptsUsed = attempt;
		st = writeByteLocked(io, pin, reg, val, lastStatus);
		if (st == StatusOk || st == StatusDeadBar || st == StatusBadArgs) break;
		if (attempt < maxAttempts) io.delayUs(RetryDelayUs);
	}
	releaseInUse(io);
	return st;
}

template <class IO>
inline Status readByteWithRetry(IO &io, uint32_t pin, uint8_t reg, uint8_t &outVal,
                                uint32_t maxAttempts, uint32_t &lastStatus) {
	outVal = 0U;
	lastStatus = 0U;
	if (!validGmbusPin(pin) || maxAttempts == 0U) return StatusBadArgs;
	const Status acq = acquireInUse(io, lastStatus);
	if (acq != StatusOk) return acq;

	Status st = StatusTimeout;
	for (uint32_t attempt = 1U; attempt <= maxAttempts; ++attempt) {
		st = readByteLocked(io, pin, reg, outVal, lastStatus);
		if (st == StatusOk || st == StatusDeadBar || st == StatusBadArgs) break;
		if (attempt < maxAttempts) io.delayUs(RetryDelayUs);
	}
	releaseInUse(io);
	return st;
}

} // namespace TGLHDMISCDC

#endif // KERN_TGL_HDMI_SCDC_HPP
