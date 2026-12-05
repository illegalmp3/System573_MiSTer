/* msu_bridge: the Multisession Unit server (support/s573/s573_msu.c) on the far end
 * of MAME's DrumMania 10th Mix, for the reference runs. MAME's Lua side appends
 * what the 573 sends to UP; this appends what the unit sends to DOWN.
 *   UP records:   u32 ms, u16 n, n bytes   (n = 0: time only; ms = 0xffffffff: quit)
 *   DOWN records: u32 ms, u16 n, n bytes
 * Time is MAME's emulated time, so the unit's timers run in the game's time. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include "s573_msu.h"

static msu_t m;

int main(int argc, char **argv)
{
    FILE *up, *dn;
    long off = 0;
    uint32_t next_tick = 0, idle = 0;
    char last_note[256] = "";
    if (argc < 3) { fprintf(stderr, "usage: msu_bridge UP DOWN\n"); return 2; }
    msu_init(&m);
    dn = fopen(argv[2], "ab");
    for (;;) {
        uint8_t h[6], buf[65536];
        size_t got;
        up = fopen(argv[1], "rb");
        if (!up) { usleep(2000); continue; }
        fseek(up, off, SEEK_SET);
        got = fread(h, 1, 6, up);
        if (got < 6) { fclose(up); usleep(1000); if (++idle > 600000) return 3; continue; }
        {
            uint32_t ms = h[0] | h[1] << 8 | h[2] << 16 | (uint32_t)h[3] << 24;
            unsigned n = h[4] | h[5] << 8, i;
            if (fread(buf, 1, n, up) < n) { fclose(up); usleep(1000); continue; }
            fclose(up);
            idle = 0;
            off += 6 + n;
            if (ms == 0xffffffffu) break;
            msu_set_time(&m, ms);
            for (i = 0; i < n; i++) msu_rx_byte(&m, buf[i]);
            if (!next_tick) next_tick = ms + MSU_TICK_MS;
            while (ms >= next_tick) { msu_tick(&m); next_tick += MSU_TICK_MS; }
            {
                const char *nt = msu_note();
                if (nt[0] && strcmp(nt, last_note)) { printf("%10u unit note: %s\n", ms, nt); snprintf(last_note, sizeof last_note, "%s", nt); }
            }
            {
                int id;
                for (id = 1; id <= 4; id++) {
                    uint8_t out[4096];
                    int k = msu_poll(&m, id, out, sizeof out);
                    if (k > 0 && id == 1) {
                        uint8_t r[6] = { (uint8_t)ms, (uint8_t)(ms >> 8), (uint8_t)(ms >> 16), (uint8_t)(ms >> 24), (uint8_t)k, (uint8_t)(k >> 8) };
                        fwrite(r, 1, 6, dn); fwrite(out, 1, (size_t)k, dn); fflush(dn);
                        printf("%10u unit-> %d:", ms, k);
                        for (i = 0; i < (unsigned)k && i < 64; i++) printf(" %02x", out[i]);
                        printf("\n");
                    }
                }
            }
            if (n) {
                printf("%10u 573-> %u:", ms, n);
                for (i = 0; i < n && i < 64; i++) printf(" %02x", buf[i]);
                printf("\n");
            }
            fflush(stdout);
        }
    }
    printf("quit; session msgs %u, frames in %u bad %u out %u\n", m.session_msgs, m.frames_in, m.frames_bad, m.frames_out);
    return 0;
}
