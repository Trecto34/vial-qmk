// Copyright 2023 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H
#include "ms/ms_qmk.h"
#include "ms/game_layer.h"

// v4.1: dedicated game layer (autocorrect hard-bypass + SOCD)
enum silakka_layers { _BASE = 0, _FN = 1, _GAME = 6 };

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {

    [0] = LAYOUT(
        KC_ESC,  KC_1,    KC_2,    KC_3,    KC_4,    KC_5,                               KC_6,    KC_7,    KC_8,    KC_9,    KC_0,    KC_MINS,
        KC_TAB,  KC_Q,    KC_W,    KC_E,    KC_R,    KC_T,                               KC_Y,    KC_U,    KC_I,    KC_O,    KC_P,    KC_BSPC,
        KC_LCTL, KC_A,    KC_S,    KC_D,    KC_F,    KC_G,                               KC_H,    KC_J,    KC_K,    KC_L,    KC_SCLN, KC_QUOT,
        KC_LSFT, KC_Z,    KC_X,    KC_C,    KC_V,    KC_B,                               KC_N,    KC_M,    KC_COMM, KC_DOT,  KC_SLSH, KC_RSFT,
                                            KC_LGUI, MO(1), KC_SPC,           KC_ENT,  KC_RCTL,  KC_RALT
    ),
    [1] = LAYOUT(
        KC_GRV,   KC_F1,   KC_F2,   KC_F3,   KC_F4,   KC_F5,                              KC_F6,   KC_F7,   KC_F8,   KC_F9,   KC_F10,  KC_F11,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_PGUP, KC_PGDN, KC_HOME, KC_END,  KC_DEL,  KC_F12,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_LEFT, KC_DOWN, KC_UP,   KC_RGHT, KC_LBRC, KC_RBRC,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
                                            KC_TRNS, KC_TRNS, KC_TRNS,           KC_TRNS,  KC_TRNS,  KC_TRNS
    ),
    [2] = LAYOUT(
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
                                            KC_TRNS, KC_TRNS, KC_TRNS,           KC_TRNS,  KC_TRNS,  KC_TRNS
    ),
    [3] = LAYOUT(
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
                                            KC_TRNS, KC_TRNS, KC_TRNS,           KC_TRNS,  KC_TRNS,  KC_TRNS
    ),
    [4] = LAYOUT(
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
                                            KC_TRNS, KC_TRNS, KC_TRNS,           KC_TRNS,  KC_TRNS,  KC_TRNS
    ),
    [5] = LAYOUT(
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
                                            KC_TRNS, KC_TRNS, KC_TRNS,           KC_TRNS,  KC_TRNS,  KC_TRNS
    ),
    [_GAME] = LAYOUT(  // v4.1: game layer -- hard-freezes autocorrect + enables SOCD
        KC_ESC,  KC_1,    KC_2,    KC_3,    KC_4,    KC_5,                               KC_6,    KC_7,    KC_8,    KC_9,    KC_0,    KC_MINS,
        KC_TAB,  KC_Q,    KC_W,    KC_E,    KC_R,    KC_T,                               KC_Y,    KC_U,    KC_I,    KC_O,    KC_P,    KC_BSPC,
        KC_LCTL, KC_A,    KC_S,    KC_D,    KC_F,    KC_G,                               KC_H,    KC_J,    KC_K,    KC_L,    KC_SCLN, KC_QUOT,
        KC_LSFT, KC_Z,    KC_X,    KC_C,    KC_V,    KC_B,                               KC_N,    KC_M,    KC_COMM, KC_DOT,  KC_SLSH, KC_RSFT,
                                            KC_LGUI, KC_SPC,  KC_SPC,           KC_ENT,  KC_RCTL,  KC_RALT
    ),

    [7] = LAYOUT(
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,                            KC_TRNS,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
                                            KC_TRNS, KC_TRNS, KC_TRNS,           KC_TRNS,  KC_TRNS,  KC_TRNS
    )
};

const char chordal_hold_layout[MATRIX_ROWS][MATRIX_COLS] PROGMEM =
    LAYOUT(
        'L', 'L', 'L', 'L', 'L', 'L',  'R', 'R', 'R', 'R', 'R', 'R',
        'L', 'L', 'L', 'L', 'L', 'L',  'R', 'R', 'R', 'R', 'R', 'R',
        'L', 'L', 'L', 'L', 'L', 'L',  'R', 'R', 'R', 'R', 'R', 'R',
        'L', 'L', 'L', 'L', 'L', 'L',  'R', 'R', 'R', 'R', 'R', 'R',
                       'L', 'L', 'L',  'R', 'R', 'R'
    );

enum rgb_layers {
    RGB_LAYER_0,
    RGB_LAYER_1,
    RGB_LAYER_2,
    RGB_LAYER_3,
    RGB_LAYER_4,
    RGB_LAYER_5,
    RGB_LAYER_6,
    RGB_LAYER_7,
    RGB_LAYER_PT,
    RGB_LAYER_CAPS,
    RGB_LAYER_AI_OFF, // appended: the right half maps layer bits by index, so never insert before PT/CAPS
    RGB_LAYER_GAME    // appended last: gaming (layer 6) = green on the right half only
};

