// Key Lento, restored: the house logic of Home Sweet Home 0.4.0 (MIT, Home Sweet Home contributors) on the PS5
// natives. No drawing or pad code here; main.cpp drives it, tests/house_test.cpp runs it against a fake game.
//
// What it does, in the PC mod's own order:
//   1. Asks for the intact house's map groups (interior, exterior).
//   2. Takes the burned shell and the debris away and sets the renovation groups, once the interior is there.
//   3. Sets the interior's furniture and renovation sets whenever the house streams in.
//   4. Unlocks the workshop under the house.
//   5. Makes Jason and Lucia its owners (owners.h): bed, stash, map icon. A car the game moves for that is put back.
// Turning it off puts back every group, set and owner it changed.
//
// Not here: Lucia's own access to the stash and the Chapter 1 routine.
#pragma once
#include "natives_by_id.h"

#include "house_sets.h"
#include "owners.h"
#include "parked_vehicle.h"
#include "preset.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hsh {

using Clock = std::uint64_t (*)();      // milliseconds
using LogFn = void (*)(const char*);
using TellFn = void (*)(const char*);   // a short message for the player

constexpr std::size_t kSets = sizeof(kHouseSets) / sizeof(kHouseSets[0]);
static_assert(sizeof(kPresetSets) == kSets);

struct MapRule {
    std::uint64_t key;
    bool wanted;      // the group's state while the house is restored
    bool afterLoad;   // change it only once the intact house can take its place
    bool previous;    // state before we touched it
    bool touched;
    const char* label;
    bool capturable = false;  // part of the look: comes from the preset or the player's saved look
};

enum class State {
    Waiting,   // watching for a loaded save
    Off,       // nothing is changed
    Loading,   // asked for the intact house, burned shell still there
    On,
};
enum class Why { None, Chapter1, NotBurned, TurnedOff, Manual, TimedOut };

class House {
public:
    static constexpr std::uint64_t kInteriorMap = 0x084f4247a373a286ull;
    static constexpr std::uint64_t kExteriorMap = 0x2e4c4d8241503be9ull;
    static constexpr std::uint64_t kBurnedMap = 0xb4f08ac777fa0164ull;
    static constexpr std::uint64_t kDebrisMap = 0x99830caa3b7c34feull;
    static constexpr std::uint64_t kInteriorGuid = 0xe2289c634905fbc6ull;   // the game's own house script uses it
    static constexpr std::uint64_t kWorkshopDoor = 0x1e35a8a756c77ffbull;
    static constexpr std::uint32_t kChapterOne = 0x01612dbbu;
    static constexpr float kHomeX = -2351.63f, kHomeY = -5522.83f;
    static constexpr std::uint64_t kSettleMs = 3000;     // the save must be playable this long before a change
    static constexpr std::uint64_t kLoadLimitMs = 15000;
    static constexpr std::uint64_t kLayoutMs = 5000;     // after this the game's own scripts may change the look

    bool automatic = true;  // restore when a save after the fire loads
    Owners owners;
    void (*trying)(bool) = nullptr;  // told right before the ownership code first runs, and once it proved harmless

    void Init(Clock clock, LogFn log, TellFn tell) {
        now_ = clock;
        log_ = log;
        tell_ = tell;
        UsePreset();
    }

    State GetState() const { return state_; }
    Why GetWhy() const { return why_; }
    bool Restored() const { return state_ == State::On || state_ == State::Loading; }
    bool Nearby() const { return nearby_; }
    bool Playable() const { return playable_; }

