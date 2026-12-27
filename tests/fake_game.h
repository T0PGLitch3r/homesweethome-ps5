// A small stand-in for GTA VI: map groups, one house interior with its sets, a player, a loading screen, a door.
// It checks the rules a real game would punish: no set access on an interior that is not loaded, no writes while
// a loading screen is up, only known map groups.
#pragma once
#include "house.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); std::fflush(stdout); std::exit(1); } } while (0)

struct FakeGame {
    std::map<std::uint64_t, bool> maps;
    std::map<std::uint32_t, bool> sets;
    bool loadingScreen = false, player = true, chapterOne = false, houseStreams = true;
    float x = 0, y = 0, z = 0;
    int handle = 7;           // the interior's current streaming handle
    bool insideHouse = false, wrongPlace = false, guidWorks = true;
    bool doorLoaded = false;
    int doorCalls = 0, mapWrites = 0, setWrites = 0;

    bool car = false, carInUse = false;       // the player's last car
    float carAt[3] = {}, carHeading = 0;
    int carMoves = 0;

    static constexpr int kLower = 99;  // the structure under the house: valid, ready, wrong place

    static bool IsPlayer(const std::uint64_t* a) { return a[0] == 0x1111 && a[1] == 0x2222; }
    static bool IsCar(const std::uint64_t* a) { return a[0] == 0x3333 && a[1] == 0x4444; }
    float Distance2() const { const float a = x - hsh::House::kHomeX, b = y - hsh::House::kHomeY; return a * a + b * b; }
    bool HouseLoaded() const { return houseStreams && maps.at(hsh::House::kInteriorMap) && Distance2() < 200.0f * 200.0f; }

    void Call(hsh::Native n, const std::uint64_t* a, unsigned argc, std::uint64_t* r) {
        using namespace hsh;
        auto args = [&](unsigned want) { CHECK(argc == want); };
        switch (n) {
        case PLAYER_PED_ID: args(0); if (player) { r[0] = 0x1111; r[1] = 0x2222; } break;
        case DOES_ENTITY_EXIST: args(2); CHECK(IsPlayer(a) || IsCar(a)); r[0] = IsCar(a) ? car : player; break;
        case GET_ENTITY_COORDS: {
            args(3); CHECK(IsPlayer(a) || (IsCar(a) && car));
            float v[4] = {x, y, z, 0};
            if (IsCar(a)) std::memcpy(v, carAt, sizeof carAt);
            std::memcpy(r, v, sizeof v);
            break; }
        case LOADING_SCREEN_ACTIVE: args(0); r[0] = loadingScreen; break;
        case IPL_ACTIVE: args(1); CHECK(maps.count(a[0])); r[0] = maps.at(a[0]); break;
        case REQUEST_IPL: case REMOVE_IPL:
            args(1); CHECK(maps.count(a[0])); CHECK(!loadingScreen); maps[a[0]] = n == REQUEST_IPL; ++mapWrites; break;
        case INTERIOR_BY_GUID: args(1); CHECK(a[0] == House::kInteriorGuid); r[0] = guidWorks && HouseLoaded() ? handle : 0; break;
        case INTERIOR_AT_COORDS: args(2); r[0] = HouseLoaded() ? handle : kLower; break;
        case INTERIOR_FROM_ENTITY: args(2); r[0] = insideHouse && HouseLoaded() ? handle : 0; break;
        case INTERIOR_VALID: args(1); r[0] = a[0] == kLower || (HouseLoaded() && a[0] == std::uint64_t(handle)); break;
        case INTERIOR_READY: args(1); r[0] = a[0] == kLower || (HouseLoaded() && a[0] == std::uint64_t(handle)); break;
        case INTERIOR_LOCATION: {
            args(3);
            float at[3] = {-2350.42578125f, -5530.53857422f, a[0] == kLower || wrongPlace ? 1.854f : 5.98151684f};
            std::memcpy(reinterpret_cast<void*>(a[1]), at, sizeof at);
            std::uint32_t name = 0x0c720b50;
            std::memcpy(reinterpret_cast<void*>(a[2]), &name, 4);
            break; }
        case SET_ACTIVE: case SET_ACTIVATE: case SET_DEACTIVATE: {
            args(n == SET_ACTIVE ? 2 : n == SET_ACTIVATE ? 4 : 3);
            CHECK(HouseLoaded() && a[0] == std::uint64_t(handle));
            const auto key = static_cast<std::uint32_t>(a[1]);
            CHECK(sets.count(key));
            if (n == SET_ACTIVE) { r[0] = sets[key]; break; }
            CHECK(!loadingScreen);
            sets[key] = n == SET_ACTIVATE; ++setWrites;
            break; }
        case HAS_FLOW_FLAG: args(1); CHECK(a[0] == House::kChapterOne); r[0] = chapterOne; break;
        case DOOR_LOADED: args(1); CHECK(a[0] == House::kWorkshopDoor); r[0] = doorLoaded; break;
        case DOOR_CONTROL:
            args(5); CHECK(doorLoaded && a[0] == House::kWorkshopDoor && a[1] == 1 && a[2] == 1 && a[3] == 0 && a[4] == 0);
            ++doorCalls; break;
        case LAST_VEHICLE: args(0); if (car) { r[0] = 0x3333; r[1] = 0x4444; } break;
        case VEHICLE_IN_USE: args(3); CHECK(IsPlayer(a)); if (carInUse) { r[0] = 0x3333; r[1] = 0x4444; } break;
        case ENTITY_HEADING: args(2); CHECK(IsCar(a) && car); std::memcpy(r, &carHeading, 4); break;
        case SET_COORDS:
            args(8); CHECK(IsCar(a) && car && !loadingScreen && a[4] == 0 && a[5] == 0 && a[6] == 0 && a[7] == 0);
            std::memcpy(carAt, a + 2, sizeof carAt); ++carMoves; break;
        case SET_HEADING: args(3); CHECK(IsCar(a) && car); std::memcpy(&carHeading, a + 2, 4); break;
        default: CHECK(!"unexpected native");
        }
    }

