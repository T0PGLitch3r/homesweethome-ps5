#include "fake_estate.h"
#include "fake_game.h"

#include <string>

using namespace hsh;

namespace {
FakeGame game;
std::uint64_t now = 100000;
std::vector<std::uint64_t> cells;
std::uint64_t current, ret[4];
std::string lastTold;
bool verbose = false;

std::map<std::uint64_t, Native> byHash;  // engine hash -> which native, from the PS5 table
int Exists(std::uint64_t h) { return byHash.count(h); }
void Init(std::uint64_t h) { current = h; cells.clear(); std::memset(ret, 0, sizeof ret); }
void Push64(std::uint64_t v) { cells.push_back(v); }
std::uint64_t* CallIt() { game.Call(byHash.at(current), cells.data(), unsigned(cells.size()), ret); return ret; }

void Run(House& h, std::uint64_t ms) {
    for (std::uint64_t end = now + ms; now < end; now += 100) h.Tick();
}
void Fresh(House& h) {
    h.Init([] { return now; }, [](const char* s) { if (verbose) std::puts(s); }, [](const char* s) { lastTold = s; });
}
}  // namespace

int main(int argc, char**) {
    verbose = argc > 1;
    shvi_api api{};
    api.size = sizeof api;
    api.native_exists = Exists;
    api.native_init = Init;
    api.native_push64 = Push64;
    api.native_call = CallIt;
    shvi::api() = &api;

    // Every native the mod uses has a row in the PS5 table.
    const char* missing = "";
    CHECK(!ResolveNatives(&missing) && std::string(missing) == "PLAYER_PED_ID");  // nothing bound yet
    for (unsigned n = 0; n < kNativeCount; ++n) {
        int rows = 0;
        for (std::uint32_t r = 0; r < shvi_ps5_native_count; ++r)
            if (shvi_ps5_native_rows[r].id == kNativeIds[n].id) {
                byHash[SHVI_ENGINE_HASH_TAG | shvi_ps5_native_rows[r].hash] = Native(n);
                ++rows;
            }
        CHECK(rows == 1);
    }
    CHECK(byHash.size() == kNativeCount);
    CHECK(ResolveNatives(&missing) && !missing);

    // 1. A burned save loads far from the house: restored 3 s after it is playable, not before.
    {
        House h; Fresh(h); game.LoadBurnedSave();
        const auto burned = game.maps;
        game.loadingScreen = true; Run(h, 5000);
        CHECK(h.GetState() == State::Waiting && game.maps == burned);
        game.loadingScreen = false; Run(h, 2900);
        CHECK(game.maps == burned && game.mapWrites == 0);
        Run(h, 400);
        CHECK(h.GetState() == State::On && game.LooksFinished());
        // the house streams in when the player gets there
        const auto rooms = game.sets;
        CHECK(!game.RoomsFinished());
        game.GoHome(); game.doorLoaded = true; Run(h, 2000);
        CHECK(game.RoomsFinished() && game.doorCalls >= 1);
        Run(h, 20000); CHECK(game.doorCalls == 3);          // a few times per visit, not for ever
        // travel away and back: the game gives a new instance with its own sets and a new handle
        game.GoAway(); Run(h, 6000); game.sets = rooms; game.handle = 8;
        game.GoHome(); Run(h, 2000); CHECK(game.RoomsFinished());
        Run(h, 15000); CHECK(game.doorCalls == 6);
        // later changes by the game's own scripts stay
        game.sets[kHouseSets[5]] = true; const int w = game.setWrites; Run(h, 10000);
        CHECK(game.sets[kHouseSets[5]] && game.setWrites == w);
        // off is refused inside, then puts everything back
        game.insideHouse = true; Run(h, 200); CHECK(!h.TurnOff() && h.Restored() && lastTold == "Step outside the house first");
        game.insideHouse = false; Run(h, 200); CHECK(h.TurnOff() && !h.Restored());
        CHECK(game.maps == burned); CHECK(game.sets == rooms);
        Run(h, 30000); CHECK(game.maps == burned);          // and stays off
        game.loadingScreen = true; Run(h, 500); game.loadingScreen = false; Run(h, 6000);
        CHECK(!h.Restored() && game.maps == burned);        // also after a loading screen
        h.TurnOn(); Run(h, 1500); CHECK(h.GetState() == State::On && game.LooksFinished());
    }
    // 2. The save loads at the house: the burned shell stays until the intact house is there.
    {
        House h; Fresh(h); game = FakeGame{}; game.LoadBurnedSave(); game.GoHome(); game.houseStreams = false;
        Run(h, 4000);
        CHECK(h.GetState() == State::Loading && game.maps.at(House::kInteriorMap) && game.maps.at(House::kBurnedMap));
        game.houseStreams = true; Run(h, 500);
        CHECK(h.GetState() == State::On && game.LooksFinished()); Run(h, 1200); CHECK(game.RoomsFinished());
    }
    // 3. The house never reports ready: by hand everything is put back, on a save load the swap still happens.
    {
        House h; Fresh(h); h.automatic = false; game = FakeGame{}; game.LoadBurnedSave(); game.GoHome(); game.houseStreams = false;
        const auto burned = game.maps;
        Run(h, 5000); CHECK(!h.Restored() && game.maps == burned && h.GetWhy() == Why::Manual);
        h.TurnOn(); Run(h, 1000); CHECK(h.GetState() == State::Loading);
        Run(h, 16000); CHECK(!h.Restored() && h.GetWhy() == Why::TimedOut && game.maps == burned);
        House a; Fresh(a); Run(a, 4000); CHECK(a.GetState() == State::Loading); Run(a, 16000);
        CHECK(a.GetState() == State::On && game.LooksFinished());
    }
    // 4. Chapter 1 and unburned saves are left alone, also when loaded after a restored one.
    {
        House h; Fresh(h); game = FakeGame{}; game.LoadBurnedSave(); game.chapterOne = true;
        const auto before = game.maps; Run(h, 20000);
        CHECK(!h.Restored() && game.maps == before && game.mapWrites == 0 && h.GetWhy() == Why::Chapter1);
        h.TurnOn(); CHECK(!h.Restored() && game.mapWrites == 0);
        House u; Fresh(u); game.LoadBurnedSave(); game.maps[House::kBurnedMap] = false; Run(u, 20000);
        CHECK(!u.Restored() && game.mapWrites == 0 && u.GetWhy() == Why::NotBurned);
        // restored, then an early save, then a burned one again
        House r; Fresh(r); game.LoadBurnedSave(); Run(r, 4000); CHECK(r.Restored());
        game.loadingScreen = true; Run(r, 1000); game.LoadBurnedSave(); game.chapterOne = true;
        game.maps[House::kBurnedMap] = false; const auto early = game.maps; const int w = game.mapWrites;
        game.loadingScreen = false; Run(r, 15000);
        CHECK(!r.Restored() && game.maps == early && game.mapWrites == w);
        game.loadingScreen = true; Run(r, 1000); game.LoadBurnedSave(); game.loadingScreen = false; Run(r, 4000);
        CHECK(r.Restored() && game.LooksFinished());
        // loading another burned save restores it again, and off then gives that save's state back
        game.loadingScreen = true; Run(r, 1000); game.LoadBurnedSave(); const auto second = game.maps;
        game.loadingScreen = false; Run(r, 4000); CHECK(r.Restored() && game.LooksFinished());
        CHECK(r.TurnOff() && game.maps == second);
        // a loading screen that keeps the world (no save load) changes nothing
        r.TurnOn(); Run(r, 3000); const auto on = game.maps; const int w2 = game.mapWrites;
        game.loadingScreen = true; Run(r, 1000); game.loadingScreen = false; Run(r, 8000);
        CHECK(r.Restored() && game.maps == on && game.mapWrites == w2);
        CHECK(r.TurnOff() && game.maps == second);
        // the player missing for a moment (character switch) is no reason to touch anything
        r.TurnOn(); Run(r, 3000); const int w3 = game.mapWrites; game.player = false; Run(r, 1000); game.player = true; Run(r, 8000);
        CHECK(r.Restored() && game.mapWrites == w3);
    }
    // 5. The structure below the house is never taken for it.
    {
        House h; Fresh(h); game = FakeGame{}; game.LoadBurnedSave(); Run(h, 4000); game.GoHome(); game.wrongPlace = true;
        const int w = game.setWrites; Run(h, 5000); CHECK(game.setWrites == w);
        game.wrongPlace = false; game.guidWorks = false; Run(h, 2000); CHECK(game.RoomsFinished());  // found by coordinates
    }
    // 6. Look files: save one from an early house, use it, reject broken ones, read the PC mod's file.
    {
        House h; Fresh(h); game = FakeGame{}; game.LoadBurnedSave(); game.chapterOne = true;
        game.maps[House::kInteriorMap] = game.maps[House::kExteriorMap] = true; game.maps[House::kBurnedMap] = false;
        Run(h, 4000); CHECK(!h.SaveLook("look.ini") && lastTold == "Go inside the Key Lento house first");
        game.GoHome(true); Run(h, 200); const auto rooms = game.sets; const auto outside = game.maps;
        CHECK(h.SaveLook("look.ini") && h.CustomLook());
        House g; Fresh(g); CHECK(g.LoadLook("look.ini") && !g.LoadLook("no-such-file")); game.LoadBurnedSave();
        for (auto& s : game.sets) s.second = !s.second;
        Run(g, 4000); game.GoHome(); Run(g, 2000); CHECK(game.sets == rooms);
        for (auto& m : outside) if (m.first != House::kDebrisMap) CHECK(game.maps.at(m.first) == m.second);
        std::FILE* f = std::fopen("bad.ini", "wb"); std::fputs("[sets]\nb1944400=1\n[exterior]\nxyz=1\n=\n[", f); std::fclose(f);
        House b; Fresh(b); CHECK(!b.LoadLook("bad.ini") && !b.CustomLook());
        b.UsePreset(); game.LoadBurnedSave(); Run(b, 4000); CHECK(game.LooksFinished());
        House p; Fresh(p); CHECK(p.LoadLook(HSH_PC_PRESET)); game.LoadBurnedSave(); Run(p, 4000);
        CHECK(game.LooksFinished()); game.GoHome(); Run(p, 2000); CHECK(game.RoomsFinished());
        p.Report();
    }
    // 8. Ownership: with the house, back again when the game switches it off, gone with the house.
    {
        FakeEstate::Create();
        using E = FakeEstate;
        static int tries = 0, clears = 0;
        auto take = [&](House& h) {
            Fresh(h);
            h.trying = [](bool on) { ++(on ? tries : clears); };
            CHECK(h.owners.Verify(reinterpret_cast<std::uintptr_t>(E::image), [](const char* s) { if (verbose) std::puts(s); }));
        };
        for (const bool story : {false, true}) {
            E::story = story; E::Load(); tries = clears = 0;
            House h; take(h); game = FakeGame{}; game.LoadBurnedSave(); const auto burned = game.maps;
            Run(h, 2900); CHECK(E::Untouched());
            Run(h, 400); CHECK(h.Restored() && E::Ours() && E::events.size() == 2 && lastTold == "Key Lento is restored, and yours");
            CHECK(tries == 1 && clears == 0); Run(h, 11000); CHECK(tries == 1 && clears == 1);
            CHECK(E::events.size() == 2);                                    // nothing more while all is well
            E::rows[1].active = 0; Run(h, 2100); CHECK(E::Ours());           // the game's refresh switched it off
            // off: the lists, the switch and the maps are as before, and everybody has been told
            E::events.clear(); CHECK(h.TurnOff() && E::Untouched() && game.maps == burned);
            CHECK(E::events.size() == 2 && !E::events[0].on && !E::events[1].on);
            Run(h, 60000); CHECK(E::Untouched());
            h.TurnOn(); Run(h, 500); CHECK(E::Ours());
            // the bed and stash alone, off and on; not from inside
            game.GoHome(true); Run(h, 1500);
            CHECK(!h.SetWantOwners(false) && h.WantsOwners() && E::Ours() && lastTold == "Step outside the house first");
            game.insideHouse = false; Run(h, 200);
            CHECK(h.SetWantOwners(false) && E::Untouched() && h.Restored()); Run(h, 5000); CHECK(E::Untouched());
            CHECK(h.SetWantOwners(true) && E::Ours());
            // another save: new records, ours again; the old ones are not looked at
            game.loadingScreen = true; Run(h, 1000); E::Load(); game.LoadBurnedSave(); Run(h, 1000); CHECK(E::Untouched());
            game.loadingScreen = false; Run(h, 4000); CHECK(E::Ours() && h.Restored());
            // records replaced without a loading screen
            E::Load(); Run(h, 2100); CHECK(E::Ours()); E::Load(); CHECK(h.TurnOff() && E::Untouched());
            // an early save, where the house is Jason's anyway: hands off
            h.TurnOn(); Run(h, 500);
            game.loadingScreen = true; Run(h, 500); E::Load(); game.LoadBurnedSave(); game.chapterOne = true;
            game.maps[House::kBurnedMap] = false; E::rows[1].active = 1; E::rows[1].size = 1; E::owners[1][0] = Owners::kResidents[0];
            game.loadingScreen = false; Run(h, 20000);
            CHECK(!h.Restored() && E::rows[1].size == 1 && E::rows[1].active == 1 && E::events.empty());
            // somebody owned it before us: he keeps it
            E::Load(); game.LoadBurnedSave(); E::AddOwner(Owners::kResidents[0], Owners::kProperty); const auto was = E::rows[1].active;
            h.TurnOn(); Run(h, 500); CHECK(E::Ours() && h.TurnOff());
            CHECK(E::rows[1].size == 1 && E::owners[1][0] == Owners::kResidents[0] && E::rows[1].active == was && E::people[1].size == 2);
        }
        // the game refuses: the house stands, nothing is left behind
        E::story = false; E::takes = false; E::Load();
        House n; take(n); game = FakeGame{}; game.LoadBurnedSave(); Run(n, 60000);
        CHECK(n.Restored() && E::Untouched() && lastTold == "Key Lento is restored"); E::takes = true;
        // switched off in the settings: never touched
        House w; take(w); w.SetWantOwners(false); game.LoadBurnedSave(); Run(w, 60000); CHECK(w.Restored() && E::Untouched());
        // the parked car: the game takes it away when the house gets its owners; it comes back once the house is there
        for (const bool drives : {false, true}) {
            E::Load(); House c; take(c); game = FakeGame{}; game.LoadBurnedSave(); game.GoHome(); game.houseStreams = false;
            game.car = true; game.carAt[0] = -2340; game.carAt[1] = -5530; game.carAt[2] = 6; game.carHeading = 90;
            Run(c, 3500); CHECK(c.GetState() == State::Loading && game.carAt[0] == -2340);
            game.houseStreams = true; Run(c, 1000); CHECK(E::Ours() && game.carMoves == 0);
            game.carAt[0] = game.carAt[1] = 900; game.carHeading = 5; game.carInUse = drives; Run(c, 500);
            CHECK(game.carMoves == (drives ? 0 : 1) && (drives || (game.carAt[0] == -2340 && game.carAt[1] == -5530 && game.carHeading == 90)));
            game.carAt[0] = 0; Run(c, 60000); CHECK(game.carMoves == (drives ? 0 : 1));   // once, not for ever
        }
        // a car elsewhere is not our business
        E::Load(); House f; take(f); game = FakeGame{}; game.LoadBurnedSave(); game.car = true; Run(f, 4000);
        CHECK(E::Ours() && game.carMoves == 0);
        // another game version: refused, the house still works
        for (std::uint32_t i = 0; i < shvi_ps5_native_count; ++i) shvi_ps5_native_off[i] += 0x20;
        E::Load(); House v; Fresh(v); CHECK(!v.owners.Verify(reinterpret_cast<std::uintptr_t>(E::image), [](const char*) {}));
        game = FakeGame{}; game.LoadBurnedSave(); Run(v, 10000); CHECK(v.Restored() && E::Untouched());
    }
    std::puts("PASS: house restore, streaming, undo, save loads, chapter 1, look files, ownership, parked car.");
}