    // One step. Call it a few times a second, on the script.
    void Tick() {
        const std::uint64_t t = now_();
        if (provenAt_ && provenAt_ != ~std::uint64_t{0} && t >= provenAt_) {  // the game is still running
            provenAt_ = ~std::uint64_t{0};
            if (trying) trying(false);
        }
        const shvi_entity_ref player = Call<shvi_entity_ref>(PLAYER_PED_ID);
        const bool there = (player.lo || player.hi) && !Call<bool>(LOADING_SCREEN_ACTIVE) &&
                           Call<bool>(DOES_ENTITY_EXIST, player);
        if (!there) {  // loading, or no player yet: change nothing until the save is playable
            if (playable_) Log("loading, or the player is gone; holding still.");
            playable_ = false;
            settled_ = false;
            interiorSuspended_ = true;
            return;
        }
        if (!playable_) {
            playable_ = true;
            playableSince_ = t;
        }

        const Vec3 p = Call<Vec3>(GET_ENTITY_COORDS, player, false);
        const float dx = p.x - kHomeX, dy = p.y - kHomeY, d2 = dx * dx + dy * dy;
        nearby_ = d2 < 150.0f * 150.0f;
        close_ = d2 < 60.0f * 60.0f;
        target_ = inside_ = 0;
        if (nearby_) {
            target_ = Handle();
            inside_ = Call<std::int32_t>(INTERIOR_FROM_ENTITY, player);
        } else {
            interiorSuspended_ = true;
        }

        if (!settled_) {
            if (t - playableSince_ < kSettleMs) return;
            settled_ = true;
            Review();
        }
        if (state_ == State::Loading) StepLoading(t);
        if (state_ != State::On) return;

        if (t >= nextStoryCheck_) {
            nextStoryCheck_ = t + 5000;
            if (Call<bool>(HAS_FLOW_FLAG, kChapterOne)) {  // an early save: that house is the game's own
                Forget(Why::Chapter1);
                return;
            }
        }
        if (t >= nextMaps_) {
            ApplyMaps(true);
            nextMaps_ = t + (nearby_ ? 1000 : 5000);
        }
        if (nearby_ && t >= nextSets_) {
            RefreshInterior(t);
            nextSets_ = t + 1000;
        }
        UpdateWorkshop(t);
        UpdateOwners(t);
        UpdateCar(player);
    }

    // The bed, the stash and the map icon: on with the house, or not at all.
    bool WantsOwners() const { return wantOwners_; }
    bool SetWantOwners(bool on) {
        if (!on && state_ == State::On && owners.Engaged()) {
            if (!playable_) { Tell("Wait until the game has loaded"); return false; }
            if (inside_ && inside_ == target_) { Tell("Step outside the house first"); return false; }
            wantOwners_ = false;
            ReleaseOwners();
            Tell("Bed, stash and map icon are off");
            return true;
        }
        wantOwners_ = on;
        if (on && state_ == State::On && playable_ && settled_) Tell(TakeOwners() ? kOwnedText : kNotOwnedText);
        return true;
    }

    // The player's own switch.
    void TurnOn() {
        if (Restored()) return;
        if (!playable_ || !settled_) { Tell("Wait until the game has loaded"); return; }
        if (Call<bool>(HAS_FLOW_FLAG, kChapterOne)) { Tell("Chapter 1: the house is still yours"); return; }
        Start(false);
    }
    bool TurnOff() {
        if (!Restored()) return true;
        if (!playable_) { Tell("Wait until the game has loaded"); return false; }
        if (inside_ && inside_ == target_) { Tell("Step outside the house first"); return false; }
        Stop(Why::TurnedOff);
        Tell("Key Lento is back to burned");
        return true;
    }

    void UsePreset() {
        for (std::size_t i = 0; i < kSets; ++i) look_[i] = kPresetSets[i] != 0;
        std::size_t n = 0;
        for (MapRule& r : rules_)
            if (r.capturable) r.wanted = kPresetExterior[n++] != 0;
        haveExterior_ = true;
        customLook_ = false;
    }
    bool CustomLook() const { return customLook_; }

    // Applies a changed look to the restored house.
    void Reapply() {
        if (state_ != State::On) return;
        layoutUntil_ = now_() + kLayoutMs;
        nextMaps_ = nextSets_ = 0;
    }

    // Reads the house the player stands in (restoration off) and writes it as a look file, the PC mod's format.
    bool SaveLook(const char* path) {
        if (Restored()) { Tell("Turn the restoration off first"); return false; }
        if (!Ready(target_) || inside_ != target_) { Tell("Go inside the Key Lento house first"); return false; }
        std::FILE* f = std::fopen(path, "wb");
        if (!f) { Tell("Couldn't write the look file"); return false; }
        bool ok = std::fprintf(f, "[house]\nbuild=1794606036\narchetype=0c720b50\nset_count=%u\nexterior_count=%u\n[sets]\n",
                               static_cast<unsigned>(kSets), static_cast<unsigned>(kExterior)) > 0;
        for (std::size_t i = 0; i < kSets && ok; ++i)
            ok = std::fprintf(f, "%08x=%d\n", kHouseSets[i], SetActive(target_, i) ? 1 : 0) > 0;
        if (ok) ok = std::fprintf(f, "[exterior]\n") > 0;
        for (const MapRule& r : rules_)
            if (r.capturable && ok)
                ok = std::fprintf(f, "%016llx=%d\n", static_cast<unsigned long long>(r.key), MapActive(r.key) ? 1 : 0) > 0;
        if (std::fclose(f) != 0) ok = false;
        if (!ok) { std::remove(path); Tell("Couldn't write the look file"); return false; }
        return LoadLook(path);
    }

