// Whirlwind Procs - a D2RLoader plugin.
//
// Lets "chance to cast on attack" and "chance to cast on striking" work during Whirlwind: with the Rift runeword, a
// Whirlwind hit can now cast its Tornado and its Frozen Orb.
//
// How the game has it (read from its code, build 3.4.95041 under D2RLoader 1.3.1-beta; the original game's logic is
// the same, see D2MOO's SkillItem.cpp):
//   - Every hit of Whirlwind is a melee attack like any other: the game fires its "does a melee attack" and "does
//     melee damage" events for it, and the items' "cast a skill" handler ("OnHitOrAttack") rolls each chance.
//   - When a roll succeeds the handler asks one of two routines to cast the skill, at the target or at a place. Both
//     begin with the same test: a unit in the state "uninterruptable" casts nothing. Whirlwind puts its user in that
//     state from start to end (so that nothing breaks the spin), and so every roll won during Whirlwind is thrown
//     away. (A curse is cast by the target on itself, which is why those do work with Whirlwind.)
//   - After that test the two routines do very little: they run the skill's item effect (one routine, which keeps
//     and puts back what the caster was aiming at) and tell the clients what was cast.
// So the plugin hooks those two routines (through the loader) and, in exactly one case, does their few steps itself
// without the test: the cast is the attacker's own from the on-attack / on-striking handler - the only caller that
// gives 1 as the routines' last argument, every other one gives 0 - and the caster is uninterruptable because it is
// in Whirlwind's own state. Every other call - any other event (when struck, on death, on level-up), the target
// casting on itself, a caster not in Whirlwind - goes to the game's routine untouched.
//
// It runs where the game's server runs: in single player, and on the host of a TCP/IP game. A player who joins needs
// nothing for it; the casts happen on the host and are shown to everyone by the game itself.
//
// Every routine used is found by its byte pattern in the running game and checked against the others (both cast
// routines must test the same state with the same routine, run the same effect routine, and be the ones the
// handler calls). If one thing is not as expected the plugin does nothing but say so in its log.
//
// D2RLoader 1.4.0-beta (the same game build) changed one thing here: the effect routine the cast routines call is now
// the loader's own SetupItemSkill (in D2RCore.dll), reached through a jump in the loader's section of the game image.
// It does the same job - it hands everything to the game's own effect routine and gives back its answer, keeping the
// cast's game, unit, skill and level for the loader while that runs. The plugin accepts it only when it is exactly
// that jump to exactly that routine (see "the loader's own effect routine" below), and calls it the way the cast
// routines do. Under D2RLoader 1.3.1-beta the effect routine is still the game's own, as before.
//
// Why the last argument decides and not the caller's address: under D2RLoader the handler's cast is called from the
// loader's own core, not from the game's code, so an address in the game's handler is never what a hook sees.
#include <D2RLPlugin/api.h>

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

constexpr D2RL::PluginInfo kInfo{
    .infoSize = D2RL::PluginInfoSize,
    .abiVersion = D2RL_PLUGIN_ABI_VERSION,
    .id = "whirlwind-procs",
    .name = "Whirlwind Procs",
    .version = "1.0.1",
    .author = "rokayas",
    .description = "Chance to cast on attack and on striking works during Whirlwind.",
    .flags = D2RL::PluginFlags::Server | D2RL::PluginFlags::NativeHooks,
};

// --- logging ---------------------------------------------------------------------------------------------------------
const D2RL::PluginContext* g_ctx = nullptr;

void logf(bool warn, const char* format, ...) {
  if (!g_ctx) return;
  char text[900];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  if (warn) g_ctx->LogWarn(text);
  else g_ctx->LogInfo(text);
}

// --- the game's routines ---------------------------------------------------------------------------------------------
// (All of them take their arguments the ordinary way of 64-bit Windows.)
// The two cast routines: a unit casts an item's skill at a target, or at a place. 1 when it was cast.
using CastAtUnitFn = int32_t(__fastcall*)(void* unit, int32_t skill, int32_t level, void* target, int32_t param);
using CastAtPlaceFn = int32_t(__fastcall*)(void* unit, int32_t skill, int32_t level, int32_t x, int32_t y, int32_t param);
using GameOfFn = void*(__fastcall*)(void* unit);                // the game a unit is in
using StateOnFn = int32_t(__fastcall*)(void* unit, int32_t state);  // whether a unit is in a state
// The skill's item effect run for the caster. It may choose another target or place than it was given, and says so
// through the four out fields.
using EffectFn = int32_t(__fastcall*)(void* game, void* unit, int32_t skill, int32_t level, void* target, int32_t x,
                                      int32_t y, int32_t* target_type, int32_t* target_id, int32_t* out_x, int32_t* out_y,
                                      int32_t param);
// The clients told what was cast.
using TellUnitFn = void(__fastcall*)(void* unit, int32_t skill, int32_t level, int32_t target_type, int32_t target_id,
                                     int32_t param);
using TellPlaceFn = void(__fastcall*)(void* unit, int32_t skill, int32_t level, uint16_t x, uint16_t y, int32_t param);
using SkillRowFn = const uint8_t*(__fastcall*)(uint8_t bank, int32_t skill);  // a skill's row of the Skills table

struct Game {
  const uint8_t* cast_at_unit = nullptr;   // hooked
  const uint8_t* cast_at_place = nullptr;  // hooked
  GameOfFn game_of = nullptr;
  StateOnFn state_on = nullptr;
  EffectFn effect = nullptr;
  TellUnitFn tell_unit = nullptr;
  TellPlaceFn tell_place = nullptr;
  SkillRowFn skill_row = nullptr;
  const uint8_t* effect_core = nullptr;  // the loader's SetupItemSkill when `effect` is its jump to it, else null
  // Where the on-attack / on-striking handler's two calls return to: the attacker's cast at its target, and at a
  // place when it has no target. (They show that the handler is the one read; the decision does not rest on them.)
  const void* from_unit = nullptr;
  const void* from_place = nullptr;
};
Game g_game;
std::atomic<int> g_bound{0};  // 0 not yet, 1 found and hooked, -1 something is not as expected
CastAtUnitFn g_cast_at_unit = nullptr;    // the game's routines behind the hooks
CastAtPlaceFn g_cast_at_place = nullptr;

