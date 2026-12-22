/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#define DYNAMIC_KEYMAP_LAYER_COUNT 8
#define VIAL_KEYBOARD_UID {0x97, 0xD0, 0xA5, 0x97, 0x57, 0x48, 0xD0, 0x4F}
#define VIAL_UNLOCK_COMBO_ROWS { 0, 0 }
#define VIAL_UNLOCK_COMBO_COLS { 0, 1 }

// RP2040 Zero internal WS2812 LED Configuration (LED 0 = Left half, LED 1 = Right half)
#define RGBLIGHT_LED_COUNT 2
#define RGBLED_SPLIT { 1, 1 }
#define WS2812_DI_PIN GP16
#define RGBLIGHT_LAYERS
#define RGBLIGHT_MAX_LAYERS 16
#define RGBLIGHT_SPLIT

// KVM (UGREEN 50744) experimental: mouse + midia + NKRO no endpoint compartilhado,
// alocado no EP2 e anunciado como boot mouse; raw HID (Vial) anunciado como boot keyboard.
#define KVM_SHARED_EP_BEFORE_RAW
#define KVM_SHARED_EP_BOOT_MOUSE
#define KVM_RAW_BOOT_KEYBOARD

// makes-sense v4: unified bilingual 24d Zipf + 8K 3-gram Flash embeddings + 96d SRAM GRU (~38 KB RAM, ~1.1 ms/word)
#define MS_V4_GRU 1

// Combos only on the base layer (combo_should_trigger in keymap.c)
#define COMBO_SHOULD_TRIGGER
