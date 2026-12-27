// The part of the game owners.h works on, rebuilt from what it needs: a property table, per-character lists, add owner,
// the event bus. It sits in a block of memory at the addresses the known game version has. No game code.
#pragma once
#include "owners.h"

#include <sys/mman.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

struct FakeEstate {
    using O = hsh::Owners;
    struct Row { std::uint32_t key, state, capacity, size; std::uint32_t* owners; std::uint32_t unknown[4], home; std::uint8_t guid[16], active, pad[3]; };
    struct Person { std::uint32_t character, pad, capacity, size; std::uint32_t** owned; };
    struct Event { std::uint32_t who, home; bool on; };
    static inline std::uint8_t* image = nullptr;
    static inline Row* rows = nullptr;
    static inline Person people[2];
    static inline std::uint32_t owners[3][8];
    static inline std::uint32_t* owned[2][8];
    static inline std::vector<Event> events;
    static inline bool story = false, takes = true;    // the story's switch for the house; whether add owner works
    static inline struct { std::uint32_t buckets, count; void* entries; std::uint8_t rest[0x48]; } gate{};

    template <class T> static T& At(std::uint32_t rva) { return *reinterpret_cast<T*>(image + rva); }
    static void Jump(std::uint32_t rva, void* to) {
        std::uint8_t code[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
        std::memcpy(code + 2, &to, 8);
        std::memcpy(image + rva, code, 12);
    }
    static void AddOwner(std::uint32_t who, std::uint32_t property) {
        if (!takes) return;
        for (int i = 0; i < 3; ++i) {
            Row& r = rows[i];
            if (r.key != property) continue;
            for (std::uint32_t k = 0; k < r.size; ++k) if (r.owners[k] == who) return;
            r.owners[r.size++] = who;
            for (Person& p : people) if (p.character == who) p.owned[p.size++] = &r.capacity;
            r.active = story;
            if (story) Tell({who, r.home, true});
        }
    }
    static void Tell(const Event& e) { events.push_back(e); }
    static void Publish(void* bus, const std::uint8_t* e, std::uint64_t) {
        if (bus != &gate) std::abort();
        std::uint32_t who, home;
        std::memcpy(&who, e + 0x8c, 4);
        std::memcpy(&home, e + 0x90, 4);
        Tell({who, home, e[0x94] != 0});
    }
    static void EndEvent(void*) {}
    static void Unlock(std::uint32_t* lock) { if (!(*lock & 0x1000000)) std::abort(); *lock &= ~0x1000000u; }

    static void Create() {
        void* m = mmap(nullptr, 0xe900000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (m == MAP_FAILED) std::abort();
        image = static_cast<std::uint8_t*>(m);
        Jump(O::kAddOwner, reinterpret_cast<void*>(&AddOwner));
        Jump(O::kPublish, reinterpret_cast<void*>(&Publish));
        Jump(O::kEndEvent, reinterpret_cast<void*>(&EndEvent));
        Jump(O::kUnlock, reinterpret_cast<void*>(&Unlock));
        At<void*>(O::kBus) = At<void*>(O::kGate) = &gate;
        At<std::uint8_t*>(O::kEventKind) = image + 0x1000;
        At<std::uint8_t*>(O::kListener) = image + O::kItemAdded;
        At<std::uint8_t*>(O::kListener + 8) = image + O::kItemRemoved;
        At<Person*>(O::kPeople) = people;
        At<std::uint16_t>(O::kPeople + 8) = 2;
        for (std::uint32_t i = 0; i < shvi_ps5_native_count; ++i) {
            shvi_ps5_native_state[i] = SHVI_NATIVE_BOUND;
            shvi_ps5_native_off[i] = shvi_ps5_native_rows[i].rva;
        }
        Load();
    }
    // A save after the fire: Jason and Lucia own the two other homes, nobody owns Key Lento. New records every time.
    static void Load() {
        static auto& old = *new std::vector<Row*>;  // kept: a late look at old records would show
        old.push_back(rows = new Row[3]());
        static const std::uint32_t keys[3] = {0x3bbf01dd, O::kProperty, 0xd11302f8}, homes[3] = {0x33d5374f, O::kHome, 0x1a31c7f5};
        for (int p = 0; p < 2; ++p) people[p] = {O::kResidents[p], 0, 8, 0, owned[p]};
        for (int i = 0; i < 3; ++i) {
            rows[i].key = keys[i]; rows[i].home = homes[i]; rows[i].owners = owners[i]; rows[i].capacity = 8;
            if (i == 1) { std::memcpy(rows[i].guid, O::kGuid, 16); continue; }
            rows[i].active = 1; rows[i].size = 2;
            for (int p = 0; p < 2; ++p) { owners[i][p] = O::kResidents[p]; owned[p][people[p].size++] = &rows[i].capacity; }
        }
        At<Row*>(O::kTable) = rows;
        At<std::uint16_t>(O::kTable + 8) = 3;
        events.clear();
    }
    static bool Ours() { const Row& r = rows[1]; return r.active == 1 && r.size == 2 && people[0].size == 3 && people[1].size == 3; }
    static bool Untouched() {
        return rows[1].active == 0 && rows[1].size == 0 && people[0].size == 2 && people[1].size == 2 && rows[0].size == 2 &&
               rows[2].size == 2 && owned[0][0] == &rows[0].capacity && owned[0][1] == &rows[2].capacity &&
               !(At<std::uint32_t>(O::kLock) & 0x10000ff);
    }
};