// What the code read above has, and the plugin relies on. Each is also part of a pattern below, so a game whose code
// has another number there is not matched.
constexpr int32_t kUninterruptable = 0x36;  // the state both cast routines test
constexpr int32_t kAttackerCasts = 1;       // the cast routines' last argument when the on-attack / on-striking
                                            // handler has the attacker cast; every other caller gives 0
constexpr int32_t kNoUnit = 6;              // "no unit" as a unit type: the effect chose no other target
constexpr size_t kUnitType = 0x00, kUnitId = 0x08;
constexpr size_t kGameBank = 0x106;         // which set of data tables the game uses (a byte)
// A Skills row: the state the skill puts its user in (aurastate), 16 bits. Whirlwind's own start routine reads it
// there (and gives it to the routine that sets a state on the unit).
constexpr size_t kSkillState = 0xA0;
constexpr int32_t kWhirlwind = 151;         // the skill's row
constexpr int kBanks = 8;

// The cast at a unit, from its entry: the arguments kept, the null tests, the unit's game (the call at +0x36), the
// state test (0x36 at +0x48, the call at +0x4F).
constexpr const char* kCastAtUnit =
    "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 70 49 8B F1 41 8B E8 44 8B F2 48 8B D9 48 85 "
    "C9 0F 84 ?? ?? ?? ?? 4D 85 C9 0F 84 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B F8 48 85 C0 0F 84 ?? ?? ?? ?? BA 36 00 00 00 "
    "48 8B CB E8";
constexpr size_t kUnitGameCall = 0x36, kUnitStateCall = 0x4F, kUnitSpan = 0x140;
// ... its effect call (no place, the target on the stack; the call at +13), "the effect chose no other target" (the
// type compared with 6), and the clients told (the call at +21).
constexpr const char* kUnitEffect = "89 44 24 30 89 44 24 28 48 89 74 24 20 E8 ?? ?? ?? ?? 85 C0 74";
constexpr const char* kUnitNoOther = "83 FF 06 75 ?? 48 8B CE E8";
constexpr const char* kUnitTell = "44 89 7C 24 28 44 8B CF 44 8B C5 89 44 24 20 41 8B D6 48 8B CB E8 ?? ?? ?? ?? B8 01 00 00 00";
// The cast at a place: the unit's game (the call at +0x2B), the state test (the call at +0x44).
constexpr const char* kCastAtPlace =
    "48 89 5C 24 10 48 89 6C 24 18 56 57 41 54 41 56 41 57 48 83 EC 70 41 8B E9 45 8B F0 44 8B FA 48 8B D9 48 85 C9 0F "
    "84 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B F0 48 85 C0 0F 84 ?? ?? ?? ?? BA 36 00 00 00 48 8B CB E8";
constexpr size_t kPlaceGameCall = 0x2B, kPlaceStateCall = 0x44, kPlaceSpan = 0x110;
// ... its effect call (the place, no target; the call at +16), the place the clients are told (the effect's own when
// it chose one, else the one asked for), and the clients told (the call at +23).
constexpr const char* kPlaceEffect = "89 7C 24 30 89 6C 24 28 48 89 4C 24 20 48 8B CE E8 ?? ?? ?? ?? 85 C0 74";
constexpr const char* kPlaceChoice = "8B 84 24 A0 00 00 00 85 C0 75 04 8B C5 EB 04 8B 7C 24 60";
constexpr const char* kPlaceTell =
    "44 89 64 24 28 44 0F B7 C8 45 8B C6 66 89 7C 24 20 41 8B D7 48 8B CB E8 ?? ?? ?? ?? B8 01 00 00 00";
// The on-attack / on-striking handler, where the attacker casts: a flag set on it, then the cast at its target (the
// call at +0x2B, its last argument 1) or, with no target, at a place (the call at +0x58, its last argument 1), then
// the flag taken off again.
constexpr const char* kHandlerCasts =
    "BA 00 00 00 10 41 B8 01 00 00 00 48 8B CF E8 ?? ?? ?? ?? 48 8B CF 48 85 F6 74 17 4C 8B CE C7 44 24 20 01 00 00 00 "
    "45 8B C6 8B D5 E8 ?? ?? ?? ?? EB 2B E8 ?? ?? ?? ?? 48 8B CF 8B D8 E8 ?? ?? ?? ?? 44 8B C8 C7 44 24 28 01 00 00 00 "
    "45 8B C6 89 5C 24 20 8B D5 48 8B CF E8 ?? ?? ?? ?? 48 8B CF 45 33 C0 BA 00 00 00 10 E8";
constexpr size_t kHandlerUnitCall = 0x2B, kHandlerPlaceCall = 0x58;
// ... and a little before that in the same handler: its name for the game's own log (the address at +3), and the
// skill's row asked of the Skills table (the game's bank, the skill; the call at +10).
constexpr const char* kHandlerName = "4C 8D 0D ?? ?? ?? ?? 4C 8B C6 8B 08 48 69 D9 C5 90 C6 6A";
constexpr const char* kHandlerRow = "41 0F B6 8F 06 01 00 00 8B D5 E8 ?? ?? ?? ?? 48 85 C0 0F 84 ?? ?? ?? ?? 0F B6 40 27 84 05";
constexpr size_t kHandlerBefore = 0x110;
constexpr char kHandlerIs[] = "OnHitOrAttack";
constexpr size_t kEntryShown = 16;  // bytes of a cast routine's entry the loader is shown (whole instructions)

struct Pattern {
  uint8_t byte[160];
  bool fixed[160];
  size_t size = 0;
};

Pattern parse(const char* text) {
  Pattern p;
  for (const char* c = text; *c && p.size < sizeof(p.byte);) {
    if (*c == ' ') {
      ++c;
      continue;
    }
    if (c[0] == '?') {
      p.byte[p.size] = 0;
      p.fixed[p.size++] = false;
    } else {
      const auto digit = [](char h) { return static_cast<uint8_t>(h <= '9' ? h - '0' : (h | 0x20) - 'a' + 10); };
      p.byte[p.size] = static_cast<uint8_t>(digit(c[0]) << 4 | digit(c[1]));
      p.fixed[p.size++] = true;
    }
    c += 2;
  }
  return p;
}

bool matches(const uint8_t* at, const Pattern& p) {
  for (size_t i = 0; i < p.size; ++i)
    if (p.fixed[i] && at[i] != p.byte[i]) return false;
  return true;
}