// Dim general brightness (28/255) for layers, Caps, and right-only PT-BR indicator.
// AI bypass uses a separate, much dimmer left-only green (8/255).
#define LED_DIM_VAL     28
#define LED_PT_VAL      28
#define LED_AI_OFF_VAL  8

// Define lighting layers for the RP2040 LEDs (LED 0 = Left, LED 1 = Right)
const rgblight_segment_t PROGMEM rgb_l0[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 0, 0, 0});

const rgblight_segment_t PROGMEM rgb_l1[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 170, 255, LED_DIM_VAL});  // dim blue

const rgblight_segment_t PROGMEM rgb_l2[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 85, 255, LED_DIM_VAL});   // dim green

const rgblight_segment_t PROGMEM rgb_l3[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 191, 255, LED_DIM_VAL});  // dim purple

const rgblight_segment_t PROGMEM rgb_l4[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 43, 255, LED_DIM_VAL});   // dim yellow

const rgblight_segment_t PROGMEM rgb_l5[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 128, 255, LED_DIM_VAL});  // dim cyan

const rgblight_segment_t PROGMEM rgb_l6[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 234, 255, LED_DIM_VAL});  // dim pink

const rgblight_segment_t PROGMEM rgb_l7[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 0, 0, LED_DIM_VAL});      // dim white

// Both halves (index 0, count 2): very dim red while AI autocorrect is bypassed.
const rgblight_segment_t PROGMEM rgb_ai_off[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 0, 255, LED_AI_OFF_VAL});

// Right half ONLY (index 1, count 1): dim green when Portuguese model is active
const rgblight_segment_t PROGMEM rgb_pt[] =
    RGBLIGHT_LAYER_SEGMENTS({1, 1, 85, 255, LED_PT_VAL});

const rgblight_segment_t PROGMEM rgb_caps[] =
    RGBLIGHT_LAYER_SEGMENTS({0, 2, 0, 255, LED_DIM_VAL});    // dim red

// Right half ONLY (index 1, count 1): dim green while gaming (layer 6, Fn+G)
const rgblight_segment_t PROGMEM rgb_game[] =
    RGBLIGHT_LAYER_SEGMENTS({1, 1, 85, 255, LED_DIM_VAL});

// Priority order (later wins): layers 0..7 < right PT-BR < Caps Lock < left AI-off (AI-off is off while Caps is on) < right gaming
const rgblight_segment_t *const PROGMEM my_rgb_layers[] = RGBLIGHT_LAYERS_LIST(
    rgb_l0,
    rgb_l1,
    rgb_l2,
    rgb_l3,
    rgb_l4,
    rgb_l5,
    rgb_l6,
    rgb_l7,
    rgb_pt,
    rgb_caps,
    rgb_ai_off,
    rgb_game
);

// Global vars
static uint8_t current_layer = 0;

// Tells the PC panel (silakka-panel) which layer is active. The usage is above the maximum of the media
// report (0x02A0), so computers ignore it. Keep the same number in panel.rs.
#define LAYER_REPORT 0x0300
static bool caps_lock = false;
static bool caps_word = false;
static bool pt_active = false;
static bool ai_bypassed = false;

static void rgb_render_state(void) {
    if (!is_keyboard_master()) return;
    bool caps = caps_lock || caps_word;

    // Base layers (dimmed across both halves)
    rgblight_set_layer_state(RGB_LAYER_0, current_layer == 0 && !caps);
    rgblight_set_layer_state(RGB_LAYER_1, current_layer == 1 && !caps);
    rgblight_set_layer_state(RGB_LAYER_2, current_layer == 2 && !caps);
    rgblight_set_layer_state(RGB_LAYER_3, current_layer == 3 && !caps);
    rgblight_set_layer_state(RGB_LAYER_4, current_layer == 4 && !caps);
    rgblight_set_layer_state(RGB_LAYER_5, current_layer == 5 && !caps);
    rgblight_set_layer_state(RGB_LAYER_7, current_layer == 7 && !caps);

    // Gaming (layer 6): green on the right half only. Layer 6 has no light of its own.
    bool game = current_layer == 6 && !caps;
    rgblight_set_layer_state(RGB_LAYER_6, false);
    rgblight_set_layer_state(RGB_LAYER_GAME, game);

    // Very dim red on both halves while autocorrect is bypassed (Fn+T). Gaming shows its own light.
    rgblight_set_layer_state(RGB_LAYER_AI_OFF, ai_bypassed && !caps && !game);

    // Dim right-half indicator when Portuguese model is active
    rgblight_set_layer_state(RGB_LAYER_PT, pt_active && !caps);

    // Caps overrides everything
    rgblight_set_layer_state(RGB_LAYER_CAPS, caps);
}

// QMK callback function that runs at the end of the keyboard initialization process
void keyboard_post_init_user(void) {
    rgblight_enable_noeeprom();
    rgblight_sethsv_noeeprom(0, 0, 0);
    rgblight_layers = my_rgb_layers;
    ms_qmk_init();
    ms_qmk_game_layer(layer_state_is(_GAME));  // v4.1: freeze fixes while gaming
    pt_active = ms_qmk_is_pt_active();
    ai_bypassed = ms_qmk_is_ai_bypassed();
    rgb_render_state();
}

