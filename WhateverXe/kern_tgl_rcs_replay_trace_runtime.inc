// Included beside the existing CSB reset and submit wrappers.
namespace {
using namespace TGLRCSReplayTrace;

struct RCSResetRecord {
    Scope scope;
    uintptr_t streamer {};
    uintptr_t owner {};
    Replay replays[StampCount] {};
    unsigned calls {}, unidentified {}, submitEntered {}, submitReturned {};
};

struct RCSTimeoutRecord {
    Scope scope;
    uintptr_t owner {};
    uint32_t reasons {};
};

Pool<RCSResetRecord, ResetCapacity> tglRCSResets;
Pool<RCSTimeoutRecord, TimeoutCapacity> tglRCSTimeouts;
unsigned tglRCSTimeoutCounts[ResetCapacity + 1][StampCount] {};
unsigned tglRCSResetDrops {}, tglRCSTimeoutDrops {};
uintptr_t tglRCSReplayOriginal {}, tglRCSTimeoutOriginal {}, tglRCSReasonOriginal {};
uintptr_t tglRCSReplayCaller {}, tglRCSQueueReplayCaller {}, tglRCSSubmitCaller {};
unsigned tglRCSReplayReady {};
void (*tglRCSTimeoutExtraReason)(void *owner, unsigned reason) {};
void *(*tglRCSTimeoutExtraWrap)(void *machine, int index, void *(*native)(void *, int)) {};

bool rcsTraceReady() { return __atomic_load_n(&tglRCSReplayReady, __ATOMIC_ACQUIRE) != 0; }
uintptr_t rcsTraceThread() { return reinterpret_cast<uintptr_t>(current_thread()); }

bool rcsTraceRead(uintptr_t address, void *out, size_t size) {
    if (!size || address > UINTPTR_MAX - (size - 1) || (address >> 47) != 0x1ffff ||
        ((address + size - 1) >> 47) != 0x1ffff || !tglVM.nofault) return false;
    if (tglVM.nofault(address, reinterpret_cast<uintptr_t>(out), size) == size) return true;
    memset(out, 0, size);
    return false;
}

void rcsTraceReplay(void *ring, uint32_t value, uint32_t *tail);

void rcsTraceReplayCall(void *ring, uint32_t value, uint32_t *tail, uintptr_t caller) {
    auto *reset = rcsTraceReady() && (caller == tglRCSReplayCaller || caller == tglRCSQueueReplayCaller)
        ? tglRCSResets.current(rcsTraceThread()) : nullptr;
    Ring info;
    observe([&] { FunctionCast(rcsTraceReplay, tglRCSReplayOriginal)(ring, value, tail); }, [&] {
        if (reset) info = ringInfo(reinterpret_cast<uintptr_t>(ring), rcsTraceRead);
    }, [&] {
        if (!reset) return;
        ++reset->calls;
        const bool identified = info.engine == 0 && info.index < StampCount && reset->owner && info.owner == reset->owner;
        if (identified) reset->replays[info.index].add(info, value);
        else ++reset->unidentified;
        if (reset->calls > ReplayDetailLimit) return;
        uint32_t writtenTail {};
        const bool tailValid = field(reinterpret_cast<uintptr_t>(tail), 0, writtenTail, rcsTraceRead);
        SYSLOG("igfx", "rcs-replay queued reset=%u idx=%u ctx=%u value=%u tail=%u tailValid=%u source=%s",
            tglRCSResets.id(*reset), identified ? info.index : Unknown,
            info.contextValid ? unsigned(info.context) : Unknown, value, writtenTail,
            unsigned(tailValid), caller == tglRCSReplayCaller ? "active" : "queue");
    });
}

void rcsTraceReplay(void *ring, uint32_t value, uint32_t *tail) {
    rcsTraceReplayCall(ring, value, tail, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
}

void rcsTraceReason(void *owner, unsigned reason) {
    if (rcsTraceReady()) {
        auto *timeout = tglRCSTimeouts.current(rcsTraceThread());
        if (owner && timeout && timeout->owner == reinterpret_cast<uintptr_t>(owner) && reason < 32)
            timeout->reasons |= uint32_t(1) << reason;
    }
    if (auto hook = __atomic_load_n(&tglRCSTimeoutExtraReason, __ATOMIC_ACQUIRE))
        hook(owner, reason);
    FunctionCast(rcsTraceReason, tglRCSReasonOriginal)(owner, reason);
}

void *rcsTraceTimeoutNative(void *machine, int index) {
    return FunctionCast(rcsTraceTimeoutNative, tglRCSTimeoutOriginal)(machine, index);
}

void *rcsTraceTimeout(void *machine, int index) {
    auto native = [&] {
        auto wrap = __atomic_load_n(&tglRCSTimeoutExtraWrap, __ATOMIC_ACQUIRE);
        return wrap ? wrap(machine, index, rcsTraceTimeoutNative) : rcsTraceTimeoutNative(machine, index);
    };
    if (!rcsTraceReady() || index < 0 || index >= int(StampCount)) return native();
    const auto object = reinterpret_cast<uintptr_t>(machine);
    const unsigned latest = tglRCSResets.issued();
    unsigned &count = tglRCSTimeoutCounts[latest][index];
    auto consumed = __atomic_load_n(&count, __ATOMIC_RELAXED);
    do {
        if (consumed >= 2) return native();
    } while (!__atomic_compare_exchange_n(&count, &consumed, consumed + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    auto *record = tglRCSTimeouts.reserve(rcsTraceThread());
    if (!record) {
        if (__atomic_exchange_n(&tglRCSTimeoutDrops, 1U, __ATOMIC_RELAXED) == 0)
            SYSLOG("igfx", "rcs-replay timeout capacity reached");
        return native();
    }
    const unsigned id = tglRCSTimeouts.id(*record);
    return observe(native, [&] {
        const auto before = timeoutSample(object, unsigned(index), rcsTraceRead);
        record->owner = before.owner;
        tglRCSTimeouts.activate(*record);
        SYSLOG("igfx", "rcs-replay timeout-begin id=%u latestReset=%u idx=%d returned=%u cached=%u valid=%u",
            id, latest, index, before.returned, before.cached, before.valid);
    }, [&](void *result) {
        const auto after = timeoutSample(object, unsigned(index), rcsTraceRead);
        tglRCSTimeouts.finish(*record);
        SYSLOG("igfx", "rcs-replay timeout-end id=%u latestReset=%u idx=%d selected=%u reasons=%#x returned=%u cached=%u valid=%u",
            id, tglRCSResets.issued(), index, unsigned(result != nullptr), record->reasons,
            after.returned, after.cached, after.valid);
    });
}

void rcsTraceResetStamps(unsigned id, const char *phase, uintptr_t streamer, uintptr_t table) {
    unsigned readable {};
    for (unsigned index = 0; table && index < StampCount; ++index) {
        const auto stamp = ringStamp(table, index, rcsTraceRead);
        if (!stamp.valid) continue;
        ++readable;
        if (stamp.returned == stamp.submitted) continue;
        const auto pointers = queue(streamer, index, rcsTraceRead);
        SYSLOG("igfx", "rcs-replay pending reset=%u phase=%s idx=%u submitted=%u returned=%u queueValid=%u retired=%llu pushed=%llu",
            id, phase, index, stamp.submitted, stamp.returned, unsigned(pointers.valid),
            static_cast<unsigned long long>(pointers.retired), static_cast<unsigned long long>(pointers.pushed));
    }
    SYSLOG("igfx", "rcs-replay stamp-table reset=%u phase=%s readable=%u", id, phase, readable);
}

template <class Native>
void rcsTraceReset(void *streamer, Native native) {
    if (!rcsTraceReady() || streamer != tglCSBEngines[0].streamer) { native(); return; }
    auto *record = tglRCSResets.reserve(rcsTraceThread());
    if (!record) {
        if (__atomic_exchange_n(&tglRCSResetDrops, 1U, __ATOMIC_RELAXED) == 0)
            SYSLOG("igfx", "rcs-replay reset capacity reached");
        native();
        return;
    }
    const auto object = reinterpret_cast<uintptr_t>(streamer);
    const unsigned id = tglRCSResets.id(*record);
    record->streamer = object;
    field(object, 0x10, record->owner, rcsTraceRead);
    const auto snapshot = [&](const char *phase) {
        unsigned bankIndex {};
        const bool bankValid = field(object, 0x50, bankIndex, rcsTraceRead) && bankIndex < 2;
        const auto active = bankValid ? bank(object, bankIndex, 0x30, rcsTraceRead) : Bank {};
        const auto pending = bankValid ? bank(object, bankIndex, 0x38, rcsTraceRead) : Bank {};
        SYSLOG("igfx", "rcs-replay banks reset=%u phase=%s bank=%u activeReadable=%u activePresent=%u activeIdx=%u activeCtx=%u pendingReadable=%u pendingPresent=%u pendingIdx=%u pendingCtx=%u",
            id, phase, bankValid ? bankIndex : Unknown, unsigned(active.readable), unsigned(active.present),
            active.ring.index, active.ring.contextValid ? unsigned(active.ring.context) : Unknown,
            unsigned(pending.readable), unsigned(pending.present), pending.ring.index,
            pending.ring.contextValid ? unsigned(pending.ring.context) : Unknown);
        const auto table = active.ring.owner && active.ring.owner == record->owner ? active.ring.stampTable :
            pending.ring.owner && pending.ring.owner == record->owner ? pending.ring.stampTable : 0;
        rcsTraceResetStamps(id, phase, object, table);
    };
    observe(native, [&] {
        tglRCSResets.activate(*record);
        snapshot("before");
    }, [&] {
        tglRCSResets.finish(*record);
        snapshot("after");
        for (unsigned i = 0; i < StampCount; ++i) {
            const auto &replay = record->replays[i];
            if (!replay.count) continue;
            SYSLOG("igfx", "rcs-replay summary reset=%u idx=%u count=%u last=%u newest=%u ctx=%u multipleContexts=%u",
                id, i, replay.count, replay.last, replay.newest,
                replay.contextValid ? unsigned(replay.context) : Unknown, unsigned(replay.multipleContexts));
        }
        SYSLOG("igfx", "rcs-replay reset-end reset=%u calls=%u unidentified=%u submitEntered=%u submitReturned=%u",
            id, record->calls, record->unidentified, record->submitEntered, record->submitReturned);
    });
}

RCSResetRecord *rcsTraceSubmit(void *streamer, uintptr_t caller) {
    if (!rcsTraceReady() || caller != tglRCSSubmitCaller) return nullptr;
    auto *record = tglRCSResets.current(rcsTraceThread());
    if (!record || record->streamer != reinterpret_cast<uintptr_t>(streamer)) return nullptr;
    ++record->submitEntered;
    SYSLOG("igfx", "rcs-replay submit-enter reset=%u", tglRCSResets.id(*record));
    return record;
}

void installTGLRCSReplayTrace(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size, bool platform) {
    const bool requested = checkKernelArgument("-wex-tgl-rcs-replay-trace");
    auto root = IORegistryEntry::getRegistryRoot();
    root->setProperty("TGLRCSReplayTraceRequested", requested);
    root->setProperty("TGLRCSReplayTraceReady", false);
    if (!requested || !platform || !tglVM.enabled || !tglVM.nofault || strcmp(version, HostKernel) ||
        !qualifies(reinterpret_cast<const uint8_t *>(address), size)) return;

    KernelPatcher::RouteRequest routes[] {
        {"__ZN20IGHardwareRingBuffer19resubmitStampToRingEjPj", rcsTraceReplay, tglRCSReplayOriginal},
        {"__ZN19IGAccelEventMachine12eventTimeoutEi", rcsTraceTimeout, tglRCSTimeoutOriginal},
        {"__ZN16IntelAccelerator15encodeDebugInfoE15IGTimeoutReason", rcsTraceReason, tglRCSReasonOriginal}
    };
    constexpr size_t offsets[] {0x43280, 0x15f22, 0x2e460};
    bool ok = true;
    for (unsigned i = 0; i < arrsize(routes); ++i)
        ok = ok && patcher.solveSymbol<mach_vm_address_t>(index, routes[i].symbol, address, size) == address + offsets[i];
    patcher.clearError();
    if (ok) {
        tglRCSReplayCaller = address + 0x3a441;
        tglRCSQueueReplayCaller = address + 0x3a4b3;
        tglRCSSubmitCaller = address + 0x3a52b;
        ok = patcher.routeMultiple(index, routes, arrsize(routes), address, size) &&
            tglRCSReplayOriginal && tglRCSTimeoutOriginal && tglRCSReasonOriginal;
    }
    patcher.clearError();
    __atomic_store_n(&tglRCSReplayReady, unsigned(ok), __ATOMIC_RELEASE);
    root->setProperty("TGLRCSReplayTraceReady", ok);
    if (ok) SYSLOG("igfx", "rcs-replay ready schema=1");
}
}