// Every place in [from, from + size) the pattern is at: how many, and the first two.
int find(const uint8_t* from, size_t size, const char* text, const uint8_t* first[2]) {
  const Pattern p = parse(text);
  int hits = 0;
  if (!p.size || size < p.size || !p.fixed[0]) return 0;
  const uint8_t* end = from + size - p.size;
  for (const uint8_t* at = from; at <= end; ++at) {
    at = static_cast<const uint8_t*>(std::memchr(at, p.byte[0], static_cast<size_t>(end - at) + 1));
    if (!at) break;
    if (!matches(at, p)) continue;
    if (hits < 2) first[hits] = at;
    ++hits;
  }
  return hits;
}

int32_t i32_at(const uint8_t* at) {
  int32_t v = 0;
  std::memcpy(&v, at, sizeof(v));
  return v;
}
// Where a `call rel32` at `at` goes.
const uint8_t* target_of(const uint8_t* at) { return at + 5 + i32_at(at + 1); }

struct Range {
  const uint8_t* from = nullptr;
  size_t size = 0;
  bool has(const uint8_t* p, size_t n = 1) const { return p >= from && n <= size && p <= from + size - n; }
};

// The game's code, when all of it can be read (the loader has it unpacked long before plugins load).
bool code_of(uintptr_t base, Range* image, Range* text) {
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + static_cast<uintptr_t>(dos->e_lfanew));
  if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
  *image = Range{reinterpret_cast<const uint8_t*>(base), nt->OptionalHeader.SizeOfImage};
  const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
    if (std::memcmp(section->Name, ".text\0\0", 8) != 0) continue;
    *text = Range{reinterpret_cast<const uint8_t*>(base) + section->VirtualAddress, section->Misc.VirtualSize};
    if (!image->has(text->from, text->size) || text->size < 0x100000) return false;
    for (const uint8_t* p = text->from; p < text->from + text->size;) {
      MEMORY_BASIC_INFORMATION info{};
      if (!VirtualQuery(p, &info, sizeof(info)) || info.State != MEM_COMMIT ||
          (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0)
        return false;
      p = static_cast<const uint8_t*>(info.BaseAddress) + info.RegionSize;
    }
    return true;
  }
  return false;
}

// Whether every byte of [p, p + n) can be read.
bool readable(const void* p, size_t n) {
  if (!p || !n) return false;
  const auto* at = static_cast<const uint8_t*>(p);
  const uint8_t* const end = at + n;
  if (end < at) return false;
  constexpr DWORD kRead = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
  while (at < end) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(at, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 ||
        (info.Protect & kRead) == 0)
      return false;
    at = static_cast<const uint8_t*>(info.BaseAddress) + info.RegionSize;
  }
  return true;
}

// The headers of the image (an EXE or DLL as it is in memory) at `base`, when they can be read.
const IMAGE_NT_HEADERS64* nt_of(uintptr_t base) {
  if (!base || !readable(reinterpret_cast<const void*>(base), sizeof(IMAGE_DOS_HEADER))) return nullptr;
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + static_cast<uintptr_t>(dos->e_lfanew));
  if (!readable(nt, sizeof(*nt)) || nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
  if (!readable(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER))) return nullptr;
  return nt;
}

// --- the loader's own effect routine ---------------------------------------------------------------------------------
// D2RLoader 1.4.0-beta puts a routine of its core in the place of the game's item skill effect routine. The game's
// three calls of that routine (the two cast routines' among them) now go to a jump the loader keeps in its section of
// the game image, ".maho": `jmp [rip+disp32]`, through a pointer that is in that section too, to D2RCore.dll's
// "SetupItemSkill". That routine takes the same twelve arguments, keeps the game, unit, skill and level for the loader's
// own use while it runs, hands all twelve unchanged to the game's own effect routine (which is still there, unchanged;
// D2RCore reaches it through its own table of the game's routines) and gives back what that returns. The plugin calls
// what the cast routines call - the jump - but only when it is exactly that: the jump in .maho, its pointer in .maho,
// leading into the code of D2RCore.dll, to the routine D2RCore exports as SetupItemSkill.
constexpr char kLoaderJumps[8] = {'.', 'm', 'a', 'h', 'o'};  // the section's name as a section header has it
constexpr const wchar_t* kLoaderCore = L"D2RCore.dll";
constexpr char kLoaderEffect[] = "SetupItemSkill";

#ifdef WHIRLWIND_PROCS_TEST
HMODULE g_test_core = nullptr;  // the test's stand-in for D2RCore.dll
#endif

HMODULE loader_core() {
#ifdef WHIRLWIND_PROCS_TEST
  if (g_test_core) return g_test_core;
#endif
  return GetModuleHandleW(kLoaderCore);
}

// The section of the image at `base` that has `name` (8 bytes, as in a section header), when it is code.
bool code_section(uintptr_t base, const char (&name)[8], Range* out) {
  const IMAGE_NT_HEADERS64* nt = nt_of(base);
  if (!nt) return false;
  const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
    if (std::memcmp(section->Name, name, 8) != 0) continue;
    if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 ||
        static_cast<uint64_t>(section->VirtualAddress) + section->Misc.VirtualSize > nt->OptionalHeader.SizeOfImage)
      return false;
    *out = Range{reinterpret_cast<const uint8_t*>(base) + section->VirtualAddress, section->Misc.VirtualSize};
    return true;
  }
  return false;
}

// Whether [p, p + n) is in one code section of the image at `base`.
bool in_code(uintptr_t base, const uint8_t* p, size_t n) {
  const IMAGE_NT_HEADERS64* nt = nt_of(base);
  if (!nt) return false;
  const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
    if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 &&
        Range{reinterpret_cast<const uint8_t*>(base) + section->VirtualAddress, section->Misc.VirtualSize}.has(p, n))
      return true;
  return false;
}

