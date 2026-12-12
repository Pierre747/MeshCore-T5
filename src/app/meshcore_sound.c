#include "meshcore_sound.h"
#include <math.h>

typedef struct {
    float hz;
    uint16_t start_ms, length_ms;
} note_t;

/* Notes high enough for a small speaker (its low end is weak). */
static const note_t message[] = {{1046.5f, 0, 160}, {1568.0f, 110, 340}};                            /* C6, G6 */
static const note_t contact[] = {{784.0f, 0, 120}, {1046.5f, 90, 120}, {1318.5f, 180, 300}};        /* G5, C6, E6 */
static const note_t update[] = {{880.0f, 0, 380}};                                                   /* A5 */

static const note_t *notes(meshcore_sound_t s, size_t *n)
{
    switch (s) {
    case MESHCORE_SOUND_MESSAGE: *n = sizeof(message) / sizeof(message[0]); return message;
    case MESHCORE_SOUND_CONTACT: *n = sizeof(contact) / sizeof(contact[0]); return contact;
    case MESHCORE_SOUND_UPDATE: *n = sizeof(update) / sizeof(update[0]); return update;
    default: *n = 0; return NULL;
    }
}

size_t meshcore_sound_frames(meshcore_sound_t s, uint32_t rate)
{
    size_t n;
    const note_t *list = notes(s, &n);
    if (list == NULL || rate == 0)
        return 0;
    uint32_t end = 0;
    for (size_t i = 0; i < n; ++i)
        if ((uint32_t)list[i].start_ms + list[i].length_ms > end)
            end = (uint32_t)list[i].start_ms + list[i].length_ms;
    return (size_t)((uint64_t)end * rate / 1000U);
}

size_t meshcore_sound_render(meshcore_sound_t s, uint32_t rate, size_t offset, int16_t *out, size_t count)
{
    size_t n, total = meshcore_sound_frames(s, rate);
    const note_t *list = notes(s, &n);
    if (list == NULL || out == NULL || offset >= total)
        return 0;
    if (count > total - offset)
        count = total - offset;
    const float two_pi = 6.28318530718f;
    for (size_t f = 0; f < count; ++f) {
        float t = (float)(offset + f) / (float)rate, v = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            float u = t - list[i].start_ms / 1000.0f, len = list[i].length_ms / 1000.0f;
            if (u < 0.0f || u >= len)
                continue;
            /* Bell: a quick rise (no click), a decay, then a short fade to 0 at the end. */
            float env = (u < 0.004f ? u / 0.004f : 1.0f) * expf(-u / 0.12f);
            if (len - u < 0.010f)
                env *= (len - u) / 0.010f;
            float phase = two_pi * list[i].hz * u;
            v += env * (sinf(phase) + 0.25f * sinf(2.0f * phase));
        }
        float sample = v * 0.28f * 32767.0f; /* two notes overlapping stay under 0.5 full scale */
        if (sample > 16383.0f)
            sample = 16383.0f;
        if (sample < -16384.0f)
            sample = -16384.0f;
        out[f] = (int16_t)lrintf(sample);
    }
    return count;
}

uint8_t meshcore_sound_dac_volume(unsigned int volume)
{
    if (volume == 0)
        return 0xC0;
    if (volume >= 100)
        return 0x00;
    float db = 40.0f * log10f((float)volume / 100.0f); /* < 0 */
    long reg = lrintf(-2.0f * db);
    return (uint8_t)(reg > 0xC0 ? 0xC0 : reg);
}
