#ifndef KERN_TGL_RCS_REPLAY_TRACE_HPP
#define KERN_TGL_RCS_REPLAY_TRACE_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace TGLRCSReplayTrace {

constexpr char HostKernel[] = "Darwin Kernel Version 25.6.0: Mon Oct 12 00:33:09 PDT 2026; root:xnu-12377.161.15.701.48~2/RELEASE_X86_64";
constexpr unsigned StampCount = 64;
constexpr unsigned ResetCapacity = 8;
constexpr unsigned TimeoutCapacity = 96;
constexpr unsigned ReplayDetailLimit = 12;
constexpr uint32_t Unknown = UINT32_MAX;

struct Site {
    size_t offset;
    uint8_t bytes[20];
    size_t length;
};

// Graphics 0.4.5 Tahoe. Include the reset body because its entry is already routed.
constexpr Site Sites[] {
    {0x15f22, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x18}, 17},
    {0x15f92, {0x84,0xc0,0x0f,0x84,0x84,0x00,0x00,0x00}, 8},
    {0x2e460, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x81,0xec,0x08,0x04,0x00,0x00}, 20},
    {0x3a3b9, {0x8b,0x47,0x50,0x48,0xc1,0xe0,0x04,0x48,0x8b,0x5c,0x07,0x30,0x48,0x85,0xdb}, 15},
    {0x3a3d1, {0x4c,0x8b,0x2b,0x49,0x8b,0x8d,0xb8,0x00,0x00,0x00,0x4c,0x8b,0xb9,0x30,0x01,0x00,0x00}, 17},
    {0x3a43c, {0xe8,0x3f,0x8e,0x00,0x00}, 5},
    {0x3a44b, {0x49,0x8b,0x9c,0x24,0x00,0x40,0x00,0x00,0x49,0x3b,0x9c,0x24,0x48,0x40,0x00,0x00}, 16},
    {0x3a4ae, {0xe8,0xcd,0x8d,0x00,0x00}, 5},
    {0x3a526, {0xe8,0x2f,0x01,0x00,0x00}, 5},
    {0x43280, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x53,0x50,0x49,0x89,0xd6,0x41,0x89,0xf7}, 16},
    {0x44666, {0x49,0x8b,0x47,0x30,0x8b,0x0c,0x18,0x44,0x8b,0x44,0x18,0xf8}, 12}
};

inline bool qualifies(const uint8_t *image, size_t size) {
    if (!image) return false;
    for (const auto &site : Sites)
        if (site.offset > size || site.length > size - site.offset ||
            memcmp(image + site.offset, site.bytes, site.length)) return false;
    return true;
}

template <class T, class Read>
bool field(uintptr_t object, size_t offset, T &value, Read read) {
    memset(&value, 0, sizeof(value));
    return object && offset <= UINTPTR_MAX - object && read(object + offset, &value, sizeof(value));
}

struct Stamp {
    uint32_t returned {Unknown};
    uint32_t submitted {Unknown};
    bool valid {};
};

template <class Read>
Stamp ringStamp(uintptr_t table, unsigned index, Read read) {
    Stamp result;
    uint32_t words[3] {};
    if (index < StampCount && field(table, index * 64, words, read))
        result = {words[0], words[2], true};
    return result;
}

struct Ring {
    uintptr_t owner {};
    uintptr_t stampTable {};
    uint32_t index {Unknown};
    uint8_t engine {UINT8_MAX};
    uint16_t context {};
    bool contextValid {};
};

template <class Read>
Ring ringInfo(uintptr_t ring, Read read) {
    Ring info;
    if (!field(ring, 0x38, info.index, read) || info.index >= StampCount) info.index = Unknown;
    field(ring, 0x10, info.owner, read);
    field(ring, 0x30, info.stampTable, read);
    if (!field(ring, 0x40, info.engine, read)) info.engine = UINT8_MAX;
    uintptr_t context {};
    if (field(ring, 0x20, context, read)) info.contextValid = field(context, 0x6e, info.context, read);
    return info;
}

struct Bank {
    bool readable {};
    bool present {};
    Ring ring;
};