// Whether the image at `base` exports the routine at `p` under `name`.
bool exports_as(uintptr_t base, const uint8_t* p, const char* name) {
  const IMAGE_NT_HEADERS64* nt = nt_of(base);
  if (!nt || reinterpret_cast<uintptr_t>(p) <= base) return false;
  const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
  if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_EXPORT_DIRECTORY)) return false;
  const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
  if (!readable(exports, sizeof(*exports))) return false;
  const auto* functions = reinterpret_cast<const uint32_t*>(base + exports->AddressOfFunctions);
  const auto* names = reinterpret_cast<const uint32_t*>(base + exports->AddressOfNames);
  const auto* indexes = reinterpret_cast<const uint16_t*>(base + exports->AddressOfNameOrdinals);
  if (!exports->NumberOfNames || !readable(functions, exports->NumberOfFunctions * size_t{4}) ||
      !readable(names, exports->NumberOfNames * size_t{4}) || !readable(indexes, exports->NumberOfNames * size_t{2}))
    return false;
  const size_t length = std::strlen(name) + 1;
  for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
    const char* exported = reinterpret_cast<const char*>(base + names[i]);
    if (!readable(exported, length) || std::memcmp(exported, name, length) != 0) continue;
    return indexes[i] < exports->NumberOfFunctions && base + functions[indexes[i]] == reinterpret_cast<uintptr_t>(p);
  }
  return false;
}

// Whether `at`, where the cast routines' effect call goes, is the loader's jump to its SetupItemSkill (see above); then
// `core` is that routine.
bool loader_effect(uintptr_t base, const Range& image, const uint8_t* at, const uint8_t** core) {
  Range jumps;
  if (!code_section(base, kLoaderJumps, &jumps) || !image.has(jumps.from, jumps.size) || !jumps.has(at, 6) || !readable(at, 6) ||
      at[0] != 0xFF || at[1] != 0x25)
    return false;
  const uint8_t* pointer = at + 6 + i32_at(at + 2);
  if (!jumps.has(pointer, 8) || !readable(pointer, 8)) return false;
  uintptr_t to = 0;
  std::memcpy(&to, pointer, sizeof(to));
  const auto* routine = reinterpret_cast<const uint8_t*>(to);
  const auto module = reinterpret_cast<uintptr_t>(loader_core());
  if (!module || !in_code(module, routine, 0x20) || !readable(routine, 0x20) || !exports_as(module, routine, kLoaderEffect)) return false;
  *core = routine;
  return true;
}

#ifdef WHIRLWIND_PROCS_DIAG
// --- DIAGNOSTIC (only in a build with -DWHIRLWIND_PROCS_DIAG added to build.ps1's g++ line) ----------------------------
// When a routine the cast routines call is not where the plugin accepts it, this logs what each of them is: module,
// section, export, first bytes, and where jumps lead. It only reads memory of this process; nothing is changed.
void hex(const uint8_t* p, size_t n, char* out, size_t out_size) {
  size_t used = 0;
  out[0] = 0;
  if (!readable(p, n)) {
    std::snprintf(out, out_size, "(%zu bytes not readable)", n);
    return;
  }
  for (size_t i = 0; i < n && used + 4 < out_size; ++i) used += static_cast<size_t>(std::snprintf(out + used, out_size - used, i ? " %02X" : "%02X", p[i]));
}

// "<name> (+0xVA, 0xSIZE, flags 0x...)" of the section of the image at `base` that holds `p`.
void section_of(uintptr_t base, uintptr_t p, char* out, size_t size) {
  std::snprintf(out, size, "-");
  const IMAGE_NT_HEADERS64* nt = nt_of(base);
  if (!nt || p < base) return;
  const uintptr_t rva = p - base;
  const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
    const uint32_t span = s->Misc.VirtualSize ? s->Misc.VirtualSize : s->SizeOfRawData;
    if (rva >= s->VirtualAddress && rva < static_cast<uintptr_t>(s->VirtualAddress) + span) {
      char name[9] = {};
      std::memcpy(name, s->Name, 8);
      std::snprintf(out, size, "%s (+0x%lX, 0x%lX bytes, flags 0x%08lX)", name, static_cast<unsigned long>(s->VirtualAddress),
                    static_cast<unsigned long>(span), static_cast<unsigned long>(s->Characteristics));
      return;
    }
  }
  std::snprintf(out, size, "(in no section; image size 0x%lX)", static_cast<unsigned long>(nt->OptionalHeader.SizeOfImage));
}

// The name (or ordinal) under which the image at `base` exports the routine at `p`.
void export_of(uintptr_t base, uintptr_t p, char* out, size_t size) {
  std::snprintf(out, size, "none");
  const IMAGE_NT_HEADERS64* nt = nt_of(base);
  if (!nt || p < base) return;
  const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
  if (!dir.VirtualAddress || !dir.Size) return;
  const auto* exp = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
  if (!readable(exp, sizeof(*exp))) return;
  const auto* functions = reinterpret_cast<const uint32_t*>(base + exp->AddressOfFunctions);
  const auto* names = reinterpret_cast<const uint32_t*>(base + exp->AddressOfNames);
  const auto* ordinals = reinterpret_cast<const uint16_t*>(base + exp->AddressOfNameOrdinals);
  if (!readable(functions, exp->NumberOfFunctions * 4ull) || (exp->NumberOfNames && (!readable(names, exp->NumberOfNames * 4ull) || !readable(ordinals, exp->NumberOfNames * 2ull))))
    return;
  const uintptr_t rva = p - base;
  for (DWORD i = 0; i < exp->NumberOfFunctions; ++i) {
    if (functions[i] != rva) continue;
    for (DWORD j = 0; j < exp->NumberOfNames; ++j) {
      if (ordinals[j] != i) continue;
      const char* name = reinterpret_cast<const char*>(base + names[j]);
      if (readable(name, 1)) {
        std::snprintf(out, size, "%.80s (#%lu)", name, static_cast<unsigned long>(exp->Base + i));
        return;
      }
    }
    std::snprintf(out, size, "#%lu", static_cast<unsigned long>(exp->Base + i));
    return;
  }
}

