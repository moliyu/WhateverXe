#include "kern_tgl_orphan_stamp.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace TGLOrphanStamp;
using O = Outcome;

struct Machine {
	alignas(8) uint8_t bytes[0x1A00] {};
	std::vector<uint32_t> hw;
	std::vector<volatile uint32_t *> addresses;
	explicit Machine(int count) : hw(count), addresses(count) {
		for (int i = 0; i < count; ++i) addresses[i] = &hw[i];
		put<volatile uint32_t **>(stampAddresses, addresses.data());
		put<int32_t>(numStamps, count);
		put<int32_t>(restartIndex, count);
	}
	template<typename T> void put(size_t o, T v) { memcpy(bytes + o, &v, sizeof(v)); }
	void submitted(int i, uint32_t v) { put<uint32_t>(progressBase + i * progressStride + submittedField, v); }
	void restart(int i) { put<int32_t>(restartIndex, i); put<int32_t>(restartType, restartTypeChannel); }
};

int main() {
	// Donor prologue verification.
	std::vector<uint8_t> img(encodeDebugInfoEntry + sizeof(encodeDebugInfoPrologue) + 16, 0);
	memcpy(img.data() + eventTimeoutEntry, eventTimeoutPrologue, sizeof(eventTimeoutPrologue));
	memcpy(img.data() + encodeDebugInfoEntry, encodeDebugInfoPrologue, sizeof(encodeDebugInfoPrologue));
	assert(prologuesKnown(img.data(), img.size(), eventTimeoutEntry, encodeDebugInfoEntry));
	assert(!prologuesKnown(img.data(), encodeDebugInfoEntry + sizeof(encodeDebugInfoPrologue), eventTimeoutEntry, encodeDebugInfoEntry));
	assert(!prologuesKnown(img.data(), img.size(), eventTimeoutEntry + 1, encodeDebugInfoEntry));
	img[eventTimeoutEntry + 3] ^= 1;
	assert(!prologuesKnown(img.data(), img.size(), eventTimeoutEntry, encodeDebugInfoEntry));
	img[eventTimeoutEntry + 3] ^= 1;
	img[encodeDebugInfoEntry + 5] ^= 1;
	assert(!prologuesKnown(img.data(), img.size(), eventTimeoutEntry, encodeDebugInfoEntry));

	// Layout offsets agree with the family code they are checked against.
	assert(checkGPUProgressCode[0x1B] == numStamps && checkGPUProgressCode[0x3A] == progressBase);
	assert(checkGPUProgressCode[0x44] == stampAddresses && checkGPUProgressCode[0x4F] == submittedField);
	assert(signalStampCode[0x13] == stampAddresses);
	assert(deviceTerminatedCode[0x17] == ((progressBase + submittedField) & 0xFF) &&
	       deviceTerminatedCode[0x18] == ((progressBase + submittedField) >> 8));
	assert(deviceTerminatedCode[0x37] == progressStride);
	assert(deviceTerminatedCode[0x3D] == 0x0F && deviceTerminatedCode[0x3F] == 0xF8);

	// layoutKnown wants all three functions exact.
	uint8_t a[sizeof(checkGPUProgressCode)], b[sizeof(signalStampCode)], c[sizeof(deviceTerminatedCode)];
	memcpy(a, checkGPUProgressCode, sizeof(a));
	memcpy(b, signalStampCode, sizeof(b));
	memcpy(c, deviceTerminatedCode, sizeof(c));
	assert(layoutKnown(a, b, c));
	a[0x3A] ^= 8; assert(!layoutKnown(a, b, c)); a[0x3A] ^= 8;
	b[0x13] ^= 8; assert(!layoutKnown(a, b, c)); b[0x13] ^= 8;
	c[0x37] ^= 8; assert(!layoutKnown(a, b, c)); c[0x37] ^= 8;
	assert(!layoutKnown(nullptr, b, c) && !layoutKnown(a, nullptr, c) && !layoutKnown(a, b, nullptr));

	Machine m(64);
	m.hw[10] = 0x100; m.submitted(10, 0x105);
	int channel = 0;
	// Not inside restart_channel for this index: never touched.
	assert(retire(m.bytes, 10, nullptr, reasonNoContext, true).outcome == O::NotRestart && m.hw[10] == 0x100);
	m.restart(11);
	assert(retire(m.bytes, 10, nullptr, reasonNoContext, true).outcome == O::NotRestart && m.hw[10] == 0x100);
	m.put<int32_t>(restartIndex, 10); m.put<int32_t>(restartType, 1);
	assert(retire(m.bytes, 10, nullptr, reasonNoContext, true).outcome == O::NotRestart && m.hw[10] == 0x100);
	m.restart(10);

	// Real hang (channel returned) or other reason: native path only.
	assert(retire(m.bytes, 10, &channel, reasonNoContext, true).outcome == O::Channel && m.hw[10] == 0x100);
	for (uint32_t r : {0u, 1u, 2u, 6u, 7u, UINT32_MAX})
		assert(retire(m.bytes, 10, nullptr, r, true).outcome == O::OtherReason && m.hw[10] == 0x100);

	// Engine alive (3, 5) without reset baseline: never retire.
	for (uint32_t r : {reasonProgress, reasonOtherActive})
		assert(retire(m.bytes, 10, nullptr, r, true).outcome == O::NotLost && m.hw[10] == 0x100);

	// Unknown layout: no write.
	assert(retire(m.bytes, 10, nullptr, reasonNoContext, false).outcome == O::Layout && m.hw[10] == 0x100);

	// Orphan on reason 4: returned catches up with submitted, nothing else changes.
	m.hw[9] = 7; m.hw[11] = 9;
	auto r = retire(m.bytes, 10, nullptr, reasonNoContext, true);
	assert(r.outcome == O::Retired && r.returned == 0x100 && r.submitted == 0x105 && m.hw[10] == 0x105);
	assert(m.hw[9] == 7 && m.hw[11] == 9);
	assert(retire(m.bytes, 10, nullptr, reasonNoContext, true).outcome == O::NotBusy && m.hw[10] == 0x105);

	// Hardware ahead never moves backwards.
	m.hw[10] = 0x106;
	assert(retire(m.bytes, 10, nullptr, reasonNoContext, true).outcome == O::NotBusy && m.hw[10] == 0x106);

	// Wraparound uses signed distance.
	m.hw[10] = 0xFFFFFFF0; m.submitted(10, 0x10);
	r = retire(m.bytes, 10, nullptr, reasonNoContext, true);
	assert(r.outcome == O::Retired && m.hw[10] == 0x10 && r.submitted - r.returned == 0x20);

	// Index and table bounds.
	m.restart(64); assert(retire(m.bytes, 64, nullptr, reasonNoContext, true).outcome == O::Range);
	m.restart(-1); assert(retire(m.bytes, -1, nullptr, reasonNoContext, true).outcome == O::Range);
	m.restart(12); m.addresses[12] = nullptr; m.submitted(12, 5);
	assert(retire(m.bytes, 12, nullptr, reasonNoContext, true).outcome == O::Range);
	m.put<volatile uint32_t **>(stampAddresses, nullptr);
	assert(retire(m.bytes, 12, nullptr, reasonNoContext, true).outcome == O::Range);
	Machine big(300); big.restart(5); big.submitted(5, 3);
	assert(retire(big.bytes, 5, nullptr, reasonNoContext, true).outcome == O::Range && big.hw[5] == 0);

	// Reset baseline behavior for reasons 3 and 5.
	Machine n(80);
	n.hw[20] = 50; n.submitted(20, 55);
	n.hw[21] = 7;  n.submitted(21, 7);
	n.hw[22] = 90; n.submitted(22, 95);
	n.hw[70] = 1;  n.submitted(70, 4);
	Snapshot snap {};
	assert(!takeSnapshot(n.bytes, false, snap) && !snap.valid);
	assert(takeSnapshot(n.bytes, true, snap) && snap.valid && snap.generation == 1);
	n.submitted(21, 9);   // became busy AFTER reset
	n.hw[22] = 92;        // progressed AFTER reset
	for (uint32_t reason : {reasonProgress, reasonOtherActive}) {
		n.restart(21); assert(retire(n.bytes, 21, nullptr, reason, true, &snap).outcome == O::NotLost && n.hw[21] == 7);
		n.restart(22); assert(retire(n.bytes, 22, nullptr, reason, true, &snap).outcome == O::NotLost && n.hw[22] == 92);
		n.restart(70); assert(retire(n.bytes, 70, nullptr, reason, true, &snap).outcome == O::NotLost && n.hw[70] == 1);
	}
	n.restart(20);
	assert(retire(n.bytes, 20, nullptr, reasonOtherActive, false, &snap).outcome == O::Layout && n.hw[20] == 50);
	assert(retire(n.bytes, 20, nullptr, 6, true, &snap).outcome == O::OtherReason && n.hw[20] == 50);
	r = retire(n.bytes, 20, nullptr, reasonOtherActive, true, &snap);
	assert(r.outcome == O::Retired && r.returned == 50 && r.submitted == 55 && n.hw[20] == 55);
	assert(retire(n.bytes, 20, nullptr, reasonProgress, true, &snap).outcome == O::NotBusy);

	// Reason 4 keeps baseline-free rule even for index >= 64.
	n.restart(70);
	assert(retire(n.bytes, 70, nullptr, reasonNoContext, true, &snap).outcome == O::Retired && n.hw[70] == 4);

	static_assert(static_cast<unsigned>(O::NotLost) + 1 == outcomes, "one counter per outcome");
	static_assert(recordWords == 21 + 64 && historyBase == 3 + outcomes + reasons + 2, "registry record layout");

	puts("tgl_orphan_stamp: ok");
	return 0;
}
