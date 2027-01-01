// harmonyrecomp - cheats (F6 > Cheats): infinite HP, infinite MP and more gold.
//
// Every character is its own DLL with its own copy of the same code. The
// character's status block holds HP at +4 and MP at +8 (big-endian floats);
// their maximum is base + bonus (+16 + +28, +20 + +32), and +308 is set once
// the character is dead. The DLL changes them in four functions, all reached
// through vtables only, so replacing their indirect-call entries is enough:
//   add HP    (r3 = character, f1 = amount; damage is negative)
//   add MP    (the same for MP; add HP + 0x18)
//   spend MP  (the same, takes HP instead with some equipment; add HP + 0x160)
//   update    (r3 = status block, every frame: regeneration, poison, ...)

#include "cheats.h"

#include <algorithm>
#include <cstdint>
#include <iterator>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/user_module.h>
#include <rex/system/xmemory.h>

#include "netplay/sessions.h"

REXCVAR_DEFINE_BOOL(cheat_infinite_hp, false, "HarmonyRecomp",
                    "Cheat: HP stay full (not in online sessions)");
REXCVAR_DEFINE_BOOL(cheat_infinite_mp, false, "HarmonyRecomp",
                    "Cheat: MP stay full (not in online sessions)");

// The SDK's implementation (exported by rexruntime).
namespace rex::kernel::xboxkrnl {
u32 XexLoadImage_entry(mapped_string name, u32 flags, u32 min_version, mapped_u32 handle_out);
}

