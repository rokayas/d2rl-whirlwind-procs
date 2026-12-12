// Runs the plugin's search for the game's routines on a copy of the game's code in a file, without the game, and
// its two hooks' decisions on a made-up game.
//
//   test_bind <image.bin> [expect]
//
// image.bin: the running game's image copied out of the D2RLoader process (the bytes from its base address on, so
// that an offset in the file is an offset in the image; the game's code is packed on disk and only there in memory).
// With "expect" it also compares what it found with the places read by hand in build 3.4.95041 under
// D2RLoader 1.3.1-beta, and it checks that a damaged copy is refused.
// The copy is of the game under D2RLoader 1.3.1-beta; none was made under 1.4.0-beta (nothing reads the game's memory
// from outside the game now), so the places under 1.4.0 are not compared here. They were read in the game by
// the plugin itself (2026-12-05): all as under 1.3.1, except that the cast routines' effect call goes to +0x3E2C100,
// the loader's jump in its .maho section to D2RCore.dll's SetupItemSkill (D2RCore +0xA29190). Instead, "expect" plays
// that change out on the 1.3.1 copy: it bends the two effect calls to such a jump, with this program standing in for
// D2RCore.dll (it exports a SetupItemSkill of its own), checks that it is taken, and that every other form is refused.
// Build: g++ -std=c++20 -O2 -DWHIRLWIND_PROCS_TEST -DWIN32_LEAN_AND_MEAN -DNOMINMAX -I sdk/include -static -o build/test_bind.exe tests/test_bind.cpp
// (without WIN32_LEAN_AND_MEAN, w64devkit's windows.h asks for headers it does not have)
#include "../src/whirlwind-procs.cpp"

#include <string>
#include <vector>

// The stand-ins for D2RCore.dll's SetupItemSkill, and for a routine it exports under another name.
struct CoreCall {
  int n = 0;
  void* game = nullptr; void* unit = nullptr; void* target = nullptr;
  int32_t skill = 0, level = 0, x = 0, y = 0, param = 0;
  int32_t* type = nullptr; int32_t* id = nullptr; int32_t* out_x = nullptr; int32_t* out_y = nullptr;
} g_core_call;
extern "C" __declspec(dllexport) int32_t SetupItemSkill(void* game, void* unit, int32_t skill, int32_t level, void* target, int32_t x, int32_t y,
                                                        int32_t* type, int32_t* id, int32_t* out_x, int32_t* out_y, int32_t param) {
  g_core_call = CoreCall{g_core_call.n + 1, game, unit, target, skill, level, x, y, param, type, id, out_x, out_y};
  return 55;
}
extern "C" __declspec(dllexport) int32_t OtherExport(void*, void*, int32_t, int32_t, void*, int32_t, int32_t, int32_t*, int32_t*, int32_t*, int32_t*, int32_t) {
  return 0;
}

