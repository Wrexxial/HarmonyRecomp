// harmonyrecomp - cheats (F6 > Cheats), see cheats.cpp.
#pragma once

#include <cstdint>
#include <optional>

namespace harmony {

// The player's gold; empty in online sessions, before the game is loaded and
// without title update 2.
std::optional<uint32_t> Gold();

// Adds 100,000 gold, up to the game's own maximum. The game saves it with its
// next save.
void AddGold();

}  // namespace harmony
