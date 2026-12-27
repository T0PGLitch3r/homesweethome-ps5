// The finished mod inside the real PS5 runtime (engine, scheduler, native table, menu renderer), on this computer.
// The "loader" part is done here: every row the mod uses is bound to a stand-in handler with the VM's calling
// convention, the control page gets a game base, and shvi_ps5_runtime_tick drives frames as the console's hook does.
#include "fake_estate.h"
#include "fake_game.h"

#include "draw.h"
#include "game_profile.h"
#include "pad_map.h"
#include "runtime.h"

#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <utility>

extern "C" {
extern shvi_ps5_control_page* shvi_ps5_runtime_ctrl;
void shvi_ps5_runtime_tick(std::uint64_t frame);
}

namespace {
struct ViContext { std::uint64_t* args; std::uint64_t* ret; std::uint32_t argc, retc; };
FakeGame game;
using Handler = void (*)(ViContext*);

template <unsigned N> void Handle(ViContext* c) { game.Call(static_cast<hsh::Native>(N), c->args, c->argc, c->ret); }
template <std::size_t... I> void BindAll(std::index_sequence<I...>) {
    const Handler fns[] = {&Handle<I>...};
    FakeEstate::Create();  // the game's memory: the property table and, below, a handler at each native's address
    static shvi_ps5_control_page page{};
    page.magic = SHVI_PS5_CTRL_MAGIC;
    page.game_base = reinterpret_cast<std::uintptr_t>(FakeEstate::image);
    shvi_ps5_runtime_ctrl = &page;
    for (std::uint32_t r = 0; r < shvi_ps5_native_count; ++r) {
        shvi_ps5_native_state[r] = SHVI_NATIVE_REFUSED;
        for (unsigned n = 0; n < sizeof...(I); ++n)
            if (shvi_ps5_native_rows[r].id == hsh::kNativeIds[n].id) {
                FakeEstate::Jump(shvi_ps5_native_rows[r].rva, reinterpret_cast<void*>(fns[n]));
                shvi_ps5_native_state[r] = SHVI_NATIVE_BOUND;
            }
    }
}

std::uint64_t frame = 1;
void Frames(double seconds) {
    for (int i = 0; i < int(seconds * 100); ++i) { shvi_ps5_runtime_tick(++frame); usleep(10000); }
}
void Press(std::uint32_t b) {
    shvi_ps5_runtime_pad(b); shvi_ps5_runtime_tick(++frame);
    shvi_ps5_runtime_pad(0); shvi_ps5_runtime_tick(++frame);
}
void MenuCombo() {
    shvi_ps5_runtime_pad(SHVI_PAD_L1); shvi_ps5_runtime_tick(++frame);
    shvi_ps5_runtime_pad(SHVI_PAD_L1 | SHVI_PAD_R3); shvi_ps5_runtime_tick(++frame);
    shvi_ps5_runtime_pad(0); shvi_ps5_runtime_tick(++frame);
}
int Shot(const char* path) {
    constexpr std::uint32_t w = 1920, h = 1080;
    std::vector<std::uint32_t> px(w * h);
    for (std::uint32_t y = 0; y < h; ++y) for (std::uint32_t x = 0; x < w; ++x) px[y * w + x] = 0xFF405060u + (y / 24 << 8);
    shvi_ps5_surface s{px.data(), w, h, w, SHVI_PS5_FMT_B8G8R8A8};
    const int items = shvi_ps5_runtime_draw(&s);
    std::FILE* f = std::fopen(path, "wb");
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (std::uint32_t p : px) { const unsigned char c[3] = {static_cast<unsigned char>(p >> 16), static_cast<unsigned char>(p >> 8), static_cast<unsigned char>(p)}; std::fwrite(c, 1, 3, f); }
    std::fclose(f);
    return items;
}
std::string Read(const char* path) {
    std::string s; char b[512]; std::FILE* f = std::fopen(path, "rb"); if (!f) return s;
    for (std::size_t n; (n = std::fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
    std::fclose(f); return s;
}
bool Logged(const char* s) { return Read("ingame.log").find(s) != std::string::npos; }
}  // namespace

int main() {
    std::remove("ingame.log"); std::remove("hsh_data/HomeSweetHome.ini");
    std::remove("hsh_data/HomeSweetHome.early.ini"); std::remove("hsh_data/HomeSweetHome.early.ini.old");
    // The last session ended while the ownership was being switched on: the mod must start with it off.
    mkdir("hsh_data", 0777);
    std::fclose(std::fopen("hsh_data/ownership.try", "wb"));
    game.LoadBurnedSave();
    const auto burned = game.maps;
    shvi_ps5_runtime_config cfg{};
    cfg.log_path = "ingame.log";
    CHECK(shvi_ps5_runtime_start(&cfg) == SHVI_OK);             // as on the console: the mod loads first,
    BindAll(std::make_index_sequence<hsh::kNativeCount>{});     // then the loader binds the natives and hooks
    Frames(2.0); CHECK(game.maps == burned);
    Frames(2.0); CHECK(game.LooksFinished());
    CHECK(FakeEstate::Untouched() && access("hsh_data/ownership.try", F_OK) != 0 && Logged("the game closed while"));
    CHECK(Read("hsh_data/HomeSweetHome.ini").find("Ownership=0") != std::string::npos);
    CHECK(Shot("toast.ppm") == 4);                              // the "restored" message
    game.GoHome(); game.doorLoaded = true; Frames(2.0); CHECK(game.RoomsFinished() && game.doorCalls >= 1);

    MenuCombo(); Frames(0.1); CHECK(Shot("menu.ppm") > 20);
    CHECK(shvi_ps5_runtime_pad(SHVI_PAD_CROSS) == 0);           // the menu gets the button, the game doesn't
    shvi_ps5_runtime_tick(++frame); shvi_ps5_runtime_pad(0); Frames(0.3); CHECK(game.maps == burned);   // the switch puts the burned house back
    Shot("menu_off.ppm");
    Press(SHVI_PAD_CROSS); Frames(1.5); CHECK(game.LooksFinished());  // and restores it again
    // Bed, stash and map icon: on, watched until the game has survived it, off, on.
    Press(SHVI_PAD_DOWN); Press(SHVI_PAD_CROSS); Frames(0.1); CHECK(FakeEstate::Ours());
    CHECK(Read("hsh_data/HomeSweetHome.ini").find("Ownership=1") != std::string::npos);
    Shot("menu_owned.ppm");
    CHECK(access("hsh_data/ownership.try", F_OK) == 0); Frames(11.0); CHECK(access("hsh_data/ownership.try", F_OK) != 0);
    Press(SHVI_PAD_CROSS); Frames(0.1); CHECK(FakeEstate::Untouched() && game.LooksFinished());
    Press(SHVI_PAD_CROSS); Frames(0.1); CHECK(FakeEstate::Ours());
    Press(SHVI_PAD_UP); Press(SHVI_PAD_CROSS); Frames(0.3); CHECK(FakeEstate::Untouched() && game.maps == burned);
    Press(SHVI_PAD_CROSS); Frames(1.5); CHECK(FakeEstate::Ours() && game.LooksFinished());
    Press(SHVI_PAD_DOWN); Press(SHVI_PAD_DOWN); Press(SHVI_PAD_CROSS); CHECK(Read("hsh_data/HomeSweetHome.ini").find("Automatic=0") != std::string::npos);
    Press(SHVI_PAD_DOWN); Press(SHVI_PAD_CROSS); Frames(0.1); Shot("menu_message.ppm");  // save look: refused while restored
    CHECK(Read("hsh_data/HomeSweetHome.early.ini").empty() && Logged("Turn the restoration off first"));
    Press(SHVI_PAD_DOWN); Press(SHVI_PAD_CROSS);
    Press(SHVI_PAD_DOWN); Press(SHVI_PAD_CROSS); CHECK(Logged("report: state=3") && Logged("48 of 48 interior sets"));
    CHECK(Logged("report: ownership: owners=2 jason=1 lucia=1 active=1 story=1 ours=1"));
    // Turn it off, save the look from inside, then go back to the finished look: the saved file moves to .old.
    for (int i = 0; i < 5; ++i) Press(SHVI_PAD_UP);
    Press(SHVI_PAD_CROSS); Frames(0.3); game.maps[hsh::House::kInteriorMap] = true; game.insideHouse = true; Frames(0.3);
    for (int i = 0; i < 3; ++i) Press(SHVI_PAD_DOWN);
    Press(SHVI_PAD_CROSS);
    CHECK(Read("hsh_data/HomeSweetHome.early.ini").find("exterior_count=24") != std::string::npos);
    Press(SHVI_PAD_DOWN); Press(SHVI_PAD_CROSS);
    CHECK(Read("hsh_data/HomeSweetHome.early.ini").empty());
    CHECK(Read("hsh_data/HomeSweetHome.early.ini.old").find("[exterior]") != std::string::npos);
    Press(SHVI_PAD_CIRCLE); Frames(0.1);
    CHECK(shvi_ps5_runtime_pad(SHVI_PAD_CROSS) == SHVI_PAD_CROSS); shvi_ps5_runtime_pad(0);  // menu closed: the game gets them
    CHECK(shvi_ps5_runtime_live() == 1 && shvi_ps5_runtime_crashed() == 0);
    shvi_ps5_runtime_stop();
    std::puts("PASS: the mod inside the PS5 runtime.");
}
