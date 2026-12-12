/* Notification chimes (0.9.0): lengths, bounds, no click, volume curve. */
#include "app/meshcore_sound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x)                                                                                                  \
    do {                                                                                                          \
        if (!(x)) {                                                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #x);                                 \
            exit(EXIT_FAILURE);                                                                                   \
        }                                                                                                         \
    } while (0)

static int16_t buf[24000];

int main(void)
{
    const uint32_t rate = 24000;
    CHECK(meshcore_sound_frames(MESHCORE_SOUND_MESSAGE, rate) == 450U * 24U); /* 110 + 340 ms */
    CHECK(meshcore_sound_frames(MESHCORE_SOUND_CONTACT, rate) == 480U * 24U);
    CHECK(meshcore_sound_frames(MESHCORE_SOUND_UPDATE, rate) == 380U * 24U);
    CHECK(meshcore_sound_frames(MESHCORE_SOUND_COUNT, rate) == 0 && meshcore_sound_frames(MESHCORE_SOUND_MESSAGE, 0) == 0);
    for (int s = 0; s < MESHCORE_SOUND_COUNT; ++s) {
        size_t total = meshcore_sound_frames((meshcore_sound_t)s, rate);
        CHECK(total > 0 && total < sizeof(buf) / sizeof(buf[0]));
        /* In chunks of 240 frames, as the Tab5 plays it: same as in one go. */
        static int16_t whole[24000];
        CHECK(meshcore_sound_render((meshcore_sound_t)s, rate, 0, whole, total + 100) == total);
        size_t off = 0, n;
        while ((n = meshcore_sound_render((meshcore_sound_t)s, rate, off, buf + off, 240)) > 0)
            off += n;
        CHECK(off == total && memcmp(buf, whole, total * sizeof(int16_t)) == 0);
        CHECK(meshcore_sound_render((meshcore_sound_t)s, rate, total, buf, 10) == 0);
        int peak = 0;
        long jump = 0;
        for (size_t i = 0; i < total; ++i) {
            int a = whole[i] < 0 ? -whole[i] : whole[i];
            peak = a > peak ? a : peak;
            if (i > 0) {
                long d = (long)whole[i] - whole[i - 1];
                jump = labs(d) > jump ? labs(d) : jump;
            }
        }
        /* Loud enough, under half of full scale, no click: it starts and
         * ends at 0 and never jumps between two samples. */
        CHECK(peak > 6000 && peak <= 16384);
        CHECK(abs(whole[0]) < 200 && abs(whole[total - 1]) < 200);
        CHECK(jump < 8000); /* a 3.1 kHz harmonic moves ~5600 a sample; a click is a full-scale step */
    }
    CHECK(meshcore_sound_render(MESHCORE_SOUND_MESSAGE, rate, 0, NULL, 10) == 0);
    /* Volume: 100 % = 0 dB, 50 % = -12 dB, 10 % = -40 dB, 0 = -96 dB; never louder as it goes down. */
    CHECK(meshcore_sound_dac_volume(100) == 0x00 && meshcore_sound_dac_volume(150) == 0x00);
    CHECK(meshcore_sound_dac_volume(50) == 24 && meshcore_sound_dac_volume(10) == 80);
    CHECK(meshcore_sound_dac_volume(0) == 0xC0 && meshcore_sound_dac_volume(1) == 160);
    for (unsigned int v = 1; v <= 100; ++v)
        CHECK(meshcore_sound_dac_volume(v) <= meshcore_sound_dac_volume(v - 1));
    puts("sound: chimes, chunks, bounds, no click, volume curve passed");
    return EXIT_SUCCESS;
}
