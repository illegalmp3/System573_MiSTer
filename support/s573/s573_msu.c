/* s573_msu.c -- the Multisession Unit's server, as far as one cabinet meets it.
 *
 * Read out of the unit's own program, GXA25PWB.EBF (on the multisession disc;
 * b05jba02 here, load address 0x80000000, big-endian TX39), and checked against
 * the game's side (DrumMania 5th Mix, 0x80010000). The addresses below are the
 * unit's unless they say "game".
 *
 * The line (both ends: slipdrv.c in the unit, 0x8009c334.. in the game):
 *   SLIP (RFC 1055) frames; inside, a 2-byte header, the messages, and a
 *   PPP FCS-16 (RFC 1662, residue 0xf0b8, sent complemented, low byte first).
 *   header[0]: upper nibble 0.  header[1]: bits 7-5 = sender (0 = not yet
 *   assigned / the unit), bits 4-0 = destination mask (bit 0 = the unit, bit n =
 *   the cabinet on the unit's port n-1). A frame is 4..64 bytes (0x80003048).
 *   The unit is id 0; a frame from port p with sender 0 must be addressed to the
 *   unit alone (header[1] == 0x01), one with a sender must name p+1.
 * Messages (one or more per frame, each starting with its type byte):
 *   02 len id[len]  register (handler 0x80001238) -> 03 <client id>
 *   04 a b          ask for client a's id, b bytes (0x800014b0) -> 05 b id[b]
 *   06 len data     echo (0x8000110c) -> 07 len data
 *   1e              ping (0x80001048) -> 1f
 *   20              unit check (0x8000250c) -> 21 04 <status, 32-bit LE>
 *   and, unasked, 01 <gen<<4 | members>, four times after every membership
 *   change (0x800013d4).
 * The other types the unit knows (0x40-0x68: session play, the backing tracks)
 * are logged, not answered: one cabinet alone does not use them (to be confirmed
 * by the log).
 * Released under the GNU GPL v2. */
#include "s573_msu.h"
#include <string.h>
#include <stdio.h>

static char note[512];
const char *msu_note(void) { return note; }

uint16_t msu_fcs16(uint16_t f, const uint8_t *p, size_t n)
{
    while (n--) {
        int i;
        f ^= *p++;
        for (i = 0; i < 8; i++) f = (f & 1) ? (uint16_t)((f >> 1) ^ 0x8408) : (uint16_t)(f >> 1);
    }
    return f;
}

/* 0x80000cec: a client starts over (sockets flushed, every reply state cleared,
 * its id entry zeroed); its membership notice restarts from the current state */
static void client_reset(msu_t *m, msu_client_t *c)
{
    memset(c, 0, sizeof *c);
    c->nt_pending = m->members;          /* 0x80001390 */
    c->nt_gen     = m->gen - 1;
}

/* 0x80000e54: client id joins -- a new generation, every client told */
static void member_add(msu_t *m, int id)
{
    int i;
    m->members |= 1u << (id - 1);
    m->gen++;
    for (i = 0; i < MSU_CLIENTS; i++) {
        m->c[i].nt_pending |= 1u << (id - 1);
        m->c[i].nt_sent = 0;
    }
}

void msu_init(msu_t *m)
{
    int i;
    memset(m, 0, sizeof *m);
    for (i = 0; i < MSU_CLIENTS; i++) client_reset(m, &m->c[i]);
    m->status = 0;   /* 0x800005cc sets 1 or 2 only when a self-check fails */
}

/* the messages of one frame from client id (0x80000ab4 + the handler table at
 * 0x80012de8); returns 0 when it stopped at a type it does not answer */
