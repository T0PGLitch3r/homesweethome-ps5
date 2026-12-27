// Makes Jason and Lucia owners of Key Lento, which is what turns on the bed, the stash and the safehouse icon.
//
// The PC mod calls three functions of the Xbox build: add owner, remove owner, set active. The PS5 build (01.002.001)
// was read on a console with finder/, and there:
//   add owner    is a function: (character, property). It lists the character on the property's row, works out the
//                row's "active" switch, and sends the game's ownership event when both turn out true.
//   set active   and
//   remove owner exist only inside larger routines. Both are short: change the row (under the table's lock where the
//                per-character lists are involved), then send the same ownership event with the new switch.
// So add owner is called, and the other two are done here the way the game does them, event included.
//
// The addresses are good for that one build only. Verify() refuses any other.
#pragma once
#include "natives_ps5.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace hsh {

class Owners {
public:
    static constexpr std::uint32_t kProperty = 0x85e736e9u, kHome = 0x4fdf20e8u;
    static constexpr std::uint32_t kResidents[2] = {0x072b3ff4u, 0xd058819fu};  // Jason, Lucia
    static constexpr std::uint8_t kGuid[16] = {0xa4, 0x88, 0x24, 0x03, 0xef, 0xae, 0x5e, 0x45,
                                               0xb5, 0x66, 0x59, 0x28, 0x27, 0x55, 0x1a, 0x52};
    enum Rva : std::uint32_t {
        // code
        kAddOwner = 0x559e480,    // void(u32 character, u32 property)
        kPublish = 0x47cca0,      // void(bus*, event*, 0)
        kEndEvent = 0x4786d0,     // void(event*)
        kUnlock = 0x17ade80,      // void(lock*), after an exclusive hold
        kCodeEnd = 0x8f68000,
        // data
        kTable = 0xb024548,       // {rows, u16 count}: every property
        kPeople = 0xb024518,      // {entries, u16 count}: per character, the rows it owns
        kLock = 0xb024150,        // guards kPeople
        kBus = 0xdcebcb8,         // pointer to the event bus
        kGate = 0xdcecd00,        // pointer to the map that says which properties the story has enabled
        kEventKind = 0xa030f70,   // the ownership event's function table
        kEventSpan = 0x9ab4920, kEventFill = 0x9c7b0ac,        // constants every event starts with
        kDiceScale = 0x9c7a50c, kDiceBase = 0x9c7a510, kDice = 0xabcebc8, kFrame = 0xe799610,
        kListener = 0xa10da40,    // the inventory listener's function table: item added, item removed, ...
        kItemAdded = 0x55a1990, kItemRemoved = 0x55a2960,
    };
    static constexpr std::size_t kEventSize = 0x98;
    using LogFn = void (*)(const char*);
    enum class Result { Unavailable, Already, Enabled, Failed };

    // Is this the build the addresses belong to? Call once the loader has bound the natives. The natives are spread
    // over the whole of the code, so a different build has them elsewhere; two pointers next to the property code
    // and the event's own table settle it.
    bool Verify(std::uintptr_t base, LogFn log) {
        log_ = log;
        base_ = 0;
        std::uint32_t bound = 0, moved = 0;
        for (std::uint32_t i = 0; i < shvi_ps5_native_count; ++i) {
            if (shvi_ps5_native_state[i] != SHVI_NATIVE_BOUND) continue;
            ++bound;
            moved += shvi_ps5_native_off[i] != shvi_ps5_native_rows[i].rva;
        }
        if (!base || !bound || moved * 100 > bound) {
            Log("ownership: another game version (%u functions, %u of them moved); left off.", bound, moved);
            return false;
        }
        base_ = base;
        const std::uintptr_t* listener = At<std::uintptr_t>(kListener);
        const std::uintptr_t kind = *At<std::uintptr_t>(kEventKind);
        if (listener[0] != base + kItemAdded || listener[1] != base + kItemRemoved || kind < base || kind >= base + kCodeEnd) {
            Log("ownership: the property code is not where it should be; left off.");
            base_ = 0;
            return false;
        }
        Log("ownership: known game version (%u functions, %u moved).", bound, moved);
        return true;
    }
    bool Usable() const { return base_ != 0; }
    bool Engaged() const { return engaged_; }
    bool OwnedNow() const {
        const Row* row = base_ ? Find() : nullptr;
        return row && Complete(row);
    }