// Where a jump at `p` leads, for the kinds of jump a thunk is made of; null when `p` is no such jump.
const uint8_t* jump_of(const uint8_t* p, const char** kind) {
  if (!readable(p, 16)) return nullptr;
  if (p[0] == 0xE9) {
    *kind = "jmp rel32";
    return p + 5 + i32_at(p + 1);
  }
  if (p[0] == 0xEB) {
    *kind = "jmp rel8";
    return p + 2 + static_cast<int8_t>(p[1]);
  }
  const size_t rex = (p[0] == 0x48 || p[0] == 0x40) ? 1 : 0;
  if (p[rex] == 0xFF && p[rex + 1] == 0x25) {
    const uint8_t* slot = p + rex + 6 + i32_at(p + rex + 2);
    *kind = "jmp [rip+disp32]";
    if (!readable(slot, 8)) return nullptr;
    uintptr_t to = 0;
    std::memcpy(&to, slot, 8);
    return reinterpret_cast<const uint8_t*>(to);
  }
  uintptr_t imm = 0;
  if (p[0] == 0x48 && p[1] == 0xB8 && p[10] == 0xFF && p[11] == 0xE0) {
    *kind = "mov rax, imm64; jmp rax";
    std::memcpy(&imm, p + 2, 8);
    return reinterpret_cast<const uint8_t*>(imm);
  }
  if (p[0] == 0x49 && (p[1] == 0xBA || p[1] == 0xBB) && p[10] == 0x41 && p[11] == 0xFF && (p[12] == 0xE2 || p[12] == 0xE3)) {
    *kind = "mov r10/r11, imm64; jmp r10/r11";
    std::memcpy(&imm, p + 2, 8);
    return reinterpret_cast<const uint8_t*>(imm);
  }
  if (p[0] == 0x68 && p[5] == 0xC7 && p[6] == 0x44 && p[7] == 0x24 && p[8] == 0x04 && p[13] == 0xC3) {
    *kind = "push imm32; mov [rsp+4], imm32; ret";
    const uint64_t lo = static_cast<uint32_t>(i32_at(p + 1)), hi = static_cast<uint32_t>(i32_at(p + 9));
    return reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(hi << 32 | lo));
  }
  return nullptr;
}

void describe(const char* label, const uint8_t* p, uintptr_t base, const Range& image, const Range& text, size_t show) {
  char module_section[200], game_section[200], exported[120], bytes[3 * 64 + 8];
  MEMORY_BASIC_INFORMATION info{};
  VirtualQuery(p, &info, sizeof(info));
  HMODULE module = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(p), &module);
  wchar_t wide[MAX_PATH] = L"";
  char path[MAX_PATH * 3] = "(no module)";
  if (module && GetModuleFileNameW(module, wide, MAX_PATH)) WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof(path), nullptr, nullptr);
  const char* file = std::strrchr(path, '\\') ? std::strrchr(path, '\\') + 1 : path;
  const auto mod = reinterpret_cast<uintptr_t>(module), at = reinterpret_cast<uintptr_t>(p);
  section_of(mod, at, module_section, sizeof(module_section));
  section_of(base, at, game_section, sizeof(game_section));
  export_of(mod, at, exported, sizeof(exported));
  const char* type = info.Type == MEM_IMAGE ? "image" : info.Type == MEM_MAPPED ? "mapped" : info.Type == MEM_PRIVATE ? "private" : "?";
  logf(true,
       "  %s: 0x%llX = game image +0x%llX (in the image: %s, in .text: %s); module %s (base 0x%llX, at +0x%llX), its section %s; "
       "the game image's section there: %s; export: %s; memory: allocation 0x%llX, %s, protect 0x%lX, state 0x%lX",
       label, static_cast<unsigned long long>(at), static_cast<unsigned long long>(at - base), image.has(p) ? "yes" : "no",
       text.has(p) ? "yes" : "no", file, static_cast<unsigned long long>(mod), static_cast<unsigned long long>(at - mod), module_section,
       game_section, exported, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(info.AllocationBase)), type,
       static_cast<unsigned long>(info.Protect), static_cast<unsigned long>(info.State));
  for (size_t done = 0; done < show; done += 64) {
    hex(p + done, show - done < 64 ? show - done : 64, bytes, sizeof(bytes));
    logf(true, "    bytes +%03zX: %s", done, bytes);
  }
}

// A routine the cast routines call: where it is called, what is there, and where its jumps lead (a few hops).
void follow(const char* what, const uint8_t* site, const uint8_t* target, uintptr_t base, const Range& image, const Range& text) {
  char bytes[3 * 8 + 8];
  hex(site, 5, bytes, sizeof(bytes));
  logf(true, "%s: called at game image +0x%llX (%s)", what, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(site) - base), bytes);
  const uint8_t* p = target;
  for (int hop = 0; hop < 5 && p; ++hop) {
    const char* kind = nullptr;
    const uint8_t* next = jump_of(p, &kind);
    describe(hop == 0 ? "goes to" : "then at", p, base, image, text, next ? 32 : (text.has(p) && hop == 0 ? 48 : 192));
    if (!next) break;
    logf(true, "    that is a %s to 0x%llX", kind, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(next)));
    p = next;
  }
}

