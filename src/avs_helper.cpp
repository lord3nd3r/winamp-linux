// Build separately with the 32-bit libavs port. No Qt dependency.
#include "avs_protocol.h"
#include <avs.h>
#include <cstdio>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc != 2) return 1;
    // libavs prints diagnostics on stdout. Reserve the original pipe for pixels.
    FILE *out = fdopen(dup(STDOUT_FILENO), "wb");
    if (!out || !freopen("/dev/null", "w", stdout)) return 2;

    const auto engine = avs_init(".", AVS_AUDIO_EXTERNAL, AVS_BEAT_EXTERNAL);
    if (!engine || !avs_preset_load(engine, argv[1])) return 3;
    static uint32_t pixels[Avs::width * Avs::height] = {};
    Avs::Wave wave;
    int64_t position = 0;
    float average = 0;
    int cooldown = 0;
    while (fread(&wave, sizeof wave, 1, stdin) == 1) {
        if (!wave.rate) break;
        position += Avs::samples;
        avs_audio_set(engine, wave.left, wave.right, Avs::samples, wave.rate, position);
        // AVS's external audio path expects the host to supply the beat flag.
        float energy = 0;
        for (int i = 0; i < Avs::samples; ++i)
            energy += wave.left[i] * wave.left[i] + wave.right[i] * wave.right[i];
        const bool beat = !cooldown && energy > 0.1f && energy > average * 1.6f;
        average += 0.12f * (energy - average);
        if (beat) cooldown = 6;
        else if (cooldown) --cooldown;
        if (!avs_render_frame(engine, pixels, Avs::width, Avs::height, -1, beat, AVS_PIXEL_RGB0_8))
            return 4;
        for (auto &pixel : pixels) pixel |= 0xff000000u;
        if (fwrite(pixels, sizeof pixels, 1, out) != 1 || fflush(out) != 0) break;
    }
    avs_free(engine);
    return 0;
}
