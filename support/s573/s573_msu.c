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
 *   ff seq ack len data[len]  a segment of the reliable stream (0x800027a0 /
 *                   0x80002a04): once registered, the cabinet's requests (04, the
 *                   session play) and the unit's answers to them (05) travel in it
 *   and, unasked, 01 <gen<<4 | changed>, four times after every membership
 *   change (0x800013d4).
 * Which way each answer goes (ctx sockets): 03, 07, 1f, 21 and 01 straight in the
 * frame (+0x1c), 05 into the stream (+0x3c); 02, 06, 1e, 20 and ff are read
 * straight from the frame (+0x2c), 04 from what the stream delivered (+0x4c).
 * 00 is a one-byte filler (0x800016c0), in a frame or in the stream.
 * Session play, the backing track the unit plays from its own disc (handler
 * table 0x80012e10, answers from the pass table 0x80012e78), all in the stream:
 *   40 len name   open/play a file   (0x80001724) -> 41 ok   (0x80001804)
 *   42            stop               (0x80001868) -> 43 ok   (0x800018fc)
 *   44 v          volume, 0..0x7f    (0x80001960) -> 45 ok   (0x80001a18)
 *   4a x          (audio, x&1)       (0x80001a7c) -> 4b ok   (0x80001b34)
 *   48 x / 4c x   report client x&3's play position every x>>2 ticks of 16 ms
 *                 (0x80001b98 / 0x80001c68) -> 49 01 / 4d 01; the reports go
 *                 straight in a frame: 46 00 pos[4] / 4e pos[3] (0x80001d34)
 *   50 a b c      mixer routing      (0x80001ef0) -> 51 ok   (0x800020a4)
 *   58 x, 60 x, 62 x  mixer settings (0x80002108 / 0x80002200 / 0x800022f8)
 *                 -> 59 01, 61 01, 63 01
 *   68            (audio reset)      (0x800023f8) -> 69 ok   (0x8000245c)
 *   and 47 <ok> when a track ends (0x80001e04).
 *   "ok" is 1 when the request was taken, 0 when refused. The audio requests
 *   (40, 42 via 0x80005f6c; 44, 4a via 0x8000691c) go to the unit's audio task,
 *   which takes them unless its queue is full, and which reports each one done
 *   to the event task (0x80006b28 -> 0x80000f64: ctx+0x19ac+0x3c = 1, +0x40 =
 *   status, 0 = done; a done 40 sets +0x2c "playing", a done 42 clears it); the
 *   next 16 ms tick turns that into 47 01 (47 00 on an error). The game counts a
 *   request finished only on that 47 (its 41/43/45/4b handlers act on refusals
 *   alone; game 0x80065f58..0x80066154), so DrumMania 10th Mix's BGM loader
 *   (0x8010653c, "PLEASE WAIT A MOMENT.") waits for it. No audio is played
 *   here: every request is done at once with status 0, and every play position
 *   is 0. The mixer requests (50-62) write the unit's FPGA and always succeed;
 *   68 is done in the handler (0x80005878) with no event. DrumMania 10th Mix
 *   sends 58 60 62 4c 50 4a right after it registers and waits for the
 *   answers (game 0x80062e18..).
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

/* the unit's byte queues */
static int  q_avail(const msu_q_t *q) { return q->end - q->rd; }
static int  q_write(msu_q_t *q, const uint8_t *p, int n)
{
    if (q->rd) { memmove(q->b, q->b + q->rd, (size_t)(q->end - q->rd)); q->end -= q->rd; q->rd = 0; }
    if (n > (int)sizeof q->b - q->end) n = (int)sizeof q->b - q->end;
    memcpy(q->b + q->end, p, (size_t)n);
    q->end += n;
    return n;
}
static void q_skip(msu_q_t *q, int n) { if (n > q_avail(q)) n = q_avail(q); q->rd += n; }

static int32_t clamp_rto(int32_t v) { return v > 8000 ? 8000 : v < 400 ? 400 : v; }

/* 0x800026d8 with the arguments 0x80000cec gives it: sequence numbers from 0,
 * windows 0x40, srtt 0, rttvar 8 */
static void stream_init(msu_stream_t *t)
{
    memset(t, 0, sizeof *t);
    t->peer_win = 0x40;
    t->rttvar = 8;
    t->rto = clamp_rto(t->srtt + 4 * t->rttvar);
}