void explain(uintptr_t base, const Range& image, const Range& text, const uint8_t* at_unit, const uint8_t* at_place, const uint8_t* casts,
             const uint8_t* const sites[6], const uint8_t* const targets[6]) {
  static const char* const what[6] = {"the unit's game (game_of)",   "the state test (state_on)",     "the effect (effect)",
                                      "clients told, target (tell_unit)", "clients told, place (tell_place)", "the Skills row (skill_row)"};
  // Where each was under D2RLoader 1.3.1-beta (the same game build), read from the copy of the image then.
  static const uintptr_t was[6] = {0x48FF00, 0x3351B0, 0x589930, 0x5390D0, 0x5391A0, 0x97790};
  char line[200], bytes[3 * 64 + 8];
  const auto rva = [&](const void* p) { return static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(p) - base); };
  logf(true, "DIAGNOSTIC: what the routines the cast routines call are in this build.");
  {
    wchar_t wide[MAX_PATH] = L"";
    char path[MAX_PATH * 3] = "(no module)";
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(base), &module) &&
        GetModuleFileNameW(module, wide, MAX_PATH))
      WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof(path), nullptr, nullptr);
    const IMAGE_NT_HEADERS64* nt = nt_of(base);
    logf(true, "Game image: base 0x%llX, module %s (module base 0x%llX), size 0x%lX, .text +0x%llX..+0x%llX; D2RCore.dll at 0x%llX, this plugin at 0x%llX",
         static_cast<unsigned long long>(base), path, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(module)),
         nt ? static_cast<unsigned long>(nt->OptionalHeader.SizeOfImage) : 0ul, rva(text.from), rva(text.from + text.size),
         static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(GetModuleHandleW(L"D2RCore.dll"))),
         static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(GetModuleHandleW(L"d2rl-whirlwind-procs.dll"))));
    if (nt) {
      const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
      for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        char name[9] = {};
        std::memcpy(name, s->Name, 8);
        logf(true, "  section %-8s +0x%08lX size 0x%08lX flags 0x%08lX", name, static_cast<unsigned long>(s->VirtualAddress),
             static_cast<unsigned long>(s->Misc.VirtualSize), static_cast<unsigned long>(s->Characteristics));
      }
    }
  }
  logf(true, "Found: cast at a target +0x%llX, cast at a place +0x%llX, the handler's casts +0x%llX (its calls at +0x%llX and +0x%llX)", rva(at_unit),
       rva(at_place), rva(casts), rva(casts + kHandlerUnitCall), rva(casts + kHandlerPlaceCall));
  hex(at_unit, 32, bytes, sizeof(bytes));
  logf(true, "  cast at a target begins: %s", bytes);
  hex(at_place, 32, bytes, sizeof(bytes));
  logf(true, "  cast at a place begins: %s", bytes);
  for (int i = 0; i < 6; ++i) follow(what[i], sites[i], targets[i], base, image, text);
  // How many rel32 calls/jumps in .text lead to each target as found, and to where each was under 1.3.1.
  int calls_new[6] = {}, calls_old[6] = {};
  for (const uint8_t* p = text.from; p + 5 <= text.from + text.size; ++p) {
    if (*p != 0xE8 && *p != 0xE9) continue;
    const uint8_t* to = p + 5 + i32_at(p + 1);
    for (int i = 0; i < 6; ++i) {
      if (to == targets[i]) ++calls_new[i];
      if (to == reinterpret_cast<const uint8_t*>(base + was[i])) ++calls_old[i];
    }
  }
  for (int i = 0; i < 6; ++i) {
    logf(true, "%s: %d rel32 calls/jumps in .text lead to where it is called now, %d to +0x%llX (where it was under 1.3.1)", what[i], calls_new[i],
         calls_old[i], static_cast<unsigned long long>(was[i]));
    const auto* old = reinterpret_cast<const uint8_t*>(base + was[i]);
    hex(old, 48, bytes, sizeof(bytes));
    std::snprintf(line, sizeof(line), "+0x%llX now", static_cast<unsigned long long>(was[i]));
    logf(true, "  %s: %s", line, bytes);
    const char* kind = nullptr;
    if (const uint8_t* next = jump_of(old, &kind)) logf(true, "  (a %s to 0x%llX)", kind, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(next)));
  }
  // Who changed the call sites, as far as the loader knows: each compared with the call to where it was under 1.3.1.
  const D2RL::DiagnosticsService* diagnostics = nullptr;
  const D2RL::ServiceQueryResult got = g_ctx ? g_ctx->QueryService(&diagnostics) : D2RL::ServiceQueryResult::Unavailable;
  if (got != D2RL::ServiceQueryResult::Success || !D2RL::HasDiagnosticsServiceField(diagnostics, D2RL::DiagnosticsServiceRequiredSize) || !diagnostics->queryHookStatus) {
    logf(true, "The loader's diagnostics service is not available (%u).", static_cast<unsigned>(got));
    return;
  }
  for (int i = 0; i < 6; ++i) {
    uint8_t expected[5] = {0xE8};
    const int32_t rel = static_cast<int32_t>(static_cast<intptr_t>(base + was[i]) - static_cast<intptr_t>(reinterpret_cast<uintptr_t>(sites[i]) + 5));
    std::memcpy(expected + 1, &rel, 4);
    D2RL::Diagnostics::HookQuery query{};
    query.structSize = D2RL::Diagnostics::HookQuerySize;
    query.rva = rva(sites[i]);
    query.expected = expected;
    query.expectedSize = 5;
    D2RL::Diagnostics::HookStatus status{};
    status.structSize = D2RL::Diagnostics::HookStatusSize;
    const auto r = diagnostics->queryHookStatus(g_ctx, &query, &status);
    status.ownerPluginId[sizeof(status.ownerPluginId) - 1] = 0;
    logf(true, "%s: the loader says of its call site +0x%llX against the 1.3.1 call: result %u, state %u (0 unchanged, 1 a plugin's, 2 changed by no plugin), kind %u, range +0x%llX size %u, owners %u '%s'",
         what[i], rva(sites[i]), static_cast<unsigned>(r), static_cast<unsigned>(status.state), static_cast<unsigned>(status.kind),
         static_cast<unsigned long long>(status.rva), status.size, status.ownerCount, status.ownerPluginId);
  }
}
#endif  // WHIRLWIND_PROCS_DIAG