static int handle(msu_t *m, int id, const uint8_t *p, int n)
{
    msu_client_t *c = &m->c[id - 1];
    int k = 0, used;
    char *w = note; size_t room = sizeof note;
    w[0] = 0;

    /* an unregistered client is heard only for 02 and 20 (0x80000b2c) */
    if (!c->registered && n > 0 && p[0] != 0x02 && p[0] != 0x20) {
        snprintf(w, room, "msu: type %02x from unregistered client %d ignored", p[0], id);
        return 1;
    }
    while (k < n) {
        const uint8_t *q = p + k;
        int left = n - k;
        switch (q[0]) {
        case 0x02: {                                 /* register */
            int L;
            if (left < 2 || 2 + q[1] > left) return 1;
            L = q[1];
            used = 2 + L;
            if (!(c->registered && memcmp(c->id, q + 2, (size_t)L) == 0)) {
                if (L > 32) L = 32;
                client_reset(m, c);
                member_add(m, id);
                memcpy(c->id, q + 2, (size_t)L);
                c->registered = 1;
            }
            c->reply03 = 1;
            break;
        }
        case 0x04:                                   /* whose id? */
            if (left < 3) return 1;
            used = 3;
            if (c->q04_n >= 5) { c->q04_ovf++; break; }
            c->q04[c->q04_n].a = q[1];
            c->q04[c->q04_n].b = q[2];
            c->q04_n++;
            break;
        case 0x06: {                                 /* echo */
            int L;
            if (left < 2 || 2 + q[1] > left) return 1;
            used = 2 + q[1];
            L = q[1] > 0x3e ? 0x3e : q[1];
            memcpy(c->echo, q + 2, (size_t)L);
            c->echo_len = L;
            c->reply07 = 1;
            break;
        }
        case 0x1e: used = 1; c->reply1f = 1; break;  /* ping */
        case 0x20: used = 1; c->reply21 = 1; break;  /* unit check */
        default:
            m->unknown++;
            m->last_unknown = q[0];
            {
                int i, o = snprintf(w, room, "msu: type %02x not answered (%d bytes:", q[0], left);
                for (i = 0; i < left && i < 48 && o < (int)room - 4; i++) o += snprintf(w + o, room - o, " %02x", q[i]);
                snprintf(w + o, room - o, ")");
            }
            return 0;
        }
        k += used;
    }
    return 1;
}

int msu_rx_byte(msu_t *m, uint8_t b)
{
    const uint8_t *f = m->rx;
    int n, s5, dest;

    if (b != 0xC0) {
        if (m->rx_esc) {
            m->rx_esc = 0;
            if (b == 0xDC) b = 0xC0; else if (b == 0xDD) b = 0xDB;
        } else if (b == 0xDB) { m->rx_esc = 1; return 0; }
        if (m->rx_len < (int)sizeof m->rx) m->rx[m->rx_len++] = b; else m->rx_long = 1;
        return 0;
    }
    n = m->rx_len;
    m->rx_len = 0; m->rx_esc = 0;
    if (n == 0 && !m->rx_long) return 0;            /* END END: nothing between */
    note[0] = 0;
    if (m->rx_long || n < 4 || n > 64 || (f[0] & 0xf0) || msu_fcs16(0xffff, f, (size_t)n) != 0xf0b8) {
        m->rx_long = 0;
        m->frames_bad++;
        snprintf(note, sizeof note, "msu: frame dropped (length %d, bad header or FCS)", n);
        return 0;
    }
    s5 = f[1] >> 5;                                   /* sender */
    dest = f[1] & 0x1f;
    /* the 573 is on the unit's port 0: sender 0 = "to the unit", else it must be 1 */
    if (s5 == 0 ? f[1] != 0x01 : s5 != 1) {
        m->frames_bad++;
        snprintf(note, sizeof note, "msu: frame dropped (header %02x %02x)", f[0], f[1]);
        return 0;
    }
    if (!(dest & 1)) {                                /* for other cabinets: none */
        snprintf(note, sizeof note, "msu: frame for cabinets %02x (none fitted) dropped", dest & 0x1e);
        return 0;
    }
    m->frames_in++;
    handle(m, 1, f + 2, n - 4);
    return 1;
}

/* the reply buffer of one client pass: the unit's send buffer is 0x40 bytes and
 * a full one is flushed as its own frame before the pass goes on (0x80000c2c) */
typedef struct { uint8_t b[0x40]; int n; uint8_t *out; int out_max, out_n, id; msu_t *m; } pass_t;