/* 0x80000cec: a client starts over (sockets flushed, every reply state cleared,
 * its id entry zeroed, its stream restarted); its membership notice restarts
 * from the current state */
static void client_reset(msu_t *m, msu_client_t *c)
{
    memset(c, 0, sizeof *c);
    c->last_heard = m->now;
    c->nt_pending = m->members;          /* 0x80001390 */
    c->nt_gen     = m->gen - 1;
    stream_init(&c->st);
    c->sp.chan  = 0x13;                  /* 0x800016d0(ctx+0x19ac, id, 0x13) */
    c->sp.watch = (int)(c - m->c);       /* +0x28 = id - 1: its own track */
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

static void note_unknown(msu_t *m, const char *where, const uint8_t *q, int left)
{
    int i, o;
    m->unknown++;
    m->last_unknown = q[0];
    o = snprintf(note, sizeof note, "msu: type %02x %s not answered (%d bytes:", q[0], where, left);
    for (i = 0; i < left && i < 48 && o < (int)sizeof note - 4; i++) o += snprintf(note + o, sizeof note - o, " %02x", q[i]);
    snprintf(note + o, sizeof note - o, ")");
}

/* 0x800027a0: a stream segment; returns the bytes it takes from the frame, 0 if
 * it is incomplete */
static int stream_rx(msu_t *m, msu_client_t *c, const uint8_t *p, int n)
{
    msu_stream_t *t = &c->st;
    int seq, ack, len, tot, d;
    if (n < 4) return 0;
    seq = p[1]; ack = p[2]; len = p[3];
    tot = 4 + len;
    if (len > 0x40) return tot > n ? n : tot;
    if ((int8_t)(uint8_t)(ack - t->snd_nxt) > 0) return tot > n ? n : tot;   /* acks what was never sent */
    d = (int8_t)(uint8_t)(ack - t->snd_una);
    if (d > 0) {                                     /* new data acknowledged */
        int sampled = 0;
        uint32_t ts = 0;
        q_skip(&c->stx, d);
        t->snd_una = (uint8_t)ack;
        while (t->n > 0 && (int8_t)(uint8_t)(ack - t->ring[t->head].end) >= 0) {
            sampled = 1;
            ts = t->ring[t->head].t;
            t->n--;
            t->head = (t->head + 1) & 7;
        }
        if (sampled) {
            int32_t delta = (int32_t)(m->now - ts) - t->srtt;
            t->srtt += delta >> 3;
            if (delta < 0) delta = -delta;
            t->rttvar += (delta - t->rttvar) >> 2;
            t->rto = clamp_rto(t->srtt + t->rttvar * 4);
            t->retries = 0;
        }
    }
    if (len == 0) return tot;
    if (n < tot) return 0;
    if ((int8_t)(uint8_t)(seq - t->rcv_nxt) > 0) return tot;               /* a gap: wait for the resend */
    if ((int8_t)(uint8_t)(seq + len - t->rcv_nxt) <= 0) return tot;        /* all seen before */
    {
        int off = (uint8_t)(t->rcv_nxt - seq), take = len - off;
        int room = (int)sizeof c->srx.b - q_avail(&c->srx);
        if (take > room) take = room;
        q_write(&c->srx, p + 4 + off, take);
        t->ack_due = 1;
        t->rcv_nxt = (uint8_t)(t->rcv_nxt + take);
    }
    return tot;
}

/* the messages the stream delivered (0x80004fb8 on ctx+0x4c, registered only).
 * A message not complete yet stays for the next segment; one the unit does not
 * answer is logged and, like the unit's dispatcher, blocks what follows. */
/* the audio task's "done" for the request just taken, status 0, as the event
 * task records it (0x80000fcc): +0x3c = 1, +0x40 = status; done play -> playing,
 * done stop -> not playing. The next tick sends the 47. */
static void audio_done(msu_client_t *c)
{
    c->sp.ev = 1;
    c->sp.ev_status = 0;
    if (c->sp.last_cmd == 1) c->sp.playing = 1;
    else if (c->sp.last_cmd == 2) c->sp.playing = 0;
}

static void stream_dispatch(msu_t *m, msu_client_t *c)
{
    static const uint8_t size[0x69] = {          /* bytes each session request takes */
        [0x42] = 1, [0x44] = 2, [0x48] = 2, [0x4a] = 2, [0x4c] = 2, [0x50] = 4,
        [0x58] = 2, [0x60] = 2, [0x62] = 2, [0x68] = 1,
    };
    while (q_avail(&c->srx) > 0) {
        const uint8_t *q = c->srx.b + c->srx.rd;
        int left = q_avail(&c->srx), used;
        switch (q[0]) {
        case 0x00: used = 1; break;                  /* 0x800016c0: filler */
        case 0x04:                                   /* 0x800014b0: whose id? */
            if (left < 3) return;
            if (c->q04_n >= 5) c->q04_ovf++;
            else { c->q04[c->q04_n].a = q[1]; c->q04[c->q04_n].b = q[2]; c->q04_n++; }
            used = 3;
            break;
        case 0x40: {                                 /* 0x80001724 via 0x80005058: 40 len name */
            int L;
            if (left < 2 || left < 2 + q[1]) return;
            used = 2 + q[1];
            L = q[1] > 0x40 ? 0x40 : q[1];
            memcpy(c->sp.name, q + 2, (size_t)L); c->sp.name[L] = 0;
            c->sp.st41 = 1; c->sp.last_cmd = 1; c->sp.playing = 0;   /* 0x800017d0.. */
            audio_done(c);
            m->session_msgs++;
            break;
        }
        case 0x42: case 0x44: case 0x48: case 0x4a: case 0x4c: case 0x50:
        case 0x58: case 0x60: case 0x62: case 0x68:
            used = size[q[0]];
            if (left < used) return;
            m->session_msgs++;
            switch (q[0]) {
            case 0x42: c->sp.st43 = 1; c->sp.last_cmd = 2; audio_done(c); break; /* 0x80005e58 */
            case 0x44: c->sp.volume = q[1] > 0x7f ? 0x7f : q[1];                 /* 0x80005eb8 */
                       c->sp.st45 = 1; c->sp.last_cmd = 3; audio_done(c); break;
            case 0x4a: c->sp.st4b = 1; c->sp.last_cmd = 4; audio_done(c); break; /* 0x80005e8c */
            case 0x48: case 0x4c:                                               /* 0x80001b98 / 0x80001c68 */
                c->sp.interval = q[1] >> 2;
                c->sp.watch    = q[1] & 3;
                c->sp.via4c    = q[0] == 0x4c;
                if (q[0] == 0x48) c->sp.st49 = 1; else c->sp.st4d = 1;
                break;
            case 0x50: c->st51 = ((q[3] >> 3) & 3) == 2 ? 2 : 1; break;         /* 0x80001fe4 */
            case 0x58: c->st59 = 1; break;                                      /* 0x80006b80 */
            case 0x60: c->st61 = 1; break;                                      /* 0x80006b9c */
            case 0x62: c->st63 = 1; break;                                      /* 0x80006bb8 */
            case 0x68: c->st69 = 1; break;                                      /* 0x80005878(0x13) */
            }
            break;
        default:                                     /* 0x80005050: -3, the dispatcher stops */
            note_unknown(m, "in the stream", q, left);
            return;
        }
        q_skip(&c->srx, used);
    }
}

/* the messages of one frame from client id (0x80000ab4 + the handler table at
 * 0x80012de8); a message the unit does not answer ends the frame */
static void handle(msu_t *m, int id, const uint8_t *p, int n)
{
    msu_client_t *c = &m->c[id - 1];
    int k = 0, used;
    note[0] = 0;

    if (n <= 0) { if (c->registered) c->last_heard = m->now; return; }   /* an empty frame */
    /* an unregistered client is heard only for 02 and 20 (0x80000b2c) */
    if (!c->registered && p[0] != 0x02 && p[0] != 0x20) {
        snprintf(note, sizeof note, "msu: type %02x from unregistered client %d ignored", p[0], id);
        return;
    }
    if (c->registered && p[0] != 0x02) c->last_heard = m->now;
    while (k < n) {
        const uint8_t *q = p + k;
        int left = n - k;
        switch (q[0]) {
        case 0x02: {                                 /* register (0x80001238) */
            int L;
            if (left < 2 || 2 + q[1] > left) return;
            L = q[1];
            used = 2 + L;
            if (!(c->registered && memcmp(c->id, q + 2, (size_t)L) == 0)) {
                if (L > 32) L = 32;
                client_reset(m, c);
                member_add(m, id);
                memcpy(c->id, q + 2, (size_t)L);
                c->registered = 1;
            }
            c->last_heard = m->now;
            c->reply03 = 1;
            break;
        }
        case 0x06: {                                 /* echo (0x8000110c) */
            int L;
            if (left < 2 || 2 + q[1] > left) return;
            used = 2 + q[1];
            L = q[1] > 0x3e ? 0x3e : q[1];
            memcpy(c->echo, q + 2, (size_t)L);
            c->echo_len = L;
            c->reply07 = 1;
            break;
        }
        case 0x00: used = 1; break;                  /* filler (0x800016c0) */
        case 0x1e: used = 1; c->reply1f = 1; break;  /* ping (0x80001048) */
        case 0x20: used = 1; c->reply21 = 1; break;  /* unit check (0x8000250c) */
        case 0xff:                                   /* stream segment (0x80002658) */
            used = stream_rx(m, c, q, left);
            if (used <= 0) return;
            break;
        default:
            note_unknown(m, "in a frame", q, left);
            return;
        }
        k += used;
    }
    if (c->registered) stream_dispatch(m, c);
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
    memcpy(m->last_in, f, (size_t)n); m->last_in_len = n;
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

/* 0x80002a04: the stream's sender, last in the pass; -9 = the cabinet is gone */
static int stream_tx(msu_t *m, msu_client_t *c, pass_t *s)
{
    msu_stream_t *t = &c->st;
    int room, unsent, win, n;
    uint8_t h[4];

    if (t->n > 0 && (int32_t)(m->now - (t->ring[t->head].t + (uint32_t)(t->rto >> 3))) > 0) {
        if (++t->retries >= 10) { m->timeouts++; return -9; }
        t->rto = t->rto * 2 > 8000 ? 8000 : t->rto * 2;
        t->head = t->tail = t->n = 0;
        t->snd_nxt = t->snd_una;                     /* go back and resend */
        m->retransmits++;
    }
    room = (int)sizeof s->b - s->n;
    if (room < 4) { flush(s); room = (int)sizeof s->b; }
    room -= 4;
    unsent = q_avail(&c->stx) - (uint8_t)(t->snd_nxt - t->snd_una);
    n = unsent < room ? unsent : room;
    win = (uint8_t)(t->snd_una + t->peer_win - t->snd_nxt);
    if (win < n) n = win;
    if (n <= 0) n = 0;
    else if (t->n < 8) {
        t->ring[t->tail].t = m->now;
        t->ring[t->tail].end = (uint8_t)(t->snd_nxt + n);
        t->tail = (t->tail + 1) & 7;
        t->n++;
    } else n = 0;
    if (n == 0 && !t->ack_due) return 0;
    t->ack_due = 0;
    h[0] = 0xff; h[1] = t->snd_nxt; h[2] = t->rcv_nxt; h[3] = (uint8_t)n;
    put(s, h, 4);
    if (n) {
        put(s, c->stx.b + c->stx.rd + (uint8_t)(t->snd_nxt - t->snd_una), n);
        t->snd_nxt = (uint8_t)(t->snd_nxt + n);
    }
    return 0;
}

/* a two-byte answer into the stream (0x80004824 on ctx+0x3c: all or nothing);
 * 0 when there is no room yet -- the answer stays owed for the next pass */
static int stream_reply(msu_client_t *c, uint8_t type, int ok)
{
    uint8_t r[2];
    if ((int)sizeof c->stx.b - q_avail(&c->stx) < 2) return 0;
    r[0] = type; r[1] = (uint8_t)(ok ? 1 : 0);
    q_write(&c->stx, r, 2);
    return 1;
}

int msu_poll(msu_t *m, int id, uint8_t *out, int out_max)
{
    msu_client_t *c = &m->c[id - 1];
    pass_t s;
    uint8_t r[2 + 32];
    int i;

    memset(&s, 0, sizeof s);
    s.out = out; s.out_max = out_max; s.id = id; s.m = m;
    note[0] = 0;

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
    if (c->q04_n || c->q04_ovf) {                    /* 0x80001568: into the stream */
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
                if ((int)sizeof c->stx.b - q_avail(&c->stx) < 2 + L) goto q04_full;
                q_write(&c->stx, r, 2 + L);
                for (i = 1; i < c->q04_n; i++) c->q04[i - 1] = c->q04[i];
                c->q04_n--;
            }
            if (c->q04_ovf-- > 0) { c->q04_n = 1; c->q04[0].a = 0; c->q04[0].b = 0; continue; }
            c->q04_ovf = 0;
            break;
        }
    }
q04_full:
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
    /* session play, in the pass table's order (0x80012e78) */
#define SREPLY(st, type, ok) do { if ((st) && stream_reply(c, (type), (ok))) (st) = 0; } while (0)
    SREPLY(c->sp.st41, 0x41, c->sp.st41 == 1);       /* 0x80001804 */
    SREPLY(c->sp.st43, 0x43, c->sp.st43 == 1);       /* 0x800018fc */
    SREPLY(c->sp.st45, 0x45, c->sp.st45 == 1);       /* 0x80001a18 */
    SREPLY(c->sp.st4b, 0x4b, c->sp.st4b == 1);       /* 0x80001b34 */
    SREPLY(c->sp.st49, 0x49, 1);                     /* 0x80001c0c */
    SREPLY(c->sp.st4d, 0x4d, 1);                     /* 0x80001cd8 */
    if (c->sp.pos_due) {                             /* 0x80001d34: straight in the frame */
        uint32_t p = c->sp.pos;
        if (c->sp.via4c) {
            r[0] = 0x4e; r[1] = (uint8_t)p; r[2] = (uint8_t)(p >> 8); r[3] = (uint8_t)(p >> 16);
            put(&s, r, 4);
        } else {
            r[0] = 0x46; r[1] = 0; r[2] = (uint8_t)p; r[3] = (uint8_t)(p >> 8);
            r[4] = (uint8_t)(p >> 16); r[5] = (uint8_t)(p >> 24);
            put(&s, r, 6);
        }
        c->sp.pos_due = 0;
    }
    SREPLY(c->sp.end_due, 0x47, c->sp.ev_status == 0);   /* 0x80001e04 */
    SREPLY(c->st51, 0x51, c->st51 == 1);             /* 0x800020a4 */
    SREPLY(c->st59, 0x59, 1);                        /* 0x800021a4 */
    SREPLY(c->st61, 0x61, 1);                        /* 0x8000229c */
    SREPLY(c->st63, 0x63, 1);                        /* 0x80002394 */
    SREPLY(c->st69, 0x69, c->st69 == 1);             /* 0x8000245c */
#undef SREPLY
    if (c->registered && stream_tx(m, c, &s) == -9) {   /* 0x80002674; -9: 0x80000c2c */
        snprintf(note, sizeof note, "msu: client %d's stream timed out 10 times -- dropped", id);
        flush(&s);
        client_reset(m, c);
        member_add(m, id);
    }
    flush(&s);
    return s.out_n;
}