// Finds everything, or says in `missing` what was not as expected. Nothing of the game is touched.
bool locate(uintptr_t base, const char** missing) {
  Range image, text;
  *missing = nullptr;
  g_game = Game{};
  if (!code_of(base, &image, &text)) {
    *missing = "the game's code (it cannot be read)";
    return false;
  }
  const auto one = [&](const char* pattern, const char* what) -> const uint8_t* {
    const uint8_t* at[2] = {};
    if (find(text.from, text.size, pattern, at) == 1) return at[0];
    if (!*missing) *missing = what;
    return nullptr;
  };
  const auto inside = [&](const uint8_t* from, size_t span, const char* pattern, const char* what) -> const uint8_t* {
    const uint8_t* at[2] = {};
    if (from && text.has(from, span) && find(from, span, pattern, at) == 1) return at[0];
    if (!*missing) *missing = what;
    return nullptr;
  };
  const uint8_t* at_unit = one(kCastAtUnit, "the routine that casts an item's skill at a target");
  const uint8_t* at_place = one(kCastAtPlace, "the routine that casts an item's skill at a place");
  const uint8_t* casts = one(kHandlerCasts, "the two casts of the on-attack / on-striking handler");
  const uint8_t* unit_effect = inside(at_unit, kUnitSpan, kUnitEffect, "the effect call of the cast at a target");
  inside(at_unit, kUnitSpan, kUnitNoOther, "the 'no other target' test of the cast at a target");
  const uint8_t* unit_tell = inside(at_unit, kUnitSpan, kUnitTell, "the clients told of a cast at a target");
  const uint8_t* place_effect = inside(at_place, kPlaceSpan, kPlaceEffect, "the effect call of the cast at a place");
  inside(at_place, kPlaceSpan, kPlaceChoice, "the choice of place the clients are told");
  const uint8_t* place_tell = inside(at_place, kPlaceSpan, kPlaceTell, "the clients told of a cast at a place");
  const uint8_t* before = casts ? casts - kHandlerBefore : nullptr;
  const uint8_t* name = inside(before, kHandlerBefore, kHandlerName, "the handler's name");
  const uint8_t* row = inside(before, kHandlerBefore, kHandlerRow, "the handler's lookup of the skill's row");
  if (*missing) return false;
  // The pieces must fit together: both cast routines ask the same routine for the unit's game, test the state with
  // the same routine and run the same effect routine; the handler found is the one named "OnHitOrAttack", and its
  // two calls go to these two routines.
  const uint8_t* game_of = target_of(at_unit + kUnitGameCall);
  const uint8_t* state_on = target_of(at_unit + kUnitStateCall);
  const uint8_t* effect = target_of(unit_effect + 13);
  const uint8_t* tell_unit = target_of(unit_tell + 21);
  const uint8_t* tell_place = target_of(place_tell + 23);
  const uint8_t* skill_row = target_of(row + 10);
  const uint8_t* handler_name = name + 7 + i32_at(name + 3);
  if (target_of(at_place + kPlaceGameCall) != game_of) *missing = "the unit's game (the two cast routines ask different routines)";
  else if (target_of(at_place + kPlaceStateCall) != state_on) *missing = "the state test (the two cast routines use different routines)";
  else if (target_of(place_effect + 16) != effect) *missing = "the effect routine (the two cast routines run different ones)";
  else if (target_of(casts + kHandlerUnitCall) != at_unit || target_of(casts + kHandlerPlaceCall) != at_place)
    *missing = "the handler's casts (they do not call the two cast routines)";
  else if (!image.has(handler_name, sizeof(kHandlerIs)) || std::memcmp(handler_name, kHandlerIs, sizeof(kHandlerIs)) != 0)
    *missing = "the handler (it is not the one named OnHitOrAttack)";
  else if (!text.has(game_of, 0x20) || !text.has(state_on, 0x20) || !text.has(tell_unit, 0x20) || !text.has(tell_place, 0x20) ||
           !text.has(skill_row, 0x20))
    *missing = "a routine the cast routines call (it is outside the game's code)";
  // The effect routine is the game's own (D2RLoader 1.3.1-beta) or the loader's SetupItemSkill (1.4.0-beta), see above.
  const uint8_t* effect_core = nullptr;
  if (!*missing && !text.has(effect, 0x20) && !loader_effect(base, image, effect, &effect_core))
    *missing = "the effect routine (it is neither in the game's code nor the loader's SetupItemSkill)";
#ifdef WHIRLWIND_PROCS_DIAG
  if (*missing) {
    const uint8_t* const sites[6] = {at_unit + kUnitGameCall, at_unit + kUnitStateCall, unit_effect + 13, unit_tell + 21, place_tell + 23, row + 10};
    const uint8_t* const targets[6] = {game_of, state_on, effect, tell_unit, tell_place, skill_row};
    explain(base, image, text, at_unit, at_place, casts, sites, targets);
  }
#endif
  if (*missing) return false;
  g_game.effect_core = effect_core;
  g_game.cast_at_unit = at_unit;
  g_game.cast_at_place = at_place;
  g_game.game_of = reinterpret_cast<GameOfFn>(const_cast<uint8_t*>(game_of));
  g_game.state_on = reinterpret_cast<StateOnFn>(const_cast<uint8_t*>(state_on));
  g_game.effect = reinterpret_cast<EffectFn>(const_cast<uint8_t*>(effect));
  g_game.tell_unit = reinterpret_cast<TellUnitFn>(const_cast<uint8_t*>(tell_unit));
  g_game.tell_place = reinterpret_cast<TellPlaceFn>(const_cast<uint8_t*>(tell_place));
  g_game.skill_row = reinterpret_cast<SkillRowFn>(const_cast<uint8_t*>(skill_row));
  g_game.from_unit = casts + kHandlerUnitCall + 5;
  g_game.from_place = casts + kHandlerPlaceCall + 5;
  return true;
}

// --- the server's thread: a cast during Whirlwind --------------------------------------------------------------------
template <typename T>
T read(const void* base, size_t offset) {
  T v{};
  std::memcpy(&v, static_cast<const uint8_t*>(base) + offset, sizeof(v));
  return v;
}

// The state Whirlwind puts its user in, as the game's own Skills table of this game names it (its row's aurastate):
// per table bank, 0 not asked yet, -1 not usable.
std::atomic<int> g_whirlwind_state[kBanks];

int whirlwind_state(void* game) {
  const uint8_t bank = read<uint8_t>(game, kGameBank);
  if (bank >= kBanks) return -1;
  int state = g_whirlwind_state[bank].load();
  if (state != 0) return state;
  const uint8_t* row = g_game.skill_row(bank, kWhirlwind);
  const int found = row ? read<int16_t>(row, kSkillState) : -1;
  state = found > 0 && found < 0x400 && found != kUninterruptable ? found : -1;
  g_whirlwind_state[bank] = state;
  if (state > 0) logf(false, "Whirlwind's own state is state %d in this game's tables (table set %u).", state, bank);
  else logf(true, "Whirlwind's row of the Skills table names no usable state (%d, table set %u): nothing is changed in games of that table set.", found, bank);
  return state;
}

// Whether the unit is uninterruptable because it is in Whirlwind: the one case the cast routines' test is passed by.
bool whirling(void* unit, void** game) {
  *game = g_game.game_of(unit);
  if (!*game || !g_game.state_on(unit, kUninterruptable)) return false;
  const int state = whirlwind_state(*game);
  return state > 0 && g_game.state_on(unit, state) != 0;
}

std::atomic<unsigned> g_casts{0}, g_refused{0};

void note(bool cast, int32_t skill, int32_t level, const char* where) {
  const unsigned n = cast ? ++g_casts : ++g_refused;
  if (cast && (n <= 12 || n % 250 == 0))
    logf(false, "Cast during Whirlwind: skill %d, level %d, %s (%u so far this session%s).", skill, level, where, n,
         n == 12 ? "; from here only every 250th is logged" : "");
  else if (!cast && n <= 6)
    logf(false, "A roll won during Whirlwind came to nothing: the game's effect routine cast no skill %d (%s).", skill, where);
}