static void flush(pass_t *s)
{
    uint8_t f[0x40 + 4];
    uint16_t fcs;
    int i, n = 0, o;
    if (!s->n) return;
    f[n++] = 0x00;
    f[n++] = (uint8_t)((0 << 5) | (1u << s->id));   /* from the unit (0x80003240) */
    memcpy(f + n, s->b, (size_t)s->n); n += s->n;
    fcs = (uint16_t)~msu_fcs16(0xffff, f, (size_t)n);
    f[n++] = (uint8_t)fcs; f[n++] = (uint8_t)(fcs >> 8);
    o = s->out_n;
    if (o + 2 * n + 2 > s->out_max) { s->n = 0; return; }
    s->out[o++] = 0xC0;                              /* slipdrv.c 0x800034c4 */
    for (i = 0; i < n; i++) {
        if (f[i] == 0xC0)      { s->out[o++] = 0xDB; s->out[o++] = 0xDC; }
        else if (f[i] == 0xDB) { s->out[o++] = 0xDB; s->out[o++] = 0xDD; }
        else s->out[o++] = f[i];
    }
    s->out[o++] = 0xC0;
    s->out_n = o;
    s->m->frames_out++;
    s->n = 0;
}

static void put(pass_t *s, const uint8_t *p, int n)
{
    if (s->n + n > (int)sizeof s->b) flush(s);
    memcpy(s->b + s->n, p, (size_t)n);
    s->n += n;
}

int msu_poll(msu_t *m, int id, uint8_t *out, int out_max)
{
    msu_client_t *c = &m->c[id - 1];
    pass_t s;
    uint8_t r[2 + 32];
    int i;

    memset(&s, 0, sizeof s);
    s.out = out; s.out_max = out_max; s.id = id; s.m = m;

    if (c->reply21) {                                /* 0x80002518 */
        uint32_t st = c->registered ? 0 : m->status; /* ctx+0x1a08: cleared by a client reset */
        r[0] = 0x21; r[1] = 4;
        r[2] = (uint8_t)st; r[3] = (uint8_t)(st >> 8); r[4] = (uint8_t)(st >> 16); r[5] = (uint8_t)(st >> 24);
        put(&s, r, 6); c->reply21 = 0;
    }
    if (c->reply03) {                                /* 0x80001328 */
        r[0] = 0x03; r[1] = (uint8_t)id;
        put(&s, r, 2); c->reply03 = 0;
    }
    if (c->q04_n || c->q04_ovf) {                    /* 0x80001568 */
        for (;;) {
            while (c->q04_n > 0) {
                int a = c->q04[0].a, L = 0;
                r[0] = 0x05; r[1] = 0;
                if (a < 5) {
                    L = c->q04[0].b > 32 ? 32 : c->q04[0].b;
                    r[1] = (uint8_t)L;
                    if (a >= 1) memcpy(r + 2, m->c[a - 1].id, (size_t)L);
                    else memset(r + 2, 0, (size_t)L);   /* id 0: the unit, never registered */
                }
                put(&s, r, 2 + L);
                for (i = 1; i < c->q04_n; i++) c->q04[i - 1] = c->q04[i];
                c->q04_n--;
            }
            if (c->q04_ovf-- > 0) { c->q04_n = 1; c->q04[0].a = 0; c->q04[0].b = 0; continue; }
            c->q04_ovf = 0;
            break;
        }
    }
    if (c->reply1f) {                                /* 0x80001098 */
        r[0] = 0x1f; put(&s, r, 1); c->reply1f = 0;
    }
    if (c->reply07) {                                /* 0x80001194 */
        uint8_t e[2 + 0x3e];
        e[0] = 0x07; e[1] = (uint8_t)c->echo_len;
        memcpy(e + 2, c->echo, (size_t)c->echo_len);
        put(&s, e, 2 + c->echo_len); c->reply07 = 0;
    }
    if (c->nt_gen != m->gen) {                       /* 0x800013d4 */
        if (c->nt_pending == 0 && m->members == 0) {
            c->nt_gen = m->gen;
        } else {
            r[0] = 0x01;
            r[1] = (uint8_t)(((m->gen & 0xff) << 4) | (c->nt_pending & 0x0f));
            put(&s, r, 2);
            if (++c->nt_sent >= 4) {
                int clear = 0;
                c->nt_pending = 0;
                c->nt_gen = m->gen;
                c->nt_sent = 0;
                for (i = 0; i < MSU_CLIENTS; i++) if (m->c[i].nt_pending == 0) clear++;   /* 0x80000ee0 */
                if (clear >= 4) m->members = 0;
            }
        }
    }
    flush(&s);
    return s.out_n;
}
