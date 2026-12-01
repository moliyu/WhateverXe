#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Tiger Lake orphaned-stamp retirement.
//
// Ported from jkbuha/WhateverXe-contrib (commits 3e5b1b0 + 418b82f) and adapted
// as an opt-in (-wex-tgl-orphanstamp) module sharing eventTimeout/encodeDebugInfo
// hooks cleanly with TGLRCSReplayTrace.
//
// When IOAccelEventMachine2::restart_channel calls IGAccelEventMachine::eventTimeout
// (donor 0x15F22) and the donor returns NULL with IGTimeoutReason 4 (no active or
// pending context on the engine), restart_channel logs "GPURestartSkipped / no
// channel associated" and leaves waiters blocked on submitted > returned.
// Retire that one index using the same sequence as
// IOAccelEventMachineFast2::deviceTerminatedUnlocked (*stampAddress[i] = submitted;
// sfence; signalStamp) after runtime vtable byte validation.
namespace TGLOrphanStamp {

// Donor (AppleIntelTGLGraphics 16.0.32) entry points.
constexpr uint32_t eventTimeoutEntry=0x15F22, encodeDebugInfoEntry=0x2E460;
inline constexpr uint8_t eventTimeoutPrologue[23] {
	0x55,0x48,0x89,0xE5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xEC,0x18,
	0x41,0x89,0xF5,0x49,0x89,0xFE};
inline constexpr uint8_t encodeDebugInfoPrologue[26] {
	0x55,0x48,0x89,0xE5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x81,0xEC,0x08,0x04,0x00,0x00,
	0x41,0x89,0xF7,0x49,0x89,0xFE};
constexpr uint32_t reasonNoContext=4;  // IGTimeoutReason: no active/pending context on the engine

inline bool prologuesKnown(const uint8_t *image,size_t size,size_t timeoutOffset,size_t reasonOffset) {
	return image && size>encodeDebugInfoEntry+sizeof(encodeDebugInfoPrologue) &&
		timeoutOffset==eventTimeoutEntry && reasonOffset==encodeDebugInfoEntry &&
		!memcmp(image+eventTimeoutEntry,eventTimeoutPrologue,sizeof(eventTimeoutPrologue)) &&
		!memcmp(image+encodeDebugInfoEntry,encodeDebugInfoPrologue,sizeof(encodeDebugInfoPrologue));
}

// IOAcceleratorFamily2 event machine layout, checked at run time against the
// code behind the object's own vtable before any write.
constexpr size_t stampAddresses=0x28;   // uint32_t volatile *[numStamps]
constexpr size_t numStamps=0x30;        // int32_t
constexpr size_t progressBase=0xF0, progressStride=0x18;
constexpr size_t submittedField=0x14;   // within a progress entry (0x104 + i*0x18)
constexpr size_t restartIndex=0x90, restartType=0x94;  // set by signalHardwareError/hardwareErrorEvent
constexpr int32_t restartTypeChannel=2;
constexpr size_t slotCheckGPUProgress=0x210/8, slotSignalStamp=0x228/8, slotDeviceTerminated=0x250/8;

// IOAccelEventMachineFast2::checkGPUProgress, first 0x58 bytes: reads
// numStamps (0x30), progress entries at 0xF0, stamp addresses at 0x28 and
// submitted at entry+0x14.
inline constexpr uint8_t checkGPUProgressCode[0x58] {
	0x55,0x48,0x89,0xE5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xEC,
	0x18,0x48,0xC7,0x45,0xD0,0x00,0x00,0x00,0x00,0x83,0x7F,0x30,0x00,0x0F,0x8E,0x27,
	0x01,0x00,0x00,0x48,0x89,0xFB,0x48,0xB8,0xAA,0xAA,0xAA,0xAA,0xAA,0xAA,0xAA,0xAA,
	0x4C,0x8D,0x75,0xC8,0x49,0x89,0x06,0x4C,0x8D,0xAF,0xF0,0x00,0x00,0x00,0x45,0x31,
	0xE4,0x48,0x8B,0x43,0x28,0x4A,0x8B,0x04,0xE0,0x44,0x8B,0x38,0x41,0x8B,0x45,0x14,
	0x44,0x29,0xF8,0x85,0xC0,0x0F,0x8E,0xAF};
// IOAccelEventMachine2::signalStamp(int,unsigned), up to its first call:
// wakes the waiters sleeping on stampAddresses[index].
inline constexpr uint8_t signalStampCode[0x1F] {
	0x55,0x48,0x89,0xE5,0x41,0x57,0x41,0x56,0x53,0x50,0x41,0x89,0xD7,0x49,0x89,0xFE,
	0x48,0x8B,0x47,0x28,0x48,0x63,0xDE,0x48,0x8B,0x3C,0xD8,0x31,0xF6,0x31,0xD2};
// IOAccelEventMachineFast2::deviceTerminatedUnlocked, the retirement loop
// this module repeats for one index.
inline constexpr uint8_t deviceTerminatedCode[0x40] {
	0x55,0x48,0x89,0xE5,0x48,0x8B,0x47,0x28,0x48,0x85,0xC0,0x74,0x30,0x8B,0x4F,0x30,
	0x85,0xC9,0x7E,0x29,0x48,0x8D,0x97,0x04,0x01,0x00,0x00,0x31,0xF6,0x4C,0x8B,0x04,
	0xF0,0x4D,0x85,0xC0,0x74,0x08,0x8B,0x0A,0x41,0x89,0x08,0x8B,0x4F,0x30,0x48,0xFF,
	0xC6,0x4C,0x63,0xC1,0x48,0x83,0xC2,0x18,0x4C,0x39,0xC6,0x7C,0xE0,0x0F,0xAE,0xF8};

inline bool layoutKnown(const void *checkGPUProgress,const void *signalStamp,const void *deviceTerminated) {
	return checkGPUProgress && signalStamp && deviceTerminated &&
		!memcmp(checkGPUProgress,checkGPUProgressCode,sizeof(checkGPUProgressCode)) &&
		!memcmp(signalStamp,signalStampCode,sizeof(signalStampCode)) &&
		!memcmp(deviceTerminated,deviceTerminatedCode,sizeof(deviceTerminatedCode));
}

template<typename T> inline T field(const void *object,size_t offset) {
	T v;memcpy(&v,static_cast<const uint8_t *>(object)+offset,sizeof(v));return v;
}

// Called for exactly the index restart_channel is working on.
inline bool restartingIndex(const void *machine,int index) {
	return field<int32_t>(machine,restartType)==restartTypeChannel &&
		field<int32_t>(machine,restartIndex)==index;
}

enum class Outcome : uint32_t { NotRestart, Channel, OtherReason, Layout, Range, NotBusy, Retired, NotLost };

struct Result { Outcome outcome; uint32_t submitted, returned; };

// IGTimeoutReason values from the donor's eventTimeout: 3 = the engine made
// progress (IGScheduler5::checkForProgress), 4 = no active or pending context,
// 5 = another context is active and has run for less than 5 s, 6 = hang
// (channel returned). 3 and 5 say the engine is alive but say nothing about
// this index, so they only retire work that was outstanding when the last
// reset began and has not advanced at all since.
constexpr uint32_t reasonProgress=3, reasonOtherActive=5;
constexpr unsigned snapshotCapacity=64;
struct Snapshot {
	bool valid {};
	uint32_t generation {};
	uint32_t submitted[snapshotCapacity] {}, returned[snapshotCapacity] {};
};

inline uint32_t submittedOf(const void *machine,int index) {
	return field<uint32_t>(machine,progressBase+static_cast<size_t>(index)*progressStride+submittedField);
}

// Called when restart_channel got a channel (a real reset follows): record
// every index's submitted/returned pair as the reset baseline.
inline bool takeSnapshot(const void *machine,bool layout,Snapshot &snap) {
	if (!layout) return false;
	const int32_t count=field<int32_t>(machine,numStamps);
	auto stamps=field<uint32_t volatile **>(machine,stampAddresses);
	if (count<=0 || count>256 || !stamps) return false;
	for (unsigned i=0;i<snapshotCapacity;++i) {
		const bool present=static_cast<int32_t>(i)<count && stamps[i];
		snap.returned[i]=present?*stamps[i]:0;
		snap.submitted[i]=present?submittedOf(machine,static_cast<int>(i)):0;
	}
	snap.valid=true;++snap.generation;
	return true;
}

// Decide and, for Retired, write the submitted value into the stamp. The
// caller then wakes the waiters through the machine's own signalStamp.
inline Result retire(void *machine,int index,const void *channel,uint32_t reason,bool layout,const Snapshot *snap=nullptr) {
	if (!restartingIndex(machine,index)) return {Outcome::NotRestart,0,0};
	if (channel) return {Outcome::Channel,0,0};
	const bool alive=reason==reasonProgress || reason==reasonOtherActive;
	if (reason!=reasonNoContext && !alive) return {Outcome::OtherReason,0,0};
	if (!layout) return {Outcome::Layout,0,0};
	const int32_t count=field<int32_t>(machine,numStamps);
	auto stamps=field<uint32_t volatile **>(machine,stampAddresses);
	if (index<0 || index>=count || count>256 || !stamps || !stamps[index]) return {Outcome::Range,0,0};
	const uint32_t submitted=submittedOf(machine,index);
	const uint32_t returned=*stamps[index];
	if (static_cast<int32_t>(submitted-returned)<=0) return {Outcome::NotBusy,submitted,returned};
	if (alive) {
		const auto i=static_cast<unsigned>(index);
		if (!snap || !snap->valid || i>=snapshotCapacity || snap->submitted[i]==snap->returned[i] ||
			returned!=snap->returned[i]) return {Outcome::NotLost,submitted,returned};
	}
	*stamps[index]=submitted;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	return {Outcome::Retired,submitted,returned};
}

// Registry record TGLOrphanStampLive (uint32_t), schema 2:
//   [0] schema, [1..8] one counter per Outcome, [9] last retired index,
//   [10] its gap, [11..18] reason histogram (0..6, 7 = other),
//   [19] snapshot generation, [20] history next, then history entries of
//   4 words {index | reason<<8 | outcome<<16, returned, submitted, baseline}.
constexpr unsigned outcomes=8, reasons=8, historyCapacity=16;
constexpr unsigned historyBase=21, recordWords=historyBase+4*historyCapacity;

}  // namespace TGLOrphanStamp