namespace {
std::vector<std::string> g_lines;
void __cdecl test_log(const D2RL::PluginContext*, const char* message) noexcept {
  g_lines.emplace_back(message ? message : "");
  std::printf("  log: %s\n", message ? message : "");
}

int g_failed = 0;
void check(bool ok, const char* what) {
  std::printf("  %s  %s\n", ok ? "pass" : "FAIL", what);
  if (!ok) ++g_failed;
}

// A made-up game: one caster, one target, a Skills row for Whirlwind, and stand-ins for the game's routines that
// write down what they were asked.
constexpr int kState = 174;
uint8_t g_fake_game[0x200], g_caster[0x40], g_target[0x40], g_other[0x40], g_row[0x200];
bool g_uninterruptable = false, g_in_whirlwind = false;
int g_state_asked[2] = {}, g_states_asked = 0;

void* __fastcall fake_game_of(void* unit) { return unit == g_caster ? g_fake_game : nullptr; }
int32_t __fastcall fake_state_on(void* unit, int32_t state) {
  if (g_states_asked < 2) g_state_asked[g_states_asked] = state;
  ++g_states_asked;
  if (unit != g_caster) return 0;
  return state == kUninterruptable ? g_uninterruptable : state == kState ? g_in_whirlwind : 0;
}
const uint8_t* __fastcall fake_skill_row(uint8_t bank, int32_t skill) { return bank == 2 && skill == kWhirlwind ? g_row : nullptr; }

struct EffectCall {
  int n = 0;
  void* game = nullptr; void* unit = nullptr; void* target = nullptr;
  int32_t skill = 0, level = 0, x = 0, y = 0, param = 0;
} g_effect;
int32_t g_effect_answer = 1, g_effect_type = kNoUnit, g_effect_id = -1, g_effect_x = 0, g_effect_y = 0;
int32_t __fastcall fake_effect(void* game, void* unit, int32_t skill, int32_t level, void* target, int32_t x, int32_t y,
                               int32_t* type, int32_t* id, int32_t* out_x, int32_t* out_y, int32_t param) {
  g_effect = EffectCall{g_effect.n + 1, game, unit, target, skill, level, x, y, param};
  *type = g_effect_type;
  *id = g_effect_id;
  *out_x = g_effect_x;
  *out_y = g_effect_y;
  return g_effect_answer;
}
struct Told {
  int n = 0;
  void* unit = nullptr;
  int32_t skill = 0, level = 0, a = 0, b = 0, param = 0;
} g_told_unit, g_told_place;
void __fastcall fake_tell_unit(void* unit, int32_t skill, int32_t level, int32_t type, int32_t id, int32_t param) {
  g_told_unit = Told{g_told_unit.n + 1, unit, skill, level, type, id, param};
}
void __fastcall fake_tell_place(void* unit, int32_t skill, int32_t level, uint16_t x, uint16_t y, int32_t param) {
  g_told_place = Told{g_told_place.n + 1, unit, skill, level, x, y, param};
}
int g_game_unit = 0, g_game_place = 0;
int32_t __fastcall game_cast_at_unit(void*, int32_t, int32_t, void*, int32_t) { ++g_game_unit; return 77; }
int32_t __fastcall game_cast_at_place(void*, int32_t, int32_t, int32_t, int32_t, int32_t) { ++g_game_place; return 88; }

void put32(uint8_t* at, size_t offset, uint32_t v) { std::memcpy(at + offset, &v, 4); }
void reset() {
  g_effect = EffectCall{};
  g_told_unit = Told{};
  g_told_place = Told{};
  g_game_unit = g_game_place = g_states_asked = 0;
  g_effect_answer = 1;
  g_effect_type = kNoUnit;
  g_effect_id = -1;
  g_effect_x = g_effect_y = 0;
}
}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) {
    std::printf("usage: test_bind <image.bin> [expect]\n");
    return 2;
  }
  static D2RL::PluginApi api{};
  api.apiSize = D2RL::PluginApiSize;
  api.logInfo = test_log;
  api.logWarn = test_log;
  api.logError = test_log;
  static D2RL::PluginContext context{};
  context.contextSize = D2RL::PluginContextSize;
  context.abiVersion = D2RL_PLUGIN_ABI_VERSION;
  context.api = &api;
  g_ctx = &context;

  HANDLE file = CreateFileA(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  LARGE_INTEGER size{};
  if (file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &size)) {
    std::printf("cannot open %s\n", argv[1]);
    return 2;
  }
  auto* image = static_cast<uint8_t*>(VirtualAlloc(nullptr, static_cast<SIZE_T>(size.QuadPart), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  DWORD got = 0;
  if (!image || !ReadFile(file, image, static_cast<DWORD>(size.QuadPart), &got, nullptr) || got != size.QuadPart) {
    std::printf("cannot read %s\n", argv[1]);
    return 2;
  }
  CloseHandle(file);
  const auto base = reinterpret_cast<uintptr_t>(image);
  const char* missing = nullptr;

  std::printf("the image as it is (%lld bytes)\n", static_cast<long long>(size.QuadPart));
  const bool found = locate(base, &missing);
  if (missing) std::printf("  not found: %s\n", missing);
  check(found, "everything found, and the pieces fit together");
  const Game real = g_game;
  if (argc > 2 && found) {
    const auto rva = [&](const void* p) { return reinterpret_cast<uintptr_t>(p) - base; };
    check(rva(g_game.cast_at_unit) == 0x5896E0, "the cast at a target is at +0x5896E0");
    check(rva(g_game.cast_at_place) == 0x589820, "the cast at a place is at +0x589820");
    check(rva(reinterpret_cast<void*>(g_game.game_of)) == 0x48FF00, "the unit's game is asked at +0x48FF00");
    check(rva(reinterpret_cast<void*>(g_game.state_on)) == 0x3351B0, "the state test is at +0x3351B0");
    check(rva(reinterpret_cast<void*>(g_game.effect)) == 0x589930, "the effect routine is at +0x589930");
    check(rva(reinterpret_cast<void*>(g_game.tell_unit)) == 0x5390D0, "the clients are told of a cast at a target by +0x5390D0");
    check(rva(reinterpret_cast<void*>(g_game.tell_place)) == 0x5391A0, "the clients are told of a cast at a place by +0x5391A0");
    check(rva(reinterpret_cast<void*>(g_game.skill_row)) == 0x97790, "the Skills row is asked at +0x97790");
    check(rva(g_game.from_unit) == 0x583CB9, "the handler's cast at a target returns to +0x583CB9");
    check(rva(g_game.from_place) == 0x583CE6, "the handler's cast at a place returns to +0x583CE6");
    // The entries the loader would be shown are whole instructions with nothing relative in them.
    const uint8_t unit_entry[kEntryShown] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57};
    const uint8_t place_entry[kEntryShown] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56};
    check(std::memcmp(g_game.cast_at_unit, unit_entry, kEntryShown) == 0, "the cast at a target begins with the instructions expected");
    check(std::memcmp(g_game.cast_at_place, place_entry, kEntryShown) == 0, "the cast at a place begins with the instructions expected");

    // A damaged copy is refused, each time for a reason: the state the routines test, a call that goes elsewhere,
    // the handler's name.
    const auto damaged = [&](uintptr_t at, const char* what) {
      const uint8_t was = image[at];
      image[at] ^= 0x01;
      const char* why = nullptr;
      const bool still = locate(base, &why);
      image[at] = was;
      std::printf("  (damaged at +0x%llX: %s)\n", static_cast<unsigned long long>(at), why ? why : "found all the same");
      check(!still && why, what);
    };
    damaged(0x589728, "another state tested by the cast at a target: refused");
    damaged(0x58985D, "another state tested by the cast at a place: refused");
    damaged(0x5898D7, "the cast at a place running another effect routine: refused");
    damaged(0x583CB5, "the handler calling another routine: refused");
    damaged(0x1D3EBA2, "a handler of another name: refused");
    const char* again = nullptr;
    check(locate(base, &again) && std::memcmp(&g_game, &real, sizeof(real)) == 0, "the undamaged copy is found again, the same");

    // --- D2RLoader 1.4.0-beta's effect routine, played out on this copy ---
    std::printf("D2RLoader 1.4.0-beta's effect routine, played out on the copy\n");
    Range jumps{};
    check(code_section(base, kLoaderJumps, &jumps) && jumps.size >= 0x300, "the copy has the loader's .maho section, as code");
    const uint8_t* hit[2] = {};
    const bool unit_found = find(real.cast_at_unit, kUnitSpan, kUnitEffect, hit) == 1;
    uint8_t* const unit_call = const_cast<uint8_t*>(hit[0]) + 13;
    const bool place_found = find(real.cast_at_place, kPlaceSpan, kPlaceEffect, hit) == 1;
    uint8_t* const place_call = const_cast<uint8_t*>(hit[0]) + 16;
    check(unit_found && place_found && rva(unit_call) == 0x5897A2 && target_of(unit_call) == reinterpret_cast<const uint8_t*>(real.effect) &&
              target_of(place_call) == reinterpret_cast<const uint8_t*>(real.effect),
          "the two effect calls are found (the cast at a target's at +0x5897A2, as the game log under 1.4.0 named it)");
    uint8_t* const jump = const_cast<uint8_t*>(jumps.from) + 0x100;
    uint8_t* const pointer = const_cast<uint8_t*>(jumps.from) + 0x200;
    uint8_t* const outside = const_cast<uint8_t*>(jumps.from) - 0x100;  // in the image, before .maho
    uint8_t saved_unit[5], saved_place[5], saved_jump[6], saved_pointer[8], saved_outside[8];
    std::memcpy(saved_unit, unit_call, 5);
    std::memcpy(saved_place, place_call, 5);
    std::memcpy(saved_jump, jump, 6);
    std::memcpy(saved_pointer, pointer, 8);
    std::memcpy(saved_outside, outside, 8);
    const auto put_jump = [](uint8_t* at, const uint8_t* slot) {
      at[0] = 0xFF;
      at[1] = 0x25;
      const auto disp = static_cast<int32_t>(slot - (at + 6));
      std::memcpy(at + 2, &disp, 4);
    };
    const auto put_pointer = [](uint8_t* at, const void* to) {
      const auto v = reinterpret_cast<uintptr_t>(to);
      std::memcpy(at, &v, 8);
    };
    const auto bend = [](uint8_t* call, const uint8_t* to) {
      const auto disp = static_cast<int32_t>(to - (call + 5));
      std::memcpy(call + 1, &disp, 4);
    };
    const auto refused = [&](const char* what) {
      const char* why = nullptr;
      const bool still = locate(base, &why);
      std::printf("  (%s)\n", why ? why : "found all the same");
      check(!still && why, what);
    };
    g_test_core = GetModuleHandleW(nullptr);
    put_jump(jump, pointer);
    put_pointer(pointer, reinterpret_cast<const void*>(&SetupItemSkill));
    bend(unit_call, jump);
    bend(place_call, jump);
    const char* why = nullptr;
    const bool loader = locate(base, &why);
    if (why) std::printf("  not found: %s\n", why);
    check(loader && reinterpret_cast<const uint8_t*>(g_game.effect) == jump && g_game.effect_core == reinterpret_cast<const uint8_t*>(&SetupItemSkill),
          "the loader's jump to SetupItemSkill is taken as the effect routine; the plugin calls the jump, as the cast routines do");
    check(loader && g_game.cast_at_unit == real.cast_at_unit && g_game.cast_at_place == real.cast_at_place && g_game.game_of == real.game_of &&
              g_game.state_on == real.state_on && g_game.tell_unit == real.tell_unit && g_game.tell_place == real.tell_place &&
              g_game.skill_row == real.skill_row && g_game.from_unit == real.from_unit && g_game.from_place == real.from_place,
          "... and everything else is found as before");
    // A call through the jump reaches SetupItemSkill with all twelve arguments as given (its page made runnable for it).
    DWORD protect = 0;
    if (loader && VirtualProtect(jump, 6, PAGE_EXECUTE_READWRITE, &protect)) {
      int32_t type = 0, id = 0, x = 0, y = 0;
      g_core_call = CoreCall{};
      const int32_t answer = g_game.effect(g_fake_game, g_caster, 245, 16, g_target, 5100, 5200, &type, &id, &x, &y, 1);
      check(answer == 55 && g_core_call.n == 1 && g_core_call.game == g_fake_game && g_core_call.unit == g_caster && g_core_call.skill == 245 &&
                g_core_call.level == 16 && g_core_call.target == g_target && g_core_call.x == 5100 && g_core_call.y == 5200 && g_core_call.type == &type &&
                g_core_call.id == &id && g_core_call.out_x == &x && g_core_call.out_y == &y && g_core_call.param == 1,
            "a call through the jump reaches SetupItemSkill with all twelve arguments, and its answer comes back");
      VirtualProtect(jump, 6, protect, &protect);
    } else {
      check(false, "a call through the jump reaches SetupItemSkill (the jump could not be made runnable)");
    }
    // Every other form is refused, each time for a reason.
    put_pointer(pointer, reinterpret_cast<const void*>(&OtherExport));
    refused("the jump leading to a routine D2RCore.dll exports under another name: refused");
    put_pointer(pointer, reinterpret_cast<const void*>(&game_cast_at_unit));
    refused("... to a routine of D2RCore.dll it does not export: refused");
    put_pointer(pointer, reinterpret_cast<const void*>(real.effect));
    refused("... straight to the game's own effect routine (no form the plugin knows): refused");
    put_pointer(pointer, reinterpret_cast<const void*>(&SetupItemSkill));
    g_test_core = nullptr;
    refused("no D2RCore.dll in the process: refused");
    g_test_core = GetModuleHandleW(nullptr);
    jump[0] = 0xE9;
    refused("another kind of jump in .maho: refused");
    put_jump(jump, outside);
    put_pointer(outside, reinterpret_cast<const void*>(&SetupItemSkill));
    refused("the jump's pointer outside .maho: refused");
    put_jump(jump, pointer);
    put_jump(outside, pointer);
    bend(unit_call, outside);
    bend(place_call, outside);
    refused("the jump outside .maho: refused");
    bend(unit_call, jump);
    std::memcpy(place_call, saved_place, 5);
    refused("only the cast at a target calling the loader's jump (the two run different routines): refused");
    // Everything put back.
    std::memcpy(unit_call, saved_unit, 5);
    std::memcpy(place_call, saved_place, 5);
    std::memcpy(jump, saved_jump, 6);
    std::memcpy(pointer, saved_pointer, 8);
    std::memcpy(outside, saved_outside, 8);
    g_test_core = nullptr;
    check(locate(base, &again) && std::memcmp(&g_game, &real, sizeof(real)) == 0, "the copy as it was is found again, the same (the game's own effect routine)");
  }

  // --- the hooks' decisions on a made-up game ---
  std::printf("the hooks on a made-up game\n");
  g_game = Game{};
  g_game.game_of = fake_game_of;
  g_game.state_on = fake_state_on;
  g_game.effect = fake_effect;
  g_game.tell_unit = fake_tell_unit;
  g_game.tell_place = fake_tell_place;
  g_game.skill_row = fake_skill_row;
  g_cast_at_unit = game_cast_at_unit;
  g_cast_at_place = game_cast_at_place;
  g_fake_game[kGameBank] = 2;
  const int16_t state = kState;
  std::memcpy(g_row + kSkillState, &state, 2);
  put32(g_target, kUnitType, 1);
  put32(g_target, kUnitId, 4321);
  put32(g_other, kUnitType, 1);
  put32(g_other, kUnitId, 99);

  // Not bound yet: everything is the game's.
  g_bound = 0;
  g_uninterruptable = g_in_whirlwind = true;
  reset();
  check(at_unit(g_caster, 245, 16, g_target, 1) == 77 && g_game_unit == 1 && g_effect.n == 0, "before the plugin is ready a cast is the game's");
  g_bound = 1;

  // In Whirlwind, from the handler: the plugin runs the effect and tells the clients, with what it was given.
  reset();
  check(at_unit(g_caster, 245, 16, g_target, 1) == 1, "in Whirlwind, the handler's cast at a target is cast");
  check(g_game_unit == 0, "... without the game's routine (which would refuse it)");
  check(g_states_asked == 2 && g_state_asked[0] == kUninterruptable && g_state_asked[1] == kState, "... after asking for 'uninterruptable' and then for Whirlwind's own state, read from its Skills row");
  check(g_effect.n == 1 && g_effect.game == g_fake_game && g_effect.unit == g_caster && g_effect.target == g_target && g_effect.skill == 245 &&
            g_effect.level == 16 && g_effect.x == 0 && g_effect.y == 0 && g_effect.param == 1,
        "... the effect run once for the caster, with the skill, level, target and parameter given and no place");
  check(g_told_unit.n == 1 && g_told_unit.unit == g_caster && g_told_unit.skill == 245 && g_told_unit.level == 16 && g_told_unit.a == 1 &&
            g_told_unit.b == 4321 && g_told_unit.param == 1 && g_told_place.n == 0,
        "... the clients told once: the target's own type and id (the effect chose no other)");
  // The effect chose another target: that one is told.
  reset();
  g_effect_type = 1;
  g_effect_id = 99;
  check(at_unit(g_caster, 245, 16, g_target, 1) == 1 && g_told_unit.a == 1 && g_told_unit.b == 99, "a target the effect chose itself is the one the clients are told");
  // The effect cast nothing: 0, and nothing told.
  reset();
  g_effect_answer = 0;
  check(at_unit(g_caster, 245, 16, g_target, 1) == 0 && g_effect.n == 1 && g_told_unit.n == 0 && g_game_unit == 0, "an effect that casts nothing: 0, the clients told nothing");

  // Every other case is the game's own routine.
  reset();
  check(at_unit(g_caster, 245, 16, g_target, 0) == 77 && g_game_unit == 1 && g_effect.n == 0 && g_states_asked == 0,
        "a cast with 0 as its last argument (when struck, on death, the target on itself) is the game's, nothing asked");
  reset();
  check(at_unit(g_caster, 245, 16, g_target, 2) == 77 && g_game_unit == 1 && g_effect.n == 0, "... and so is one with any other last argument");
  reset();
  g_uninterruptable = false;
  check(at_unit(g_caster, 245, 16, g_target, 1) == 77 && g_game_unit == 1 && g_effect.n == 0, "a caster that is not uninterruptable (an ordinary attack): the game's");
  reset();
  g_uninterruptable = true;
  g_in_whirlwind = false;
  check(at_unit(g_caster, 245, 16, g_target, 1) == 77 && g_game_unit == 1 && g_effect.n == 0, "uninterruptable for another reason (a leap, a charge): the game's, which refuses as before");
  reset();
  g_in_whirlwind = true;
  check(at_unit(nullptr, 245, 16, g_target, 1) == 77 && at_unit(g_caster, 245, 16, nullptr, 1) == 77 && g_game_unit == 2 && g_effect.n == 0,
        "no caster or no target: the game's");
  reset();
  check(at_unit(g_other, 245, 16, g_target, 1) == 77 && g_game_unit == 1 && g_effect.n == 0, "a unit with no game: the game's");

  // The cast at a place.
  reset();
  check(at_place(g_caster, 64, 21, 5100, 5200, 1) == 1 && g_game_place == 0, "in Whirlwind, the handler's cast at a place is cast");
  check(g_effect.n == 1 && g_effect.target == nullptr && g_effect.x == 5100 && g_effect.y == 5200 && g_effect.skill == 64 && g_effect.level == 21 && g_effect.param == 1,
        "... the effect run with the place and no target");
  check(g_told_place.n == 1 && g_told_place.unit == g_caster && g_told_place.skill == 64 && g_told_place.level == 21 && g_told_place.a == 5100 &&
            g_told_place.b == 5200 && g_told_place.param == 1 && g_told_unit.n == 0,
        "... the clients told the place asked for (the effect chose no other)");
  reset();
  g_effect_x = 5111;
  g_effect_y = 5222;
  check(at_place(g_caster, 64, 21, 5100, 5200, 1) == 1 && g_told_place.a == 5111 && g_told_place.b == 5222, "a place the effect chose itself is the one the clients are told");
  reset();
  g_effect_answer = 0;
  check(at_place(g_caster, 64, 21, 5100, 5200, 1) == 0 && g_told_place.n == 0, "an effect that casts nothing at a place: 0, nothing told");
  reset();
  check(at_place(g_caster, 64, 21, 5100, 5200, 0) == 88 && g_game_place == 1 && g_effect.n == 0, "a cast at a place with 0 as its last argument is the game's");
  reset();
  g_in_whirlwind = false;
  check(at_place(g_caster, 64, 21, 5100, 5200, 1) == 88 && g_game_place == 1 && g_effect.n == 0, "... and so is one of a caster not in Whirlwind");

  // A Skills table whose Whirlwind row names no state, or the state the routines test: nothing is changed.
  g_in_whirlwind = true;
  for (const int16_t bad : {int16_t{0}, int16_t{-1}, static_cast<int16_t>(kUninterruptable)}) {
    std::memcpy(g_row + kSkillState, &bad, 2);
    for (auto& s : g_whirlwind_state) s = 0;
    reset();
    check(at_unit(g_caster, 245, 16, g_target, 1) == 77 && g_game_unit == 1 && g_effect.n == 0, "a Whirlwind row with no usable state: the game's");
  }
  // After the plugin is unloaded the hooks hand everything on.
  std::memcpy(g_row + kSkillState, &state, 2);
  for (auto& s : g_whirlwind_state) s = 0;
  g_bound = 2;
  reset();
  check(at_unit(g_caster, 245, 16, g_target, 1) == 77 && at_place(g_caster, 64, 21, 1, 2, 1) == 88 && g_effect.n == 0,
        "after unloading, every cast is the game's");


  std::printf("%s\n", g_failed ? "FAILED" : "all passed");
  return g_failed ? 1 : 0;
}