    // A save made after the fire, player across the map.
    void LoadBurnedSave() {
        for (std::uint32_t s : kHouseSets) sets[s] = false;
        sets[kHouseSets[0]] = sets[kHouseSets[21]] = true;
        maps.clear();
#define RULE(k) maps[k] = false
        RULE(hsh::House::kInteriorMap); RULE(hsh::House::kExteriorMap);
        maps[hsh::House::kBurnedMap] = maps[hsh::House::kDebrisMap] = true;
        struct R { std::uint64_t key; bool a, b, c, d; const char* l; bool cap; };
        const R ext[] = {
#include "exterior_rules.inc"
        };
        int i = 0;
        for (const R& e : ext) maps[e.key] = (i++ % 3) == 0;
        chapterOne = false;
        x = 500; y = 500; insideHouse = false;
    }
    void GoHome(bool in = false) { x = -2351; y = -5523; insideHouse = in; }
    void GoAway() { x = 500; y = 500; insideHouse = false; }
    bool LooksFinished() const {
        if (!maps.at(hsh::House::kInteriorMap) || !maps.at(hsh::House::kExteriorMap) || maps.at(hsh::House::kBurnedMap) ||
            maps.at(hsh::House::kDebrisMap)) return false;
        struct R { std::uint64_t key; bool a, b, c, d; const char* l; bool cap; };
        const R ext[] = {
#include "exterior_rules.inc"
        };
        std::size_t i = 0;
        for (const R& e : ext) if (maps.at(e.key) != (kPresetExterior[i++] != 0)) return false;
        return true;
    }
    bool RoomsFinished() const {
        for (std::size_t i = 0; i < hsh::kSets; ++i) if (sets.at(kHouseSets[i]) != (kPresetSets[i] != 0)) return false;
        return true;
    }
};