    // `refresh`: when all is as wanted already, switch it off and on, so that the game looks at the house again.
    Result Enable(bool refresh) {
        Row* row = base_ ? Find() : nullptr;
        if (!row || !*At<void*>(kBus)) return Result::Unavailable;
        const bool known = engaged_ && Same(row);
        if (!known && Complete(row)) {
            if (refresh) { Switch(row, false); Switch(row, true); }
            engaged_ = false;
            return Result::Already;
        }
        if (row->size > 8) return Result::Unavailable;
        if (!known) {  // first time on this record: note what was there
            engaged_ = true;
            table_ = Table().rows;
            row_ = row;
            wasActive_ = row->active == 1;
            added_[0] = added_[1] = false;
        }
        for (int i = 0; i < 2; ++i) {
            if (Lists(row, kResidents[i])) continue;
            Fn<void(std::uint32_t, std::uint32_t)>(kAddOwner)(kResidents[i], kProperty);
            if (Find() != row || !Lists(row, kResidents[i])) {
                Log("ownership: the game did not take owner %d.", i);
                Disable();
                return Result::Failed;
            }
            added_[i] = true;
        }
        if (row->active != 1) Switch(row, true);  // the story has this house switched off after the fire
        return Result::Enabled;
    }

    // Puts back what Enable() changed. False when the lists could not be put back.
    bool Disable() {
        if (!engaged_) return true;
        engaged_ = false;
        Row* row = Find();
        if (!row || !Same(row)) {
            Log("ownership: the game has replaced its records; nothing to take back.");
            return true;
        }
        const bool was = row->active == 1;
        bool gone[2] = {}, ok = true;
        for (int i = 1; i >= 0; --i)
            if (added_[i]) { gone[i] = Remove(row, kResidents[i]); ok = ok && gone[i]; }
        if (row->active != wasActive_) Switch(row, wasActive_);  // tells the owners that are left
        if (was)
            for (int i = 1; i >= 0; --i)
                if (gone[i]) Send(kResidents[i], false);         // and the ones that are not
        added_[0] = added_[1] = false;
        return ok;
    }
    // Another save: its records are the game's own again.
    void Forget() { engaged_ = false; added_[0] = added_[1] = false; }

    void Report() const {
        const Row* row = base_ ? Find() : nullptr;
        if (!row) { Log("report: ownership: %s", base_ ? "no record of the house" : "not available"); return; }
        Log("report: ownership: owners=%u jason=%d lucia=%d active=%d story=%d ours=%d", row->size,
            Lists(row, kResidents[0]), Lists(row, kResidents[1]), row->active, StoryAllows(), engaged_);
    }

private:
    struct Row {
        std::uint32_t key, state, capacity, size;
        std::uint32_t* owners;
        std::uint32_t unknown[4];
        std::uint32_t home;
        std::uint8_t guid[16];
        std::uint8_t active, pad[3];
    };
    static_assert(sizeof(Row) == 64 && offsetof(Row, home) == 0x28 && offsetof(Row, active) == 0x3c);
    template <class T> struct Array { T* rows; std::uint16_t count, capacity; std::uint32_t pad; };
    static_assert(sizeof(Array<Row>) == 16);
    struct Person { std::uint32_t character, pad, capacity, size; std::uint32_t** owned; };  // each entry: a row's +8
    static_assert(sizeof(Person) == 24);
    struct GateEntry { std::uint32_t key, pad; const std::uint8_t* what; };
    struct GateMap { std::uint32_t buckets, count; const GateEntry* entries; std::uint8_t rest[0x40], flags; };
    static_assert(offsetof(GateMap, flags) == 0x50);

    std::uintptr_t base_ = 0;
    LogFn log_ = nullptr;
    bool engaged_ = false, wasActive_ = false, added_[2] = {};
    const Row* table_ = nullptr;
    const Row* row_ = nullptr;

    template <class... A> void Log(const char* fmt, A... a) const {
        if (!log_) return;  // Verify() was never called
        char line[220] = "HomeSweetHome: ";
        if constexpr (sizeof...(A) == 0) std::snprintf(line + 15, sizeof line - 15, "%s", fmt);
        else std::snprintf(line + 15, sizeof line - 15, fmt, a...);
        log_(line);
    }
    template <class T> T* At(std::uint32_t rva) const { return reinterpret_cast<T*>(base_ + rva); }
    template <class F> F* Fn(std::uint32_t rva) const { return reinterpret_cast<F*>(base_ + rva); }
    const Array<Row>& Table() const { return *At<Array<Row>>(kTable); }

