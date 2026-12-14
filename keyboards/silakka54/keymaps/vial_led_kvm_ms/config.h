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

// makes-sense 169K-param distilled Q8 (MKS1) character-level transformer shape (11.8 ms/step, 100% SRAM)
#define MS_MAX_WIDTH 48
#define MS_MAX_LAYERS 6
#define MS_MAX_HIDDEN 128
#define MS_MODEL_RAM_BYTES 170000