    // Loads a look file (HomeSweetHome.early.ini from the PC mod works too). A bad file changes nothing.
    bool LoadLook(const char* path) {
        std::FILE* f = std::fopen(path, "rb");
        if (!f) return false;
        int sets[kSets], ext[kExterior];
        for (int& v : sets) v = -1;
        for (int& v : ext) v = -1;
        char line[128], section[16] = "";
        while (std::fgets(line, sizeof line, f)) {
            line[Until(line, '\r', '\n')] = 0;
            if (line[0] == '[') {
                line[1 + Until(line + 1, ']', ']')] = 0;
                std::snprintf(section, sizeof section, "%.15s", line + 1);
                continue;
            }
            char* eq = line + Until(line, '=', '=');
            if (!*eq || (eq[1] != '0' && eq[1] != '1') || eq[2]) continue;
            *eq = 0;
            char* end = nullptr;
            const std::uint64_t key = std::strtoull(line, &end, 16);
            if (end == line || *end) continue;
            if (std::strcmp(section, "sets") == 0) {
                for (std::size_t i = 0; i < kSets; ++i)
                    if (kHouseSets[i] == key) sets[i] = eq[1] - '0';
            } else if (std::strcmp(section, "exterior") == 0) {
                std::size_t n = 0;
                for (const MapRule& r : rules_)
                    if (r.capturable) {
                        if (r.key == key) ext[n] = eq[1] - '0';
                        ++n;
                    }
            }
        }
        std::fclose(f);
        for (int v : sets) if (v < 0) { Log("the look file is incomplete; keeping the finished look."); return false; }
        bool exterior = true;
        for (int v : ext) exterior = exterior && v >= 0;
        for (std::size_t i = 0; i < kSets; ++i) look_[i] = sets[i] != 0;
        haveExterior_ = exterior;  // an interior-only file leaves the renovation groups to the game
        std::size_t n = 0;
        for (MapRule& r : rules_)
            if (r.capturable) { if (exterior) r.wanted = ext[n] != 0; ++n; }
        customLook_ = true;
        return true;
    }

    // Everything needed to see from the log what the house is doing.
    void Report() {
        char s[220];
        std::snprintf(s, sizeof s, "report: state=%d why=%d playable=%d nearby=%d house=%d ready=%d inside=%d chapter1=%d look=%s",
                      static_cast<int>(state_), static_cast<int>(why_), playable_, nearby_, target_, Ready(target_),
                      inside_ && inside_ == target_, Call<bool>(HAS_FLOW_FLAG, kChapterOne),
                      customLook_ ? "saved" : "finished");
        Log(s);
        for (const MapRule& r : rules_) {
            std::snprintf(s, sizeof s, "report: map %016llx active=%d wanted=%d touched=%d %s",
                          static_cast<unsigned long long>(r.key), MapActive(r.key), r.wanted, r.touched, r.label);
            Log(s);
        }
        if (Ready(target_)) {
            unsigned same = 0;
            for (std::size_t i = 0; i < kSets; ++i) same += SetActive(target_, i) == look_[i];
            std::snprintf(s, sizeof s, "report: %u of %u interior sets match the look", same, static_cast<unsigned>(kSets));
            Log(s);
        }
        owners.Report();
        std::snprintf(s, sizeof s, "report: ownership wanted=%d switched back on %u times, car watched=%d", wantOwners_,
                      repairs_, car_.watching());
        Log(s);
        if (Has(DOOR_LOADED)) {
            std::snprintf(s, sizeof s, "report: workshop door loaded=%d", Call<bool>(DOOR_LOADED, kWorkshopDoor));
            Log(s);
        }
    }

private:
    MapRule rules_[28] = {
        {kInteriorMap, true, false, false, false, "original-interior"},
        {kExteriorMap, true, false, false, false, "intact-exterior"},
        {kBurnedMap, false, true, false, false, "burned-shell"},
        {kDebrisMap, false, true, false, false, "aftermath-debris"},
#include "exterior_rules.inc"
    };
    static constexpr std::size_t kExterior = 24;
    static_assert(sizeof(kPresetExterior) == kExterior);

    Clock now_ = nullptr;
    LogFn log_ = nullptr;
    TellFn tell_ = nullptr;

