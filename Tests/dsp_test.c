#include "../Sources/Engine/fc_dsp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failed++; } } while (0)

int main(void) {
    // Scarlett-like interleaved stereo stream, then an FM3-like 4-channel stream.
    float a[8], b[16], out[8];
    for (int i = 0; i < 4; i++) {
        for (int c = 0; c < 2; c++) a[i * 2 + c] = 10 * c + i;
        for (int c = 0; c < 4; c++) b[i * 4 + c] = 100 * (c + 1) + i;
    }
    FCBuffer bufs[2] = {{2, sizeof a, a}, {4, sizeof b, b}};
    CHECK(fc_read_channel(bufs, 2, 1, out, 4) && out[0] == 10 && out[3] == 13);
    CHECK(fc_read_channel(bufs, 2, 2, out, 4) && out[0] == 100 && out[3] == 103);
    CHECK(fc_read_channel(bufs, 2, 5, out, 4) && out[2] == 402);
    CHECK(!fc_read_channel(bufs, 2, 6, out, 4) && out[0] == 0 && out[3] == 0);
    CHECK(!fc_read_channel(bufs, 2, -1, out, 4));
    CHECK(!fc_read_channel(bufs, 2, 0, out, 5));   // short buffer is refused, not overrun

    // A switched-off stream arrives as a NULL buffer; later channels keep their numbers.
    FCBuffer off[2] = {{2, 0, 0}, {4, sizeof b, b}};
    CHECK(!fc_read_channel(off, 2, 0, out, 4) && out[1] == 0);
    CHECK(fc_read_channel(off, 2, 3, out, 4) && out[1] == 201);
    fc_silence(off, 2);
    CHECK(b[0] == 0 && b[15] == 0);

    float src[4] = {1, 2, 3, 4};
    CHECK(fc_write_channel(bufs, 2, 3, src, 4) && b[1] == 1 && b[13] == 4 && b[0] == 0 && b[2] == 0);

    float x[4] = {1, 1, 1, 1};
    fc_ramp(x, 4, 0, 1);
    CHECK(fabsf(x[0] - 0.25f) < 1e-6 && fabsf(x[3] - 1) < 1e-6);
    fc_ramp(x, 4, 0, 0);
    CHECK(x[0] == 0 && x[3] == 0);
    float p[3] = {0.1f, -0.7f, 0.3f};
    CHECK(fabsf(fc_peak(p, 3) - 0.7f) < 1e-6);

    int counts[3] = {2, 0, 4};
    CHECK(fc_offset(counts, 3, 2) == 2 && fc_offset(counts, 3, 0) == 0);

    printf(failed ? "%d failed\n" : "dsp tests passed\n", failed);
    return failed != 0;
}