namespace harmony {
namespace {

struct Character {
  uint32_t add_hp;
  uint32_t update;
  PPCFunc* original[4] = {};
};

// shortcut: title update 2 addresses only, add the 1.04 ones if anyone plays without the update.
Character g_characters[] = {
    {0x830169A0, 0x83019EC0},  // Alucard
    {0x830A4938, 0x830A7E40},  // Soma
    {0x83134898, 0x83137DB0},  // Jonathan
    {0x831C34D0, 0x831C6A00},  // Charlotte
    {0x83254418, 0x832579E0},  // Shanoa
    {0x832E4670, 0x832E7B78},  // Julius
    {0x83374BE0, 0x83378100},  // Richter
    {0x83402580, 0x83405AA0},  // Yoko
    {0x83493478, 0x834969A0},  // Maria
    {0x835223A0, 0x835258B8},  // Axe Armor
    {0x835B2618, 0x835B5B20},  // Simon
    {0x83642618, 0x83645B20},  // Fuma
};

uint32_t Address(const Character& c, size_t i) {
  const uint32_t addresses[] = {c.add_hp, c.add_hp + 0x18, c.add_hp + 0x160, c.update};
  return addresses[i];
}

// Other players must not have to play with a cheater: off in online sessions.
bool HpCheat() { return REXCVAR_GET(cheat_infinite_hp) && !netplay::sessions::CurrentSessionId(); }
bool MpCheat() { return REXCVAR_GET(cheat_infinite_mp) && !netplay::sessions::CurrentSessionId(); }

// The hooks are only reached with bctrl/bctr, so ctr is the function's address.
void CallOriginal(PPCContext& ctx, uint8_t* base) {
  for (const auto& c : g_characters) {
    for (size_t i = 0; i < std::size(c.original); ++i) {
      if (c.original[i] && Address(c, i) == ctx.ctr.u32) return c.original[i](ctx, base);
    }
  }
  REXLOG_ERROR("[cheats] no original function for {:08X}", ctx.ctr.u32);
}

void AddHp(PPCContext& ctx, uint8_t* base) {
  if (ctx.f1.f64 < 0.0 && HpCheat()) ctx.f1.f64 = 0.0;
  CallOriginal(ctx, base);
}

void AddMp(PPCContext& ctx, uint8_t* base) {
  if (ctx.f1.f64 < 0.0 && MpCheat()) ctx.f1.f64 = 0.0;
  CallOriginal(ctx, base);
}

void Refill(uint8_t* status, uint32_t value, uint32_t base_max, uint32_t bonus_max) {
  const float max = rex::memory::load_and_swap<float>(status + base_max) +
                    rex::memory::load_and_swap<float>(status + bonus_max);
  if (rex::memory::load_and_swap<float>(status + value) < max) {
    rex::memory::store_and_swap<float>(status + value, max);
  }
}

// Refilling before the update also covers what it drains itself (poison).
void Update(PPCContext& ctx, uint8_t* base) {
  uint8_t* status = base + ctx.r3.u32;
  if (!rex::memory::load_and_swap<uint32_t>(status + 308)) {
    if (HpCheat()) Refill(status, 4, 16, 28);
    if (MpCheat()) Refill(status, 8, 20, 32);
  }
  CallOriginal(ctx, base);
}

// The gold in the loaded save data. sub_82223348 returns the game's global
// state (0x82933588); the save data starts at +4120, the gold is at +9332 there.
uint8_t* GoldAddress() {
  auto* runtime = rex::Runtime::instance();
  if (!runtime || !runtime->kernel_state() || !runtime->kernel_state()->GetExecutableModule() ||
      netplay::sessions::CurrentSessionId()) {
    return nullptr;
  }
  uint8_t* base = runtime->memory()->virtual_membase();
  // lis r11,-32109 / addi r31,r11,13704 in sub_82223348: another game version
  // has other code here.
  if (rex::memory::load_and_swap<uint32_t>(base + 0x8222335C) != 0x3D608293 ||
      rex::memory::load_and_swap<uint32_t>(base + 0x82223360) != 0x3BEB3588) {
    return nullptr;
  }
  return base + 0x82933588 + 4120 + 9332;
}

}  // namespace

std::optional<uint32_t> Gold() {
  const uint8_t* gold = GoldAddress();
  if (!gold) return std::nullopt;
  return rex::memory::load_and_swap<uint32_t>(gold);
}

void AddGold() {
  uint8_t* gold = GoldAddress();
  if (!gold) return;
  constexpr uint32_t kMax = 99'999'999;  // the game's own limit
  const uint32_t current = std::min(rex::memory::load_and_swap<uint32_t>(gold), kMax);
  rex::memory::store_and_swap<uint32_t>(gold, std::min(current + 100'000, kMax));
}

// Hooks the character DLLs that are loaded now. Loading a DLL registers its
// own functions again, so this runs after every load.
void InstallCheats(rex::runtime::FunctionDispatcher* dispatcher, const uint8_t* base) {
  PPCFunc* const hooks[] = {&AddHp, &AddMp, &AddMp, &Update};
  for (auto& c : g_characters) {
    if (!dispatcher->GetFunction(c.add_hp)) continue;  // not loaded
    // lwz r3,88(r3) / cmplwi cr6,r3,0 / beqlr cr6: another game version has
    // other code here.
    const uint8_t* code = base + c.add_hp;
    if (rex::memory::load_and_swap<uint32_t>(code) != 0x80630058 ||
        rex::memory::load_and_swap<uint32_t>(code + 4) != 0x2B030000 ||
        rex::memory::load_and_swap<uint32_t>(code + 8) != 0x4D9A0020) {
      continue;
    }
    for (size_t i = 0; i < std::size(hooks); ++i) {
      PPCFunc* current = dispatcher->GetFunction(Address(c, i));
      if (!current || current == hooks[i]) continue;
      c.original[i] = current;
      if (!dispatcher->SetFunction(Address(c, i), hooks[i])) {
        REXLOG_WARN("[cheats] could not hook {:08X}", Address(c, i));
      }
    }
  }
}

}  // namespace harmony

// Takes precedence over the SDK's version, like the hooks in netplay/hooks.cpp.
REX_HOOK_RAW(__imp__XexLoadImage) {
  rex::ppc::HostToGuestFunction<rex::kernel::xboxkrnl::XexLoadImage_entry>(ctx, base);
  harmony::InstallCheats(REX_KERNEL_STATE()->function_dispatcher(), base);
}