    State state_ = State::Waiting;
    Why why_ = Why::None;
    bool look_[kSets] = {}, previousSets_[kSets] = {};
    bool haveExterior_ = true, customLook_ = false;
    bool mapsPrepared_ = false, fromSave_ = false;
    bool playable_ = false, settled_ = false, nearby_ = false, close_ = false;
    bool interiorSuspended_ = true;
    int target_ = 0, inside_ = 0, ownedInterior_ = 0;
    std::uint64_t playableSince_ = 0, layoutUntil_ = 0, loadUntil_ = 0;
    std::uint64_t nextMaps_ = 0, nextSets_ = 0, nextStoryCheck_ = 0, nextDoor_ = 0;
    unsigned doorTries_ = 0, reported_ = ~0u;

    static constexpr const char* kOwnedText = "Yours again: bed, stash and map icon";
    static constexpr const char* kNotOwnedText = "Bed, stash and icon: not available";
    static constexpr house::Place kHomePlace{kHomeX, kHomeY, 8.42f, 0.0f};
    static constexpr std::uint64_t kProvenMs = 10000;
    bool wantOwners_ = true;
    unsigned repairs_ = 0;
    std::uint64_t nextOwners_ = 0, provenAt_ = 0;
    house::ParkedVehicle car_;
    shvi_entity_ref carRef_{};

    void Log(const char* s) const {
        char line[260];
        std::snprintf(line, sizeof line, "HomeSweetHome: %s", s);
        log_(line);
    }
    void Tell(const char* s) const {
        Log(s);
        tell_(s);
    }

    // Length of s up to the first a or b. The image uses only libc functions that are known to resolve in the game
    // (the ones the trainer uses), and strcspn / strchr are not among them.
    static std::size_t Until(const char* s, char a, char b) {
        std::size_t n = 0;
        while (s[n] && s[n] != a && s[n] != b) ++n;
        return n;
    }
    static bool MapActive(std::uint64_t key) { return Call<bool>(IPL_ACTIVE, key); }
    static void SetMap(std::uint64_t key, bool on) { Call(on ? REQUEST_IPL : REMOVE_IPL, key); }
    static bool SetActive(int id, std::size_t i) {
        return Call<bool>(SET_ACTIVE, id, static_cast<std::int32_t>(kHouseSets[i]));
    }
    static bool Ready(int id) { return id && Call<bool>(INTERIOR_VALID, id) && Call<bool>(INTERIOR_READY, id); }

    // The structure under the house can answer for the same coordinates: check where the interior really is.
    static bool IsMainHouse(int id) {
        if (!id || !Call<bool>(INTERIOR_VALID, id)) return false;
        alignas(16) unsigned char place[64] = {}, name[64] = {};
        Call(INTERIOR_LOCATION, id, shvi_p2u(place), shvi_p2u(name));
        float at[3];
        std::memcpy(at, place, sizeof at);
        const float x = at[0] + 2350.42578125f, y = at[1] + 5530.53857422f, z = at[2] - 5.98151684f;
        return x * x + y * y + z * z < 1.0f;
    }
    static int Handle() {
        const int exact = Call<std::int32_t>(INTERIOR_BY_GUID, kInteriorGuid);
        if (IsMainHouse(exact)) return exact;
        const int spatial = Call<std::int32_t>(INTERIOR_AT_COORDS, Vec3{-2353.32251f, -5531.104492f, 7.001284f, 0.0f});
        return IsMainHouse(spatial) ? spatial : 0;
    }

    void WriteSets(int id, const bool* values) {
        for (std::size_t i = 0; i < kSets; ++i) {
            if (SetActive(id, i) == values[i]) continue;
            const auto set = static_cast<std::int32_t>(kHouseSets[i]);
            if (values[i]) Call(SET_ACTIVATE, id, set, std::int32_t{0}, true);
            else Call(SET_DEACTIVATE, id, set, true);
        }
    }

    void PrepareMaps() {
        for (MapRule& r : rules_) {
            r.touched = false;
            r.previous = MapActive(r.key);
        }
        mapsPrepared_ = true;
        layoutUntil_ = now_() + kLayoutMs;
    }
    void ApplyMaps(bool houseThere) {
        if (!mapsPrepared_) return;
        for (MapRule& r : rules_) {
            if (r.capturable && !haveExterior_) continue;
            if (r.afterLoad && !houseThere) continue;
            if (r.capturable && r.touched && now_() > layoutUntil_) continue;  // the game changed it since: leave it
            if (MapActive(r.key) == r.wanted) continue;
            SetMap(r.key, r.wanted);
            r.touched = true;
        }
    }
    void ReleaseMaps() {
        if (!mapsPrepared_) return;
        for (MapRule& r : rules_)
            if (r.touched) {
                SetMap(r.key, r.previous);
                r.touched = false;
            }
        mapsPrepared_ = false;
    }