/* 0x8000095c, every 16 ms: per registered cabinet, in port order */
void msu_tick(msu_t *m)
{
    int i;
    note[0] = 0;
    for (i = 0; i < MSU_CLIENTS; i++) {
        msu_client_t *c = &m->c[i];
        if (!c->registered) continue;
        /* 0x800009b8: silent for over 10 s -- dropped */
        if (m->now - c->last_heard >= 10001) {
            snprintf(note, sizeof note, "msu: client %d silent for 10 s -- dropped", i + 1);
            client_reset(m, c);
            member_add(m, i + 1);
            continue;                                /* no longer registered (0x800009e4) */
        }
        /* 0x80000a14: the play-position report, every interval ticks */
        if (c->sp.interval && ++c->sp.count >= c->sp.interval) {
            /* 0x80001e64: the watched client's position if its track plays
             * (0x80005ee4), else 0. Nothing plays here. */
            c->sp.pos = 0;
            c->sp.pos_due = 1;
            c->sp.count = 0;
        }
        /* 0x80000a4c: a track-end event from the audio task becomes a 47 */
        if (c->sp.ev) { c->sp.ev = 0; c->sp.end_due = 1; }
    }
}

uint64_t msu_clock_step(uint64_t unit_ms, uint64_t prev_wall, uint64_t wall, int paused)
{
#ifdef S573_MUT_MSU_PAUSE_CLOCK
    (void)paused;                                /* the clock runs through a pause */
    if (prev_wall) unit_ms += wall - prev_wall;
#else
    if (prev_wall && !paused) unit_ms += wall - prev_wall;
#endif
    return unit_ms;
}
