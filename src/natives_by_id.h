// Calls the game's natives by their 64-bit id.
//
// The mod's own source (Home Sweet Home, PC) uses ids. ScriptHook VI binds by name, and the names of a few natives
// changed between engine versions. So the id is looked up in the table that is linked into this same image
// (runtime/natives_ps5.inc): whatever that row is called, it is the row the loader checked against the game.
#pragma once
#include <shvi/shvi.hpp>

#include "natives_ps5.h"

#include <cstdint>
#include <cstring>
#include <type_traits>

namespace hsh {

struct Vec3 {  // x and y share the first cell, z is in the second
    float x = 0, y = 0, z = 0, w = 0;
};
static_assert(sizeof(Vec3) == 16);

enum Native : unsigned {
    PLAYER_PED_ID,
    DOES_ENTITY_EXIST,
    GET_ENTITY_COORDS,
    LOADING_SCREEN_ACTIVE,
    IPL_ACTIVE,
    REQUEST_IPL,
    REMOVE_IPL,
    INTERIOR_BY_GUID,
    INTERIOR_AT_COORDS,
    INTERIOR_FROM_ENTITY,
    INTERIOR_VALID,
    INTERIOR_READY,
    INTERIOR_LOCATION,
    SET_ACTIVE,
    SET_ACTIVATE,
    SET_DEACTIVATE,
    HAS_FLOW_FLAG,
    kRequiredNatives,
    // the workshop door: without these the house still works
    DOOR_LOADED = kRequiredNatives,
    DOOR_CONTROL,
    // the parked car: owning the house can make the game move it
    LAST_VEHICLE,
    VEHICLE_IN_USE,
    ENTITY_HEADING,
    SET_COORDS,
    SET_HEADING,
    kNativeCount
};

struct NativeId {
    std::uint64_t id;
    const char* label;
};
inline constexpr NativeId kNativeIds[kNativeCount] = {
    {0x6471F11FF69D8A77ull, "PLAYER_PED_ID"},
    {0xD1F0E9882BD42914ull, "DOES_ENTITY_EXIST"},
    {0x6C660BB25792A0F9ull, "GET_ENTITY_COORDS"},
    {0x6F9A64F38E2B40A7ull, "GET_IS_LOADING_SCREEN_ACTIVE"},
    {0xEF42C48328864646ull, "IS_IPL_ACTIVE_HASH"},
    {0x85651925A68983A5ull, "REQUEST_IPL_HASH"},
    {0x4BFEB469A5C1A308ull, "REMOVE_IPL"},
    {0xABBC7BD3B2060572ull, "interior by guid"},
    {0xA3B96F8F322C9361ull, "GET_INTERIOR_AT_COORDS"},
    {0xA89B909E4BE89767ull, "GET_INTERIOR_FROM_ENTITY"},
    {0xA6086093FE83E4CEull, "IS_VALID_INTERIOR"},
    {0x2BA240376BEA9F2Dull, "IS_INTERIOR_READY"},
    {0xC3D4FD797BAE1782ull, "GET_INTERIOR_LOCATION_AND_NAMEHASH"},
    {0xEDA0A7BDCD7EF35Dull, "IS_INTERIOR_ENTITY_SET_ACTIVE"},
    {0xEE3128C6E8B2F554ull, "ACTIVATE_INTERIOR_ENTITY_SET"},
    {0xF85AE000CC47E5D3ull, "DEACTIVATE_INTERIOR_ENTITY_SET"},
    {0xD0D3FDB70A5FEE95ull, "has flow flag"},
    {0x03F702CB2068322Bull, "DOOR_SYSTEM_GET_IS_PHYSICS_LOADED"},
    {0x395269F19E3F424Eull, "door control"},
    {0xF4F4E615D069188Dull, "GET_PLAYERS_LAST_VEHICLE"},
    {0xE5D157829F6B52FEull, "GET_VEHICLE_PED_IS_USING"},
    {0x91D0AAF83DCF226Aull, "GET_ENTITY_HEADING"},
    {0x53E25C7ADC65CCAEull, "SET_ENTITY_COORDS_NO_OFFSET"},
    {0xBA3B9AE430D463F9ull, "SET_ENTITY_HEADING"},
};

inline std::uint64_t g_nativeHash[kNativeCount];

// Finds every id's row. Returns false when a required one is not bound in this game; *missing names the first.
inline bool ResolveNatives(const char** missing) {
    const shvi_api* a = shvi::api();
    if (missing) *missing = nullptr;
    bool ok = true;
    for (unsigned n = 0; n < kNativeCount; ++n) {
        g_nativeHash[n] = 0;
        for (std::uint32_t r = 0; r < shvi_ps5_native_count; ++r) {
            if (shvi_ps5_native_rows[r].id != kNativeIds[n].id) continue;
            const std::uint64_t hash = SHVI_ENGINE_HASH_TAG | shvi_ps5_native_rows[r].hash;
            if (a->native_exists(hash)) g_nativeHash[n] = hash;
            break;
        }
        if (!g_nativeHash[n] && n < kRequiredNatives) {
            if (missing && !*missing) *missing = kNativeIds[n].label;
            ok = false;
        }
    }
    return ok;
}
inline bool Has(Native n) { return g_nativeHash[n] != 0; }

namespace detail {
template <class T>
inline void Push(const shvi_api* a, const T& v) {
    if constexpr (std::is_same_v<T, bool>) {
        a->native_push64(v ? 1u : 0u);
    } else if constexpr (sizeof(T) <= 8) {  // zero-extended, as the PC mod passes its cells
        std::uint64_t cell = 0;
        std::memcpy(&cell, &v, sizeof(T));
        a->native_push64(cell);
    } else {
        static_assert(sizeof(T) == 16);
        std::uint64_t cells[2];
        std::memcpy(cells, &v, sizeof(T));
        a->native_push64(cells[0]);
        a->native_push64(cells[1]);
    }
}
}  // namespace detail

template <class R = void, class... A>
inline R Call(Native n, const A&... args) {
    const shvi_api* a = shvi::api();
    if (!g_nativeHash[n]) {
        if constexpr (!std::is_void_v<R>) return R{};
        else return;
    }
    a->native_init(g_nativeHash[n]);
    (detail::Push(a, args), ...);
    const std::uint64_t* ret = a->native_call();
    if constexpr (std::is_same_v<R, bool>) {
        return ret && (ret[0] & 0xFF) != 0;
    } else if constexpr (!std::is_void_v<R>) {
        R out{};
        if (ret) std::memcpy(static_cast<void*>(&out), ret, sizeof(R));
        return out;
    }
}

}  // namespace hsh
