/* s573_clip_decode -- write the plain MP3 stream of one scrambled 573 MP3 file.
 *
 * Runs a disc file (e.g. a DDR Solo Bass Mix D_xx.DAT) through the core's own
 * descrambler (support/s573/s573_descramble.c), as the DIO board would stream it
 * when the game loads the file and arms the window [offset, file end) with key1.
 * key2/key3 are 0, as every ddrsbm setup write shows them in the DIO logs.
 *
 *   gcc -O2 -Isupport/s573 tools/s573_clip_decode.c support/s573/s573_descramble.c \
 *       -o s573_clip_decode
 *   ./s573_clip_decode D_21.DAT 4c6e 40 1 clip.mp3     # file key1 offset ddrsbm out
 *
 * The key comes from the s573mp3 "CFG ... keys=" log line for that window. A right
 * key gives an MP3 frame sync (ff fb) as the first two bytes; a near key can too, so
 * decode the whole file (ffmpeg -v error) to confirm it: a wrong key does not decode.
 */
#include <stdio.h>
#include <stdlib.h>
#include "s573_descramble.h"

int main(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr, "usage: %s FILE KEY1(hex) OFFSET(hex) DDRSBM(0/1) OUT.mp3\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    uint8_t *dram = calloc((size_t)n + 4, 1);
    uint8_t *out = malloc((size_t)n * 2);
    if (!dram || !out || fread(dram, 1, (size_t)n, f) != (size_t)n) { fclose(f); return 1; }
    fclose(f);

    s573_desc_t s;
    s573_desc_init(&s, (uint32_t)strtoul(argv[3], 0, 16), (uint32_t)n,
                   (uint16_t)strtoul(argv[2], 0, 16), 0, 0, atoi(argv[4]));
    size_t m = s573_desc_pull(&s, dram, out, (size_t)n * 2);

    FILE *g = fopen(argv[5], "wb");
    if (!g || fwrite(out, 1, m, g) != m) { perror(argv[5]); return 1; }
    fclose(g);
    printf("%zu bytes, first bytes %02x %02x%s\n", m, out[0], out[1],
           (out[0] == 0xff && (out[1] & 0xe0) == 0xe0) ? " (MP3 frame sync -- decode it to confirm the key)" : " (no frame sync: wrong key?)");
    return 0;
}