    Row* Find() const {
        const Array<Row>& t = Table();
        if (!t.rows || t.count > 1024) return nullptr;
        for (std::uint16_t i = 0; i < t.count; ++i) {
            Row& r = t.rows[i];
            if (r.key != kProperty) continue;
            const bool sane = r.home == kHome && std::memcmp(r.guid, kGuid, sizeof kGuid) == 0 && r.size <= r.capacity &&
                              r.capacity <= 64 && (!r.capacity || r.owners);
            return sane ? &r : nullptr;
        }
        return nullptr;
    }
    bool Same(const Row* row) const { return row == row_ && Table().rows == table_; }
    static bool Lists(const Row* row, std::uint32_t who) {
        for (std::uint32_t i = 0; i < row->size; ++i) if (row->owners[i] == who) return true;
        return false;
    }
    static bool Complete(const Row* row) {
        return row->active == 1 && Lists(row, kResidents[0]) && Lists(row, kResidents[1]);
    }

    // Set active: the row's switch, then the event for every owner.
    void Switch(Row* row, bool on) const {
        row->active = on;
        for (std::uint32_t i = 0; i < row->size; ++i) Send(row->owners[i], on);
    }

    // "This character's home is now on/off." Field for field what the game builds in its three places.
    void Send(std::uint32_t who, bool on) const {
        alignas(32) std::uint8_t e[kEventSize + 0x28] = {};
        auto put = [&e](std::size_t at, auto v) { std::memcpy(e + at, &v, sizeof v); };
        put(0x00, base_ + kEventKind);
        put(0x08, std::uint16_t{0xffff});
        put(0x10, std::uint32_t{0x214});
        put(0x14, *At<const std::uint64_t>(kEventSpan));
        put(0x1e, std::uint16_t{0x108});
        put(0x30, ~std::uint64_t{0});
        put(0x38, ~std::uint32_t{0});
        std::uint64_t& dice = *At<std::uint64_t>(kDice);
        dice = std::uint64_t{static_cast<std::uint32_t>(dice)} * 0x5cdcfaa7u + (dice >> 32);
        const float roll = static_cast<float>(static_cast<std::int32_t>(dice & 0x3fffffff));
        put(0x3c, __builtin_fmaf(roll, *At<const float>(kDiceScale), *At<const float>(kDiceBase)));
        for (std::size_t i = 0; i < 8; ++i) put(0x40 + 4 * i, *At<const std::uint32_t>(kEventFill));
        put(0x60, std::uint32_t{0x1ffff});
        put(0x64, std::uint64_t{0xffffffff00000000u});
        put(0x6c, ~std::uint32_t{0});
        const std::uint32_t frame = *At<const std::uint32_t>(kFrame);
        put(0x80, frame);
        put(0x84, frame);
        put(0x88, std::uint8_t{2});
        put(0x8c, who);
        put(0x90, kHome);
        put(0x94, std::uint8_t{on});
        Fn<void(void*, void*, std::uint64_t)>(kPublish)(*At<void*>(kBus), e, 0);
        Fn<void(void*)>(kEndEvent)(e);
    }

    bool Lock() const {
        std::uint32_t* lock = At<std::uint32_t>(kLock);
        for (int i = 0; i < 1000000; ++i) {
            std::uint32_t v = __atomic_load_n(lock, __ATOMIC_SEQ_CST);
            if (!(v & 0x10000ffu) &&  // no reader, no writer
                __atomic_compare_exchange_n(lock, &v, v | 0x1000000u, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return true;
            __builtin_ia32_pause();
        }
        return false;
    }
    template <class T> static void Drop(T* list, std::uint32_t& size, std::uint32_t i) {
        std::memmove(list + i, list + i + 1, (size - i - 1) * sizeof(T));
        --size;
    }
    bool Remove(Row* row, std::uint32_t who) const {
        if (!Lock()) { Log("ownership: the property table stayed busy; an owner is left on the list."); return false; }
        for (std::uint32_t i = 0; i < row->size; ++i)
            if (row->owners[i] == who) { Drop(row->owners, row->size, i); break; }
        const Array<Person>& people = *At<Array<Person>>(kPeople);
        for (std::uint16_t p = 0; people.rows && p < people.count; ++p) {
            Person& person = people.rows[p];
            if (person.character != who) continue;
            for (std::uint32_t i = 0; person.owned && i < person.size; ++i)
                if (person.owned[i] == &row->capacity) { Drop(person.owned, person.size, i); break; }
            break;
        }
        Fn<void(void*)>(kUnlock)(At<void>(kLock));
        return true;
    }

    // What the game's own check says about the house. Only for the report.
    bool StoryAllows() const {
        const GateMap* g = *At<const GateMap*>(kGate);
        if (!g || !g->count) return true;
        for (std::uint32_t i = 0; g->entries && i < g->buckets; ++i)
            if (g->entries[i].key == kProperty) return g->entries[i].what && (*g->entries[i].what & 2);
        return !(g->flags & 2);
    }
};

}  // namespace hsh
