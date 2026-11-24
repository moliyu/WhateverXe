#include "kern_tgl_rcs_replay_trace.hpp"

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using mach_vm_address_t = uintptr_t;
#define arrsize(a) (sizeof(a) / sizeof((a)[0]))
#define FunctionCast(fn, address) reinterpret_cast<decltype(&fn)>(address)

namespace {
constexpr uintptr_t High = ~((uintptr_t(1) << 47) - 1);
std::vector<std::string> logs;
void collectLog(const char *, const char *format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    logs.emplace_back(line);
}
#define SYSLOG collectLog

uintptr_t encoded(const void *p) { return reinterpret_cast<uintptr_t>(p) | High; }
struct Region { uintptr_t base; size_t size; };
std::vector<Region> regions;
uint64_t copyMemory(uint64_t source, uint64_t dest, uint64_t size) {
    for (auto region : regions) {
        if (source >= region.base && source - region.base <= region.size && size <= region.size - (source - region.base)) {
            memcpy(reinterpret_cast<void *>(dest), reinterpret_cast<void *>(source & ~High), size);
            return size;
        }
    }
    return 0;
}
struct { bool enabled {true}; decltype(&copyMemory) nofault {copyMemory}; } tglVM;
struct { void *streamer {}; } tglCSBEngines[1];
uintptr_t current_thread() { return 1; }
const char *version = TGLRCSReplayTrace::HostKernel;
bool requested {};
bool checkKernelArgument(const char *arg) {
    assert(std::string(arg) == "-wex-tgl-rcs-replay-trace");
    return requested;
}
struct IORegistryEntry {
    bool ready {}, requested {};
    static IORegistryEntry *getRegistryRoot() { static IORegistryEntry state; return &state; }
    void setProperty(const char *name, bool state) {
        if (std::string(name) == "TGLRCSReplayTraceRequested") requested = state;
        else if (std::string(name) == "TGLRCSReplayTraceReady") ready = state;
    }
};

unsigned nativeReplays {}, nativeTimeouts {}, nativeReasons {};
void nativeReplay(void *, uint32_t, uint32_t *tail) {
    ++nativeReplays;
    *reinterpret_cast<uint32_t *>(reinterpret_cast<uintptr_t>(tail) & ~High) = 0x940;
}
void *nativeTimeout(void *, int index);
void nativeReason(void *, unsigned) { ++nativeReasons; }

struct KernelPatcher {
    struct RouteRequest {
        const char *symbol;
        uintptr_t &original;
        template<class F> RouteRequest(const char *name, F *, uintptr_t &org) : symbol(name), original(org) {}
    };
    unsigned installs {};
    bool partial {}, wrongSymbol {};
    template<class T> T solveSymbol(size_t, const char *name, T base, size_t) {
        const std::string symbol(name);
        if (wrongSymbol) return 0;
        if (symbol.find("resubmitStamp") != std::string::npos) return base + 0x43280;
        if (symbol.find("eventTimeout") != std::string::npos) return base + 0x15f22;
        return base + 0x2e460;
    }
    void clearError() {}
    bool routeMultiple(size_t, RouteRequest *routes, size_t count, mach_vm_address_t, size_t) {
        assert(count == 3);
        ++installs;
        routes[0].original = reinterpret_cast<uintptr_t>(nativeReplay);
        if (partial) return false;
        routes[1].original = reinterpret_cast<uintptr_t>(nativeTimeout);
        routes[2].original = reinterpret_cast<uintptr_t>(nativeReason);
        return true;
    }
};
}

#include "kern_tgl_rcs_replay_trace_runtime.inc"

namespace {
uintptr_t ownerAddress;
void *nativeTimeout(void *, int index) {
    ++nativeTimeouts;
    rcsTraceReason(reinterpret_cast<void *>(ownerAddress), 4);
    return index == 1 ? reinterpret_cast<void *>(0x1234) : nullptr;
}

template<size_t Size>
struct Memory {
    unsigned char bytes[Size] {};
    Memory() { regions.push_back({address(), Size}); }
    uintptr_t address() const { return encoded(bytes); }
    void *pointer() const { return reinterpret_cast<void *>(address()); }
    template<class T> void store(size_t offset, T value) {
        assert(offset + sizeof(value) <= Size);
        memcpy(bytes + offset, &value, sizeof(value));
    }
};

bool logged(const char *s) {
    for (const auto &line : logs) if (line.find(s) != std::string::npos) return true;
    return false;
}
}