// The cast routines' own steps after their state test, for a unit in Whirlwind.
int32_t cast_at_unit(void* game, void* unit, int32_t skill, int32_t level, void* target, int32_t param) {
  int32_t type = kNoUnit, id = -1, x = 0, y = 0;
  if (!g_game.effect(game, unit, skill, level, target, 0, 0, &type, &id, &x, &y, param)) {
    note(false, skill, level, "at a target");
    return 0;
  }
  if (type == kNoUnit) {  // the effect chose no other target: the one it was given
    type = static_cast<int32_t>(read<uint32_t>(target, kUnitType));
    id = static_cast<int32_t>(read<uint32_t>(target, kUnitId));
  }
  g_game.tell_unit(unit, skill, level, type, id, param);
  note(true, skill, level, "at a target");
  return 1;
}

int32_t cast_at_place(void* game, void* unit, int32_t skill, int32_t level, int32_t x, int32_t y, int32_t param) {
  int32_t type = 0, id = 0, chosen_x = 0, chosen_y = 0;
  if (!g_game.effect(game, unit, skill, level, nullptr, x, y, &type, &id, &chosen_x, &chosen_y, param)) {
    note(false, skill, level, "at a place");
    return 0;
  }
  // The place the effect chose, when it chose one; else the one asked for.
  const int32_t told_x = chosen_x ? chosen_x : x, told_y = chosen_x ? chosen_y : y;
  g_game.tell_place(unit, skill, level, static_cast<uint16_t>(told_x), static_cast<uint16_t>(told_y), param);
  note(true, skill, level, "at a place");
  return 1;
}

// The two hooks' decisions.
int32_t at_unit(void* unit, int32_t skill, int32_t level, void* target, int32_t param) {
  void* game = nullptr;
  if (g_bound == 1 && param == kAttackerCasts && unit && target && whirling(unit, &game))
    return cast_at_unit(game, unit, skill, level, target, param);
  return g_cast_at_unit(unit, skill, level, target, param);
}

int32_t at_place(void* unit, int32_t skill, int32_t level, int32_t x, int32_t y, int32_t param) {
  void* game = nullptr;
  if (g_bound == 1 && param == kAttackerCasts && unit && whirling(unit, &game))
    return cast_at_place(game, unit, skill, level, x, y, param);
  return g_cast_at_place(unit, skill, level, x, y, param);
}

int32_t __fastcall on_cast_at_unit(void* unit, int32_t skill, int32_t level, void* target, int32_t param) noexcept {
  return at_unit(unit, skill, level, target, param);
}

int32_t __fastcall on_cast_at_place(void* unit, int32_t skill, int32_t level, int32_t x, int32_t y, int32_t param) noexcept {
  return at_place(unit, skill, level, x, y, param);
}

// Runs once, beside the game's start-up: the routines found, then the two hooks put in. Says what came of it.
DWORD WINAPI bind(void*) {
  const D2RL::PluginContext* context = g_ctx;
  const uintptr_t base = context ? context->exeBase : 0;
  const char* missing = nullptr;
  if (!locate(base, &missing)) {
    logf(true, "Not found the way expected in this game build: %s. Whirlwind stays as the game has it; nothing of the game was touched.", missing);
    g_bound = -1;
    return 0;
  }
  const auto rva = [&](const void* p) { return static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(p) - base); };
  // The loader puts the hooks in, shown each routine's first bytes as they are now (it refuses bytes that changed,
  // and a routine another plugin has hooked already). The cast at a target first: it is the one nearly every cast
  // comes through, and it alone already does the job for an attack that has a target.
  uint8_t entry[kEntryShown];
  std::memcpy(entry, g_game.cast_at_unit, sizeof(entry));
  if (!context->InstallInlineHook(rva(g_game.cast_at_unit), entry, static_cast<uint32_t>(sizeof(entry)), static_cast<CastAtUnitFn>(&on_cast_at_unit), &g_cast_at_unit) ||
      !g_cast_at_unit) {
    logf(true, "The loader did not put the hook on the cast at a target (+0x%llX) - another plugin may have it. Whirlwind stays as the game has it.",
         rva(g_game.cast_at_unit));
    g_bound = -1;
    return 0;
  }
  std::memcpy(entry, g_game.cast_at_place, sizeof(entry));
  const bool place = context->InstallInlineHook(rva(g_game.cast_at_place), entry, static_cast<uint32_t>(sizeof(entry)), static_cast<CastAtPlaceFn>(&on_cast_at_place),
                                                &g_cast_at_place) &&
                     g_cast_at_place;
  if (!place) g_cast_at_place = reinterpret_cast<CastAtPlaceFn>(const_cast<uint8_t*>(g_game.cast_at_place));
  g_bound = 1;
  char core[100] = "";
  if (g_game.effect_core)
    std::snprintf(core, sizeof(core), " (the loader's jump to its SetupItemSkill, D2RCore.dll +0x%llX)",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g_game.effect_core) - reinterpret_cast<uintptr_t>(loader_core())));
  logf(false,
       "Ready: the cast at a target +0x%llX %s hooked; state test +0x%llX, effect +0x%llX%s, clients told by +0x%llX and +0x%llX, Skills row +0x%llX.",
       rva(g_game.cast_at_unit), place ? "and the cast at a place are" : "is", rva(reinterpret_cast<const void*>(g_game.state_on)),
       rva(reinterpret_cast<const void*>(g_game.effect)), core, rva(reinterpret_cast<const void*>(g_game.tell_unit)),
       rva(reinterpret_cast<const void*>(g_game.tell_place)), rva(reinterpret_cast<const void*>(g_game.skill_row)));
  if (!place)
    logf(true, "The loader did not put the hook on the cast at a place (+0x%llX): a cast with no target (rare) stays as the game has it.",
         rva(g_game.cast_at_place));
  return 0;
}

HANDLE g_binder = nullptr;

}  // namespace

#ifndef WHIRLWIND_PROCS_TEST
D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* { return &kInfo; }

D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept -> bool {
  if (!context) return false;
  g_ctx = context;
  g_binder = CreateThread(nullptr, 0, bind, nullptr, 0, nullptr);
  if (!g_binder) bind(nullptr);
  return true;
}

D2RL_PLUGIN_EXPORT void D2RLoaderUnloadPlugin() noexcept {
  if (g_binder) {
    WaitForSingleObject(g_binder, 5000);
    CloseHandle(g_binder);
    g_binder = nullptr;
  }
  // The hooks stay the loader's; from here on they hand every call to the game's own routines.
  if (g_bound == 1) g_bound = 2;
  g_ctx = nullptr;
}
#endif
