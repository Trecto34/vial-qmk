VIA_ENABLE = yes
# Runtime debounce (ms_qmk.c): QMK default 5 ms for typing; 0 ms press only in gaming mode.
DEBOUNCE_TYPE = custom
VIAL_ENABLE = yes
CAPS_WORD_ENABLE = yes
LAYER_LOCK_ENABLE = yes

RGBLIGHT_ENABLE = yes
WS2812_DRIVER = vendor

SRC += ms/debounce_fast.c ms/debounce_normal.c ms/ms_qmk.c ms/lang_auto.c ms/keyboard.c ms/words.c ms/gru_v4.c ms/learner.c ms/gaming.c \
       ms/ms_v4_model_data.c \
       ms/ms_words_en_data.c ms/ms_bigrams_en_data.c ms/ms_bloom_en_data.c \
       ms/ms_words_pt_data.c ms/ms_bigrams_pt_data.c ms/ms_bloom_pt_data.c
LTO_ENABLE = yes
OPT = 2

# Run RP2040 at 240MHz (1440MHz VCO / 6 / 1; PLL_USB stays at exact 48MHz, QSPI stays at 120MHz <= 133MHz)
OPT_DEFS += -DSYS_CLK_KHZ=240000 -DPLL_SYS_VCO_FREQ_KHZ=1440000 -DPLL_SYS_POSTDIV1=6 -DPLL_SYS_POSTDIV2=1