int main(int argc, char **argv) {
    using namespace TGLRCSReplayTrace;
    std::vector<uint8_t> image;
    if (argc == 2) {
        std::ifstream donor(argv[1], std::ios::binary);
        assert(donor);
        image.assign(std::istreambuf_iterator<char>(donor), {});
    } else {
        image.resize(0x45000);
        for (const auto &site : Sites) memcpy(image.data() + site.offset, site.bytes, site.length);
    }
    const auto base = reinterpret_cast<uintptr_t>(image.data());
    assert(qualifies(image.data(), image.size()));
    assert(!qualifies(image.data(), 0x44668));
    KernelPatcher patcher;
    auto setup = [&](bool platform = true) { installTGLRCSReplayTrace(patcher, 0, base, image.size(), platform); };
    auto *root = IORegistryEntry::getRegistryRoot();
    setup();
    assert(!root->requested && !root->ready && !patcher.installs);
    requested = true;
    setup(false);
    assert(root->requested && !root->ready && !patcher.installs);
    version = "another build";
    setup();
    assert(!root->ready && !patcher.installs);
    version = HostKernel;
    for (const auto &site : Sites) {
        image[site.offset] ^= 1;
        setup();
        assert(!root->ready && !patcher.installs);
        image[site.offset] ^= 1;
    }
    patcher.wrongSymbol = true;
    setup();
    assert(!root->ready && !patcher.installs);
    patcher.wrongSymbol = false;
    patcher.partial = true;
    setup();
    assert(!root->ready && patcher.installs == 1);
    Memory<4> tail;
    auto *tailOut = reinterpret_cast<uint32_t *>(tail.address());
    rcsTraceReplay(nullptr, 5210, tailOut);
    assert(nativeReplays == 1 && logs.empty());
    patcher.partial = false;
    setup();
    assert(root->ready && patcher.installs == 2 && logged("rcs-replay ready schema=1"));

    Memory<32> owner;
    ownerAddress = owner.address();
    Memory<0x60> streamer;
    Memory<0x10> element;
    Memory<0xc0> context;
    Memory<0x138> channel;
    Memory<0x48> ring;
    Memory<64 * 64> stamps;
    Memory<0xc00> scheduler;
    Memory<0x4050> entries;
    Memory<0x700> eventMachine;
    Memory<64 * sizeof(uintptr_t)> eventSlots;
    streamer.store(0x10, ownerAddress);
    streamer.store(0x20, scheduler.address());
    streamer.store(0x30, element.address());
    element.store(0, context.address());
    context.store(0x6e, uint16_t(383));
    context.store(0xb8, channel.address());
    channel.store(0x130, ring.address());
    ring.store(0x10, ownerAddress);
    ring.store(0x20, context.address());
    ring.store(0x30, stamps.address());
    ring.store(0x38, uint32_t(11));
    stamps.store(11 * 64, uint32_t(5206));
    stamps.store(11 * 64 + 8, uint32_t(5210));
    scheduler.store(0xaa0 + 8 * 11, entries.address());
    entries.store(0x4000, uint64_t(508));
    entries.store(0x4048, uint64_t(2));
    eventMachine.store(0x10, ownerAddress);
    eventMachine.store(0x28, eventSlots.address());
    eventMachine.store(0x30, uint32_t(64));
    eventMachine.store(0xfc + 24 * 11, uint32_t(5208));
    eventSlots.store(8 * 11, stamps.address() + 11 * 64);
    assert(!rcsTraceTimeout(eventMachine.pointer(), 11));
    assert(logged("timeout-begin id=1 latestReset=0 idx=11 returned=5206 cached=5208 valid=3"));
    assert(logged("selected=0 reasons=0x10 returned=5206"));
    assert(rcsTraceTimeout(eventMachine.pointer(), 1) == reinterpret_cast<void *>(0x1234));
    tglCSBEngines[0].streamer = streamer.pointer();
    unsigned resets {};
    rcsTraceReset(streamer.pointer(), [&] {
        ++resets;
        rcsTraceReplayCall(ring.pointer(), 5209, tailOut, tglRCSReplayCaller);
        rcsTraceReplayCall(ring.pointer(), 5210, tailOut, tglRCSQueueReplayCaller);
        rcsTraceReplayCall(ring.pointer(), 6000, tailOut, 0); // unrelated caller
        ring.store(0x40, uint8_t(1));
        rcsTraceReplayCall(ring.pointer(), 6001, tailOut, tglRCSQueueReplayCaller);
        ring.store(0x40, uint8_t(0));
        assert(!rcsTraceSubmit(streamer.pointer(), 0));
        auto *submit = rcsTraceSubmit(streamer.pointer(), tglRCSSubmitCaller);
        assert(submit);
        ++submit->submitReturned;
    });
    assert(resets == 1 && nativeReplays == 5 && nativeReasons == 2);
    assert(logged("before bank=0 activeReadable=1 activePresent=1 activeIdx=11 activeCtx=383"));
    assert(logged("phase=before idx=11 submitted=5210 returned=5206 queueValid=1 retired=508 pushed=2"));
    assert(logged("stamp-table reset=1 phase=before readable=64"));
    assert(logged("stamp-table reset=1 phase=after readable=64"));
    assert(logged("reset=1 idx=11 ctx=383 value=5210 tail=2368 tailValid=1 source=queue"));
    assert(logged("reset=1 idx=11 count=2 last=5210 newest=5210 ctx=383"));
    assert(logged("reset-end reset=1 calls=3 unidentified=1 submitEntered=1 submitReturned=1"));
    for (unsigned i = 0; i < 4; ++i) assert(!rcsTraceTimeout(eventMachine.pointer(), 11));
    assert(nativeTimeouts == 6 && nativeReasons == 6);
    assert(logged("timeout-begin id=3 latestReset=1 idx=11 returned=5206"));
    assert(logged("timeout-begin id=4 latestReset=1"));
    assert(!logged("timeout-begin id=5"));
    rcsTraceReset(nullptr, [&] { ++resets; });
    assert(resets == 2 && tglRCSResets.issued() == 1 && !tglRCSResets.current(1));
    std::puts("RCS reset/replay observation, native forwarding, qualification and bounded timeout tests passed");
}