template <class Read>
Bank bank(uintptr_t streamer, unsigned index, size_t entry, Read read) {
    Bank out;
    uintptr_t element {}, context {}, channel {}, ring {};
    if (index >= 2 || !field(streamer, entry + 16 * index, element, read)) return out;
    out.readable = true;
    out.present = element != 0;
    if (field(element, 0, context, read) && field(context, 0xb8, channel, read) &&
        field(channel, 0x130, ring, read)) out.ring = ringInfo(ring, read);
    return out;
}

struct Queue {
    uint64_t retired {}, pushed {};
    bool valid {};
};

template <class Read>
Queue queue(uintptr_t streamer, unsigned index, Read read) {
    Queue result;
    uintptr_t scheduler {}, entries {};
    if (index < StampCount && field(streamer, 0x20, scheduler, read) &&
        field(scheduler, 0xaa0 + sizeof(uintptr_t) * index, entries, read) &&
        field(entries, 0x4000, result.retired, read) && field(entries, 0x4048, result.pushed, read))
        result.valid = result.retired < 512 && result.pushed < 512;
    return result;
}

struct TimeoutSample {
    uintptr_t owner {};
    uint32_t returned {Unknown};
    uint32_t cached {Unknown};
    unsigned valid {};
};

template <class Read>
TimeoutSample timeoutSample(uintptr_t machine, unsigned index, Read read) {
    TimeoutSample out;
    if (index >= StampCount) return out;
    uintptr_t table {}, slot {};
    uint32_t count {};
    field(machine, 0x10, out.owner, read);
    if (!field(machine, 0x30, count, read) || count != StampCount) return out;
    if (field(machine, 0x28, table, read) && field(table, sizeof(uintptr_t) * index, slot, read) &&
        field(slot, 0, out.returned, read)) out.valid |= 1;
    if (field(machine, 0xfc + 24 * index, out.cached, read)) out.valid |= 2;
    return out;
}

struct Scope {
    unsigned active {};
    uintptr_t thread {};
};

// Slots are never reused, so a published thread ID is immutable. Only its own
// native call stack reads/writes the payload, including nested callbacks.
template <class Record, unsigned Capacity>
struct Pool {
    unsigned used {};
    Record records[Capacity] {};

    Record *reserve(uintptr_t thread) {
        if (!thread) return nullptr;
        unsigned slot = __atomic_load_n(&used, __ATOMIC_RELAXED);
        while (slot < Capacity) {
            if (__atomic_compare_exchange_n(&used, &slot, slot + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                auto &record = records[slot];
                record.scope.thread = thread;
                return &record;
            }
        }
        return nullptr;
    }

    unsigned issued() const { return __atomic_load_n(&used, __ATOMIC_RELAXED); }
    unsigned id(const Record &record) const { return unsigned(&record - records) + 1; }
    static void activate(Record &record) { __atomic_store_n(&record.scope.active, 1U, __ATOMIC_RELEASE); }
    static void finish(Record &record) { __atomic_store_n(&record.scope.active, 0U, __ATOMIC_RELEASE); }

    Record *current(uintptr_t thread) {
        for (unsigned i = issued(); i > 0; --i) {
            auto &record = records[i - 1];
            if (__atomic_load_n(&record.scope.active, __ATOMIC_ACQUIRE) && record.scope.thread == thread)
                return &record;
        }
        return nullptr;
    }
};

struct Replay {
    unsigned count {};
    uint32_t last {};
    uint32_t newest {};
    uint16_t context {};
    bool contextValid {};
    bool multipleContexts {};

    void add(const Ring &ring, uint32_t value) {
        if (!count) {
            newest = value;
            context = ring.context;
            contextValid = ring.contextValid;
        } else {
            const uint32_t distance = value - newest;
            if (distance && distance < (1U << 31)) newest = value;
            if (contextValid != ring.contextValid || (contextValid && context != ring.context)) multipleContexts = true;
        }
        last = value;
        ++count;
    }
};

template <class Native, class Before, class After>
auto observe(Native native, Before before, After after) -> decltype(native()) {
    before();
    if constexpr (__is_same(decltype(native()), void)) {
        native();
        after();
    } else {
        auto result = native();
        after(result);
        return result;
    }
}

}
#endif
