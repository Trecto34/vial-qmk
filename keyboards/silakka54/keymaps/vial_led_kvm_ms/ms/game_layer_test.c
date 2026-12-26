// Run on the PC: cc -Wall -I. game_layer_test.c -o /tmp/game_layer_test && /tmp/game_layer_test
#include <assert.h>
#include <stdio.h>
#include "game_layer.h"

static uint32_t st;
static bool     aside, game;
static void set(uint32_t s) { st = ms_game_aside(s, &aside, &game); }
static void on(int l) { set(st | 1UL << l); }
static void off(int l) { set(st & ~(1UL << l)); }
static void toggle(int l) { set(st ^ 1UL << l); }

int main(void) {
    for (int l = 3; l <= 5; l++) { // not gaming: nothing changes
        on(l);  assert(st == 1UL << l && !game);
        off(l); assert(st == 0 && !game);
    }
    on(1); toggle(6); off(1);
    assert(st == MS_GAME_BIT && game);
    for (int l = 3; l <= 5; l++) { // hold Mouse, Symbols, Super: it is on top, and gaming stays on
        on(l);  assert(st == 1UL << l && game);
        off(l); assert(st == MS_GAME_BIT && game);
    }
    on(5); on(4); off(5); assert(st == 1UL << 4 && game); // two at the same time
    off(4); assert(st == MS_GAME_BIT && game);
    on(7); assert(st == (MS_GAME_BIT | 1UL << 7) && game); // game Fn stays above the game layer
    toggle(6); off(7); assert(st == 0 && !game);           // Fn + G stops gaming
    on(3); toggle(6); assert(st == 1UL << 3 && game);      // locked mouse, then gaming on and off
    toggle(6); assert(st == 1UL << 3 && !game);
    off(3); assert(st == 0 && !game);
    puts("ok");
}