    // A save just became playable (or the game came back from a loading screen).
    void Review() {
        const bool chapterOne = Call<bool>(HAS_FLOW_FLAG, kChapterOne);
        const bool burned = MapActive(kBurnedMap);
        char s[120];
        std::snprintf(s, sizeof s, "save is playable: chapter1=%d burned=%d automatic=%d restored=%d", chapterOne, burned,
                      automatic, Restored());
        Log(s);
        if (chapterOne) { Forget(Why::Chapter1); return; }
        if (Restored()) {
            if (!burned && state_ == State::On) return;  // same session, or a save after the fire: still standing
            Forget(Why::None);                            // a newly loaded save: start over from its own state
            if (burned) Start(true);
            return;
        }
        if (why_ == Why::TurnedOff && burned) { state_ = State::Off; return; }  // the player said no this session
        if (!burned) { state_ = State::Off; why_ = Why::NotBurned; return; }
        if (automatic) Start(true);
        else { state_ = State::Off; why_ = Why::Manual; }
    }

    void Start(bool fromSave) {
        fromSave_ = fromSave;
        why_ = Why::None;
        PrepareMaps();
        ownedInterior_ = 0;
        interiorSuspended_ = true;
        nextSets_ = 0;
        nextStoryCheck_ = now_() + 5000;
        if (close_) {  // the player is at the house: keep the burned one under him until the intact one is there
            ApplyMaps(false);
            state_ = State::Loading;
            loadUntil_ = now_() + kLoadLimitMs;
            nextMaps_ = now_() + 1000;
            Tell("Bringing Key Lento back...");
        } else {
            ApplyMaps(true);
            state_ = State::On;
            nextMaps_ = now_() + 1000;
            Tell(TakeOwners() ? "Key Lento is restored, and yours" : "Key Lento is restored");
        }
    }

    void StepLoading(std::uint64_t t) {
        if (Ready(target_)) {
            Finish(t);
        } else if (t >= loadUntil_) {
            if (fromSave_) {  // what the PC mod does on a save load, wherever the player is
                Log("the interior did not report ready in time; swapping the maps anyway.");
                Finish(t);
            } else {
                Stop(Why::TimedOut);
                Tell("The house didn't load. Nothing changed");
            }
        } else if (t >= nextMaps_) {
            ApplyMaps(false);
            nextMaps_ = t + 1000;
        }
    }
    void Finish(std::uint64_t t) {
        ApplyMaps(true);
        state_ = State::On;
        layoutUntil_ = t + kLayoutMs;
        nextMaps_ = t + 1000;
        nextSets_ = 0;
        Tell(TakeOwners() ? "Key Lento is restored, and yours" : "Key Lento is restored");
    }

