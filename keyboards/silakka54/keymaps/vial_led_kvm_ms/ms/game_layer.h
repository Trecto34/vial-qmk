// The game layer (6) is above Mouse (3), Symbols (4) and Super (5), so it would hide them.
// While one of them is on, the game layer steps aside; it comes back when the last one goes off.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MS_GAME_BIT (1UL << 6)
#define MS_OVER_GAME_BITS (1UL << 3 | 1UL << 4 | 1UL << 5)

// Returns the new layer state. *aside: the game layer is on, but not in the state.
// A toggle while it is aside sets its bit in `state`, and that turns gaming off.
static inline uint32_t ms_game_aside(uint32_t state, bool *aside, bool *game) {
    *game  = ((state & MS_GAME_BIT) != 0) != *aside;
    *aside = *game && (state & MS_OVER_GAME_BITS);
    return *game && !*aside ? state | MS_GAME_BIT : state & ~MS_GAME_BIT;
}
