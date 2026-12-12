#ifndef MESHCORE_SOUND_H
#define MESHCORE_SOUND_H
/* Notification sounds of CORE5 (0.9.0): short chimes made in code (no
 * audio file), as 16-bit mono samples; the Tab5 plays them through its
 * ES8388 codec and speaker (firmware/main/tab5_audio.c). Pure functions,
 * any thread. */
#include <stddef.h>
#include <stdint.h>

typedef enum {
    MESHCORE_SOUND_MESSAGE = 0, /* a message: two notes, up */
    MESHCORE_SOUND_CONTACT,     /* a new node: three quick notes, up */
    MESHCORE_SOUND_UPDATE,      /* a new version: one soft note */
    MESHCORE_SOUND_COUNT
} meshcore_sound_t;

/* Length of the sound at that sample rate, in frames (0: unknown sound or rate). */
size_t meshcore_sound_frames(meshcore_sound_t sound, uint32_t rate);
/* Frames [offset, offset + count) of the sound into out; returns how many
 * were written (fewer at the end, 0 after it). Peaks stay under half of
 * full scale: the volume is the codec's (meshcore_sound_dac_volume). */
size_t meshcore_sound_render(meshcore_sound_t sound, uint32_t rate, size_t offset, int16_t *out, size_t count);
/* Volume 0..100 (prefs) to the ES8388 DAC attenuation register (0x00 =
 * 0 dB, 0.5 dB a step, 0xC0 = -96 dB): 40 log10(v/100) dB, so 50 % is
 * -12 dB and 10 % is -40 dB. 0: 0xC0. */
uint8_t meshcore_sound_dac_volume(unsigned int volume);
#endif