    static house::Place PlaceOf(shvi_entity_ref entity) {
        const Vec3 p = Call<Vec3>(GET_ENTITY_COORDS, entity, false);
        return {p.x, p.y, p.z, Call<float>(ENTITY_HEADING, entity)};
    }
    bool TakeOwners() {
        nextOwners_ = now_() + 2000;
        if (!wantOwners_ || !owners.Usable()) return false;
        // The game sends the last car to the chapter's home when a home is added: remember where it stands.
        car_.cancel();
        if (Has(LAST_VEHICLE) && Has(VEHICLE_IN_USE) && Has(ENTITY_HEADING) && Has(SET_COORDS) && Has(SET_HEADING)) {
            carRef_ = Call<shvi_entity_ref>(LAST_VEHICLE);
            if ((carRef_.lo || carRef_.hi) && Call<bool>(DOES_ENTITY_EXIST, carRef_)) car_.begin(PlaceOf(carRef_), kHomePlace, now_());
        }
        if (!provenAt_) {
            provenAt_ = now_() + kProvenMs;
            if (trying) trying(true);
        }
        const Owners::Result r = owners.Enable(true);
        char s[120];
        std::snprintf(s, sizeof s, "ownership: %s.", r == Owners::Result::Enabled ? "Jason and Lucia own the house"
                      : r == Owners::Result::Already ? "they own it already" : r == Owners::Result::Failed ? "failed, taken back"
                      : "no record of the house in this save");
        Log(s);
        owners.Report();
        return r == Owners::Result::Enabled || r == Owners::Result::Already;
    }
    void ReleaseOwners() {
        car_.cancel();
        if (!owners.Engaged()) return;
        Log(owners.Disable() ? "ownership: taken back." : "ownership: taken back in part; loading a save clears the rest.");
        owners.Report();
    }
    // The game can switch the house off again, or load its records anew: look every two seconds.
    void UpdateOwners(std::uint64_t t) {
        if (!wantOwners_ || !owners.Usable() || t < nextOwners_) return;
        nextOwners_ = t + 2000;
        if (owners.OwnedNow()) return;
        const Owners::Result r = owners.Enable(false);
        if (r != Owners::Result::Enabled) { nextOwners_ = t + 30000; return; }
        if (++repairs_ <= 5) Log("ownership: the game had switched it off; on again.");
        if (repairs_ >= 20) nextOwners_ = t + 30000;  // it keeps insisting: do not fight it all the time
    }
    void UpdateCar(shvi_entity_ref player) {
        if (!car_.watching()) return;
        const bool exists = Call<bool>(DOES_ENTITY_EXIST, carRef_);
        const shvi_entity_ref used = Call<shvi_entity_ref>(VEHICLE_IN_USE, player, false);
        const house::Place at = exists ? PlaceOf(carRef_) : house::Place{};
        switch (car_.observe(exists, used.lo || used.hi, at, Ready(target_), now_())) {
        case house::ParkedVehicle::Event::Return: {
            const house::Place& p = car_.place();
            Call(SET_COORDS, carRef_, Vec3{p.x, p.y, p.z + 0.3f, 0.0f}, false, false, false, 0.0f);
            Call(SET_HEADING, carRef_, p.heading);
            Log("the game had moved the parked car; put back.");
            break; }
        case house::ParkedVehicle::Event::Gone: Log("the game removed the parked car; nothing to put back."); break;
        default: break;
        }
    }

    void RefreshInterior(std::uint64_t t) {
        if (!Ready(ownedInterior_)) interiorSuspended_ = true;
        if (!Ready(target_)) return;
        if (target_ != ownedInterior_ || interiorSuspended_) {  // a new streaming instance: snapshot, then set
            ownedInterior_ = target_;
            for (std::size_t i = 0; i < kSets; ++i) previousSets_[i] = SetActive(target_, i);
            interiorSuspended_ = false;
            layoutUntil_ = t + kLayoutMs;
            reported_ = ~0u;
            Log("the house streamed in; setting its rooms.");
        }
        if (t <= layoutUntil_) {
            WriteSets(target_, look_);
            return;
        }
        unsigned changed = 0;
        for (std::size_t i = 0; i < kSets; ++i) changed += SetActive(target_, i) != look_[i];
        if (changed != reported_) {
            char s[120];
            std::snprintf(s, sizeof s, "%u of %u room sets differ from the look; leaving them to the game.", changed,
                          static_cast<unsigned>(kSets));
            Log(s);
            reported_ = changed;
        }
    }

    // The game's own unlock request, a few times per visit, only while the door is really there.
    void UpdateWorkshop(std::uint64_t t) {
        if (!nearby_) { doorTries_ = 0; return; }
        if (doorTries_ >= 3 || t < nextDoor_ || !Has(DOOR_LOADED) || !Has(DOOR_CONTROL)) return;
        nextDoor_ = t + 2000;
        if (!Call<bool>(DOOR_LOADED, kWorkshopDoor)) return;
        Call(DOOR_CONTROL, kWorkshopDoor, true, std::int32_t{1}, std::int32_t{0}, std::int32_t{0});
        if (++doorTries_ == 1) Log("workshop door unlocked.");
    }

    void Stop(Why why) {
        ReleaseOwners();
        // Only a verified, loaded house may be written to; a handle from before is worth nothing.
        if (ownedInterior_ && !interiorSuspended_ && target_ == ownedInterior_ && Ready(ownedInterior_))
            WriteSets(ownedInterior_, previousSets_);
        ReleaseMaps();
        ownedInterior_ = 0;
        interiorSuspended_ = true;
        state_ = State::Off;
        why_ = why;
    }
    // Another save is loaded: its house is the game's business. Drop our notes, write nothing.
    void Forget(Why why) {
        for (MapRule& r : rules_) r.touched = false;
        owners.Forget();
        car_.cancel();
        mapsPrepared_ = false;
        ownedInterior_ = 0;
        interiorSuspended_ = true;
        state_ = State::Off;
        why_ = why;
    }
};

}  // namespace hsh