void housekeeping_task_user(void) {
    ms_qmk_work();
    bool pt_now = ms_qmk_is_pt_active();
    bool ai_now = ms_qmk_is_ai_bypassed();
    if (pt_now != pt_active || ai_now != ai_bypassed) {
        pt_active = pt_now;
        ai_bypassed = ai_now;
        rgb_render_state();
    }
}

// Called automatically when Caps Word state changes
void caps_word_set_user(bool active) {
    caps_word = active;
    rgb_render_state();
}

// Called when any LED state changes (caps lock, num lock, scroll lock)
bool led_update_user(led_t led_state) {
    caps_lock = led_state.caps_lock;
    rgb_render_state();
    return true;
}

// Update LED when layers change (unless overridden by caps states)
layer_state_t layer_state_set_user(layer_state_t state) {
    static bool aside = false;
    bool        game;
    state = ms_game_aside(state, &aside, &game);
    uint8_t layer = get_highest_layer(state);
    if (layer != current_layer) {
        host_consumer_send(LAYER_REPORT | layer);
        host_consumer_send(0);
    }
    current_layer = layer;
    ms_qmk_game_layer(game);  // v4.1: hard-bypass autocorrect on the game layer
    rgb_render_state();
    return state;
}

// ---------------------------------------------------------------------------
// KVM switching (UGREEN 50744: Scroll Lock, Scroll Lock, <channel number>)
// Exposed in Vial as custom keycodes (see vial.json "customKeycodes").
// The keyboard must be on the KVM's keyboard (USB 1.1) port so the KVM sees it.
// ---------------------------------------------------------------------------
enum kvm_keycodes {
    KVM_TOGGLE = QK_KB_0, // alternate between channel 1 and 2
    KVM_CH1,              // go to channel 1
    KVM_CH2,              // go to channel 2
    MS_TOGG,              // cycle makes-sense language: EN -> PT-BR -> OFF
    MS_STAT,              // type out 64-step RP2040 benchmark + active language
    MS_EN,                // explicitly select English S1
    MS_PT,                // explicitly select Brazilian Portuguese S1
    MS_OFF,               // explicitly turn makes-sense off
    MS_SOCD,              // cycle layer-gated SOCD: off -> neutral -> last-win
    MS_CAO,               // type "ção". From here to MS_TEXT_LAST: same order as TEXTS in ms_qmk.c
    MS_COES,              // type "ções"
    MS_A_ACUTE,           // á é í ó ú: vowel + the key above it
    MS_E_ACUTE,
    MS_I_ACUTE,
    MS_O_ACUTE,
    MS_U_ACUTE,
    MS_A_TILDE,           // ã ê: vowel + the key below it
    MS_E_CIRC,
    MS_QUE,               // whole words
    MS_COM,
    MS_VOCE,
    MS_YOU,
    MS_TEXT_LAST = MS_YOU,
    MS_MAGIC,             // types the letter that would use the same finger again, or repeats the last letter
    MS_ACCENT,            // puts an accent on the last letter; more taps = other accents
};

#ifndef KVM_TAP_DELAY_MS
#    define KVM_TAP_DELAY_MS 30
#endif

static uint8_t kvm_channel = 1; // assumed channel after power-up

static void kvm_switch_to(uint8_t channel) {
    tap_code_delay(KC_SCRL, KVM_TAP_DELAY_MS);
    wait_ms(KVM_TAP_DELAY_MS);
    tap_code_delay(KC_SCRL, KVM_TAP_DELAY_MS);
    wait_ms(KVM_TAP_DELAY_MS);
    tap_code_delay(channel == 1 ? KC_1 : KC_2, KVM_TAP_DELAY_MS);
    kvm_channel = channel;
}

// Combos work only on the base layer: games and the other layers get no combo delay.
bool combo_should_trigger(uint16_t combo_index, combo_t *combo, uint16_t keycode, keyrecord_t *record) {
    return get_highest_layer(layer_state) == _BASE;
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    if (keycode == KVM_TOGGLE || keycode == KVM_CH1 || keycode == KVM_CH2) {
        if (record->event.pressed) {
            kvm_switch_to(keycode == KVM_TOGGLE ? (kvm_channel == 1 ? 2 : 1)
                        : keycode == KVM_CH1    ? 1
                                                : 2);
        }
        return false;
    }
    if (keycode >= MS_CAO && keycode <= MS_TEXT_LAST) {
        if (record->event.pressed) ms_qmk_type_text(keycode - MS_CAO);
        return false;
    }
    if (keycode == MS_MAGIC) {
        if (record->event.pressed) ms_qmk_magic();
        return false;
    }
    if (keycode == MS_ACCENT) {
        if (record->event.pressed) ms_qmk_accent();
        return false;
    }
    return ms_qmk_key(keycode, record, MS_TOGG, MS_STAT, MS_EN, MS_PT, MS_OFF, MS_SOCD);
}
