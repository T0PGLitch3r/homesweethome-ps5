// Home Sweet Home for PS5: the ScriptHook VI plugin around house.h. One script: the house a few times a second,
// the menu and the messages every frame. L1+R3 opens the menu.
#include "house.h"

#include "game_profile.h"

#include <shvi/ui.hpp>
#include <shvi/vi_ui.hpp>

#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" shvi_ps5_control_page* shvi_ps5_runtime_ctrl;  // runtime.cpp: where the loader put the game's address

namespace {

using namespace hsh;
namespace ui = shvi::ui;

#ifndef HSH_DATA_DIRS  // the tests use their own folder
// Loader v15.5 shows the console's /data to the game; without that, the game's own writable folder is used.
#define HSH_DATA_DIRS "/data/shvi/homesweethome", "/download0/homesweethome"
#endif

ui::InputQueue g_input;
House g_house;

struct Toast {
    std::string text;
    std::uint64_t until = 0;
} g_toast;

struct Files {
    std::string settings, look, guard;  // empty: nowhere to write, the mod runs on its defaults
} g_files;

std::uint64_t SteadyMs() {
    using namespace std::chrono;
    return static_cast<std::uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
void LogLine(const char* s) { shvi::api()->log(s); }
void Tell(const char* s) {
    g_toast.text = s;
    g_toast.until = SteadyMs() + 5000;
}

void FindFolder() {
    static const char* const dirs[] = {HSH_DATA_DIRS};
    for (const char* dir : dirs) {
        mkdir(dir, 0777);
        const std::string settings = std::string(dir) + "/HomeSweetHome.ini";
        std::FILE* f = std::fopen(settings.c_str(), "ab");  // creates it when missing, never empties it
        if (!f) continue;
        std::fclose(f);
        g_files.settings = settings;
        g_files.look = std::string(dir) + "/HomeSweetHome.early.ini";
        g_files.guard = std::string(dir) + "/ownership.try";
        LogLine(("HomeSweetHome: settings in " + std::string(dir)).c_str());
        return;
    }
    LogLine("HomeSweetHome: no writable folder; using the defaults, changes last until the game closes.");
}
void LoadSettings() {
    if (g_files.settings.empty()) return;
    if (std::FILE* f = std::fopen(g_files.settings.c_str(), "rb")) {
        char line[128];
        while (std::fgets(line, sizeof line, f)) {
            if (std::strncmp(line, "Automatic=", 10) == 0) g_house.automatic = line[10] != '0';
            if (std::strncmp(line, "Ownership=", 10) == 0) g_house.SetWantOwners(line[10] != '0');
        }
        std::fclose(f);
    }
    if (g_house.LoadLook(g_files.look.c_str())) LogLine("HomeSweetHome: using the saved look.");
}
void SaveSettings() {
    if (g_files.settings.empty()) return;
    std::FILE* f = std::fopen(g_files.settings.c_str(), "wb");
    if (!f) { Tell("Couldn't save the setting"); return; }
    std::fprintf(f, "[house]\n; 1 restores Key Lento when a save loads. 0 waits for the menu.\nAutomatic=%d\n"
                    "; 1 also makes the house yours again: bed, stash and map icon.\nOwnership=%d\n",
                 g_house.automatic ? 1 : 0, g_house.WantsOwners() ? 1 : 0);
    std::fclose(f);
}
// A file that exists only while the ownership code runs for the first time in a session. Still there at the next
// start: the game went down with it, so that part stays off until the player turns it on again.
void Trying(bool on) {
    if (g_files.guard.empty()) return;
    if (!on) { std::remove(g_files.guard.c_str()); return; }
    if (std::FILE* f = std::fopen(g_files.guard.c_str(), "wb")) std::fclose(f);
}
void CheckGuard() {
    if (g_files.guard.empty()) return;
    std::FILE* f = std::fopen(g_files.guard.c_str(), "rb");
    if (!f) return;
    std::fclose(f);
    Trying(false);
    g_house.SetWantOwners(false);
    SaveSettings();
    LogLine("HomeSweetHome: the game closed while the bed, stash and icon were being switched on; they are off now.");
    Tell("Bed and stash off: the game closed last time");
}

// Moves the saved look out of the way (a copy named .old stays). Line by line: fread and rename are not among the
// libc functions known to resolve in the game.
void RetireLook() {
    std::FILE* in = std::fopen(g_files.look.c_str(), "rb");
    if (!in) return;
    std::FILE* out = std::fopen((g_files.look + ".old").c_str(), "wb");
    if (!out) { std::fclose(in); return; }
    char line[128];
    bool ok = true;
    while (ok && std::fgets(line, sizeof line, in)) {
        const std::size_t n = std::strlen(line);
        ok = std::fwrite(line, 1, n, out) == n;
    }
    std::fclose(in);
    if (std::fclose(out) == 0 && ok) std::remove(g_files.look.c_str());
}

const char* StatusText(bool ready) {
    if (!ready) return "NOT SUPPORTED BY THIS GAME VERSION";
    switch (g_house.GetState()) {
    case State::Waiting: return "WAITING FOR YOUR SAVE";
    case State::Loading: return "BRINGING THE HOUSE BACK";
    case State::On: return "KEY LENTO: RESTORED";
    case State::Off: break;
    }
    switch (g_house.GetWhy()) {
    case Why::Chapter1: return "CHAPTER 1: NOTHING TO RESTORE";
    case Why::NotBurned: return "NOT BURNED IN THIS SAVE";
    case Why::TimedOut: return "THE HOUSE DIDN'T LOAD, TRY AGAIN";
    default: return "KEY LENTO: BURNED";
    }
}

void DrawToast(ui::Backend& backend, const ui::Style& st) {
    if (g_toast.text.empty()) return;
    if (SteadyMs() >= g_toast.until) { g_toast.text.clear(); return; }
    auto rect = [&](float x, float y, float w, float h, ui::Color c) {
        ui::DrawCmd d;
        d.x = x; d.y = y; d.w = w; d.h = h; d.color = c;
        backend.Draw(d);
    };
    auto text = [&](std::string s, float y, float scale, int font, ui::Color c) {
        ui::DrawCmd d;
        d.kind = ui::DrawCmd::Text;
        d.text = ui::FitText(s, st.width - 2 * st.padX, scale, font, st);
        d.x = st.x + st.padX; d.y = y; d.scale = scale; d.font = font; d.color = c;
        backend.Draw(d);
    };
    rect(st.x, st.y, st.width, 0.064f, st.header);
    rect(st.x, st.y, 0.0022f, 0.064f, st.accent);
    text("HOME SWEET HOME", st.y + 0.008f, st.subScale, st.boldFont, st.sectionText);
    text(g_toast.text, st.y + 0.030f, st.itemScale, st.font, st.text);
}

void ScriptMain(void*) {
    g_house.Init(&SteadyMs, &LogLine, &Tell);
    const char* missing = nullptr;
    const bool ready = ResolveNatives(&missing);
    if (!ready) {
        LogLine((std::string("HomeSweetHome: this game version has no \"") + missing + "\"; nothing will be changed.").c_str());
        Tell("Not supported by this game version");
    } else {
        FindFolder();
        LoadSettings();
        CheckGuard();
        g_house.trying = &Trying;
        g_house.owners.Verify(shvi_ps5_runtime_ctrl ? static_cast<std::uintptr_t>(shvi_ps5_runtime_ctrl->game_base) : 0, &LogLine);
        LogLine(g_house.automatic ? "HomeSweetHome: 0.4.0 for PS5 (2) started; Key Lento is restored when a save loads."
                                  : "HomeSweetHome: 0.4.0 for PS5 (2) started; automatic restoration is off.");
    }

    ui::Style style;
    style.accent = style.highlight = {214, 120, 40, 235};
    style.sectionText = {240, 160, 90, 255};
    bool restored = false, automatic = g_house.automatic, owned = g_house.WantsOwners();

    ui::Menu menu("HOME SWEET HOME");
    menu.Root()
        .Toggle("Key Lento restored", &restored, [&] {
            if (restored) g_house.TurnOn();
            else g_house.TurnOff();
        })
        .Hint("Cross: bring the house back, or undo it")
        .Toggle("Bed, stash and map icon", &owned, [&] {
            if (owned && !g_house.owners.Usable()) Tell("Not available in this game version");
            else if (g_house.SetWantOwners(owned)) SaveSettings();
            owned = g_house.WantsOwners() && g_house.owners.Usable();
        })
        .Hint("Makes the house Jason's and Lucia's again")
        .Toggle("Restore when a save loads", &automatic, [&] {
            g_house.automatic = automatic;
            SaveSettings();
        })
        .Hint("Only after the fire. Saved for next time")
        .Section("HOW IT LOOKS")
        .Button("Save the look of this house", [&] {
            if (g_files.look.empty()) Tell("No folder to save it in");
            else if (g_house.SaveLook(g_files.look.c_str())) Tell("This look will be used from now on");
        })
        .Hint("Stand inside it in an early save")
        .Button("Use the finished look", [&] {
            if (!g_files.look.empty()) RetireLook();
            g_house.UsePreset();
            g_house.Reapply();
            Tell("Finished, furnished house selected");
        })
        .Hint("All renovations done, all furniture in")
        .Section("HELP")
        .Button("Write a report to the log", [&] {
            g_house.Report();
            Tell("Written to /data/shvi/shvi.log");
        })
        .Hint("For when something looks wrong");

    owned = owned && g_house.owners.Usable();

    shvi::vi::EngineBackend backend;
    std::uint64_t nextTick = 0;
    for (;;) {
        restored = ready && g_house.Restored();
        for (ui::Action a; (a = g_input.Pop()) != ui::Action::None;) {
            // Without the natives the menu only shows why: opening, moving and closing still work.
            if (!ready && (a == ui::Action::Select || a == ui::Action::Left || a == ui::Action::Right)) continue;
            menu.Handle(a);
            restored = ready && g_house.Restored();  // the switch shows what happened, not what was asked for
        }
        const std::uint64_t t = SteadyMs();
        if (ready && t >= nextTick) {
            nextTick = t + 100;
            g_house.Tick();
        }
        if (menu.IsOpen()) {
            shvi::vi::DisableMenuControls();
            style.rootCaption = StatusText(ready);
            ui::Submit(backend, menu.Layout(style));
        }
        ui::Style toast = style;
        if (menu.IsOpen()) toast.y = 0.492f;  // right under the menu: the GPU overlay blurs text when the box it covers grows
        DrawToast(backend, toast);
        shvi::wait(0);
    }
}

}  // namespace

extern "C" SHVI_PLUGIN_EXPORT int shvi_plugin_load(const shvi_api* a) {
    if (!shvi_api_compatible(a)) return SHVI_E_ABI_MISMATCH;
    shvi::api() = a;
    const int rc = a->keyboard_register(&ui::InputQueue::OnKey, &g_input);
    if (rc != SHVI_OK) return rc;
    return a->script_register(SHVI_THIS_MODULE, ScriptMain, nullptr);
}
