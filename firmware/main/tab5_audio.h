#ifndef TAB5_AUDIO_H
#define TAB5_AUDIO_H
/* Speaker of the Tab5 (0.9.0): ES8388 codec (I2C 0x10, DAC only), I2S
 * (MCLK G30, BCLK G27, LRCK G29, DOUT G26), NS4150B amplifier (expander
 * 0x43, P1). Pin map and codec sequence from Espressif's m5stack_tab5 BSP
 * (bsp_audio.c) and esp_codec_dev (es8388.c), Apache-2.0. */
#include "app/meshcore_sound.h"
#include "esp_err.h"
#include <stdbool.h>

/* Codec set up and a player task started; the amplifier stays off. */
esp_err_t tab5_audio_init(void);
/* Queues the sound (one waits; more are dropped: never a stack of chimes).
 * Any thread. volume 0..100. False: not initialised or the queue is full. */
bool tab5_audio_play(meshcore_sound_t sound, unsigned int volume);
#endif
