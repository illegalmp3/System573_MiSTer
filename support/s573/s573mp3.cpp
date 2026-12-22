/* -----------------------------------------------------------------------------
 * s573mp3.cpp - Konami System 573 HPS-side MP3 service for Main_MiSTer
 *
 * The 573's digital-audio board streams scrambled MP3 out of its sample RAM to a
 * MAS3507D. In this core the fabric owns the streamer, the descramble window and
 * the PCM ring, but NOT the decoder: decision B option (c) puts descramble +
 * minimp3 on the HPS, so this service is what turns a booting DDR title from
 * silent into playable. Gameplay, not just audio, depends on it -- ddrsbm's
 * `ready` loop reads the decoded-frame and sample counters as timing feedback.
 *
 * Shape is a near-verbatim clone of the shipping MegaDrive MD+ CDDA path
 * (support/megadrive/mdplus.cpp): a DDR3 ring + an SPI pointer exchange + a
 * core-name-gated poll hook, so ring coherence, lifecycle and deploy are all
 * solved precedent. Lifecycle in particular: core unload is a full Main process
 * teardown, so this service dies with the core and needs no explicit shutdown.
 *
 * Wire protocol: rtl/s573_hps_ext.v (CMD_573_PTRS / STATUS / CTRL / MP3CFG).
 * Ring geometry: rtl/s573_pcm_ring.v.  Pacing: rtl/s573_mp3_credit.v.
 * Decisions and risks: docs/2026-07-03-p4b-mp3-transport-design.md and
 * docs/2026-07-29-p4b-decision-b-spike-result.md.
 *
 * FOUR DEFECTS ARE PRE-CLEARED HERE. Each cost a hardware session upstream:
 *  1. THE CORE-NAME GATE. This core's CONF_STR still begins "PSX;..." because it
 *     is a PSX derivative, so Main's `orig_name` is "PSX" and a gate written
 *     against "Konami_System_573" can NEVER match. The name that is 573-specific
 *     is the .mgl <setname>, "System573". Consequence, and it is not subtle:
 *     LAUNCHING THE BARE .rbf GIVES NO MP3 AUDIO. Launch via one of the .mgl
 *     files. (docs/2026-07-31-mp3-audio-WORKING.md)
 *  2. cfg_epoch is compared as 16 bits but MP3CFG word0 carries only the low 8
 *     by design; adopting the echo makes the two permanently unequal past 255
 *     and re-applies a stale config on every poll forever.
 *     (docs/2026-08-02-mp3-stop-cfg-epoch-truncation.md)
 *  3. The ring pointer is [15:0] INCLUDING the wrap MSB, which the fabric's
 *     empty test compares; masking it to 15 bits replays up to 1.49 s of already
 *     drained PCM with underrun_cnt reading a clean zero.
 *  4. A re-arm must discard already-decoded PCM, or the previous song bleeds
 *     into the next one. (both: docs/2026-08-02-mp3-stale-pcm-residue.md)
 *
 * AND ONE TRAP THAT IS NOT A BUG IN THIS FILE: Main's stdout is /dev/null unless
 * MiSTer.ini has `debug=1` under [MiSTer] (cfg.cpp reassigns the global stdout
 * while parsing the INI). An empty log is NOT evidence that this service did not
 * run. Set debug=1 before believing any absence of output.
 *
 * Released under the GNU GPL v2.
 * ---------------------------------------------------------------------------- */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <time.h>

#include "../../spi.h"
#include "../../user_io.h"
#include "../../menu.h"      /* GetIdx_S: the files Main mounted (CD, .sav) */

#include "s573mp3_core.h"
#include "s573_logdir.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3          /* Layer III only: smaller and faster */
#define MINIMP3_NO_STDIO
#include "../../lib/minimp3/minimp3.h"

/* Work bound per poll. The decode gate itself is free-space only (never a
 * timer -- that is the MP3_UNPACED flood relocated into C), but Main is a
 * single-threaded poll loop, so one poll must not run away with 1.3 s of audio
 * and stall input handling. MEASURED 2026-10-02 (ddr3mj, `poll:` lines): one frame
 * decodes in ~480 us avg / ~1 ms max, so the old cap of 12 was up to ~6 ms of
 * Main blocked on every poll after a re-arm until the ring filled (5 polls at
 * each song start and each preview). 3 frames is ~1.5 ms and still fills the
 * ring 15x faster than it drains (78 ms of audio per 5 ms poll).
 */
#define S573_FRAMES_PER_POLL   3
#define S573_POLL_US           5000       /* ~5 ms, as MD+ */
#define S573_MAX_FRAME_BYTES   1441       /* MPEG-1 L3 worst case */
/* minimp3 decodes a frame only when the header of the NEXT one is in the buffer
 * too (mp3d_match_frame / the continuation check in mp3dec_decode_frame), and
 * when it cannot it wipes its whole state -- bit reservoir and synthesis
 * filter -- before scanning (memset(dec) in mp3dec_decode_frame). Handing it a
 * torn frame therefore costs the frame AND a click. So a frame is offered only
 * when a worst-case frame plus a header fits in what we hold, except at the
 * window's end where nothing more will come. */
#define S573_DECODE_MIN        (S573_MAX_FRAME_BYTES + 4)

static int                 inited      = 0;
static int                 gave_up     = 0;
static volatile uint8_t   *dio_map     = 0;
static s573_core_t         core;
static mp3dec_t            mp3d, mp3d_saved;   /* mp3d_saved: see S573_DECODE_MIN */
static uint64_t            next_due_us = 0;

/* Opt-in diagnostics. Two switches, because on a console with no SSH the
 * environment is not reachable: Main is started from /etc/inittab, so nobody
 * can export a variable for it. The switch that actually works on such a board
 * is a FILE on the SD card, which is writable by plugging the card into a
 * computer -- so S573_DEBUG_FILE below is the primary control and the env vars
 * are kept for a board you can get a shell on.
 *
 * And the output has to land somewhere retrievable for the same reason:
 * `debug=1` in MiSTer.ini only stops Main from sending stdout to /dev/null, and
 * `debug=2` writes /tmp/debug.txt, which is tmpfs -- gone on reboot and
 * unreadable without a shell. So the service keeps its OWN log on the SD card,
 * unbuffered, independent of Main's debug setting. "An empty log is not
 * evidence" has burned this project three times; this is what makes the log
 * exist at all. */
#define S573_DEBUG_FILE  "/media/fat/s573mp3.debug"
/* 2026-10-25: one file per session under logs/System573, kept until the folder
 * passes S573_LOG_KEEP_BYTES (oldest sessions go first). The old single
 * s573mp3.log was cut back to nothing whenever it passed 4 MB -- about an hour of
 * play -- so the previous day's sessions were gone by the time they were needed.
 * logs/System573/sessions.txt lists every session: number, clock (when Main has
 * one from the network; a MiSTer without an RTC board and without network has
 * none), file, and the game's CD and .sav once Main has mounted them. */
#define S573_LOG_ROOT        "/media/fat/logs"
#define S573_LOG_DIR         "/media/fat/logs/System573"
#define S573_LOG_INDEX       S573_LOG_DIR "/sessions.txt"
#define S573_LOG_OLD         "/media/fat/s573mp3.log"
#define S573_LOG_KEEP_BYTES  (2048ull << 20)   /* the whole folder: 2 GB          */
#define S573_LOG_KEEP_FILES  5000              /* and at most this many sessions  */
#define S573_LOG_SESSION_MAX (512ull << 20)    /* one session stops logging here  */

static int   opt_hb    = 0;      /* hb=1     state line per second            */
static int   opt_tone  = 0;      /* tone=1   440 Hz instead of decode          */
static int   opt_atten = 100;    /* atten=0..100  MP3 channel percent          */
static int   opt_dump  = 0;      /* dump=1   write the raw window to the SD card */
static int   opt_unsafe_ring = 0;/* ring_unsafe_ok=1  write PCM anyway           */
static int   opt_cdtrace = 0;    /* cdtrace=1  log every CD sector read          */
/* Main is ONE poll loop: this service, the CD sector service the fabric asks for,
 * and USB input all take their turn in it. A decode burst here is dead time for
 * the other two. Tier-3 #1-#3 (dropped arrows, sub-60 fps scrolling, half-speed
 * background movies) are all gameplay-only -- i.e. they appear exactly when this
 * service is decoding -- so the burst length is a suspect that has to be measured
 * and then bounded, not argued about. mp3_frames caps frames per poll (the old
 * fixed 12); mp3_budget_us additionally stops the burst once it has run that long,
 * which bounds the blocking time no matter how slow a frame decodes. */
static int   opt_frames    = S573_FRAMES_PER_POLL;  /* mp3_frames=N  frames per poll */
static int   opt_pcprof    = 0;   /* pcprof=1         pull the PC profile every second */
static int   opt_npu       = -1;  /* npu=0/1          e-Amusement network unit never / always; -1 = when needed (s573_eamuse.h) */
static int   opt_log_fsync = 1;   /* log_fsync=0      do not fsync every log line  */
static uint32_t log_us_max = 0, log_us_sum = 0, log_writes = 0;
static int   opt_budget_us = 0;   /* mp3_budget_us=N  0 = no time bound           */
/* poll-loop and decode-burst timing, per heartbeat second */
static uint32_t poll_gap_max = 0, poll_gap_sum = 0, poll_gaps = 0;
/* Who owns the worst loop gap? ours_* = time spent INSIDE s573mp3_poll (this
 * service); gap_max_ours = our time in the call that PRECEDED the worst gap; hb_*
 * = the once-a-second heartbeat/dump block alone. If the loop's worst gap is
 * much larger than ours, Main (or the kernel) is stalling between our calls --
 * and a stalled Main loop coalesces a keyboard press+release into a
 * microsecond pulse the 60 Hz game never samples (2026-09-27, dropped arrows). */
static uint32_t ours_us_max = 0, ours_us_sum = 0, ours_calls = 0, ours_last_us = 0, gap_max_ours = 0;
static uint32_t hb_us_max = 0;
static uint32_t dec_us_max = 0, dec_us_sum = 0, dec_bursts = 0, dec_frames_hb = 0;
static uint64_t poll_last_us = 0;
/* CD read activity, fed by Main's block-device read path (s573_cd_trace, hooked
 * at the SD RD dispatch in user_io_poll). ddrs2k's attract demo stalled with the
 * song loader silent for 50 s (2026-09-12); whether the game stopped ASKING for
 * sectors or stopped GETTING them is the question this answers. */
static uint32_t cd_reads_hb = 0, cd_secs_hb = 0, cd_reads_total = 0;
static uint64_t cd_last_lba = 0, cd_last_us = 0;
static int      cd_last_disk = -1, cd_last_blksz = 0;
static FILE *logf      = 0;
static uint32_t probe_sum_init = 0, probe_nz_init = 0;
static int      probe_done = 0, ring_collides = 0;
static uint32_t tone_phase = 0;

static uint64_t now_us(void);   /* defined below; the logger thread times its commits */

/* ---------------------------------------------------------------- the logger --
 * MEASURED 2026-09-28 (ddrextrm, `poll:` attribution): the worst Main-loop gap in
 * 540 of 545 seconds WAS this service's once-a-second heartbeat block -- 24 ms
 * median, 82 ms p90, 1.69 s max -- and it was the LOG, not the SPI dumps: `logf`
 * was unbuffered, so vfprintf issued the write() calls itself (dozens per line,
 * the 2 KB pcprof-hist line most of all) against a FAT SD card, BEFORE the timed
 * fflush+fsync that always reported 13-16 us because nothing was left to flush.
 * A stalled Main loop cannot service evdev, so a keyboard tap's press and
 * release reach the core microseconds apart and the 60 Hz game never sees it:
 * the dropped arrows. The log is supposed to observe the system, not perturb it,
 * so the file I/O moves to a worker thread: s573_log() formats the line and
 * queues it (microseconds, no syscalls); the thread writes, fsyncs (the log
 * still survives a power-off at the wall, with at most a few lines of lag) and
 * mirrors it to stdout. A full queue drops the line and counts it. */
#include <pthread.h>
#define LOGQ_N    256                 /* 2026-09-28b: 64 overflowed (213 lines lost) while Main loaded a song */
#define LOGQ_LINE 4096
static char            logq_buf[LOGQ_N][LOGQ_LINE];
static uint16_t        logq_len[LOGQ_N];
static unsigned        logq_head = 0, logq_tail = 0;   /* head = next write, tail = next read */
static uint32_t        logq_dropped = 0;
static pthread_mutex_t logq_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  logq_cv = PTHREAD_COND_INITIALIZER;
static pthread_t       logq_thr;
static int             logq_started = 0;
static uint64_t        log_bytes = 0;     /* written to this session's file */
static int             log_capped = 0;
static uint64_t        log_t0_us = 0;     /* session start, for the line timestamps */
static unsigned        log_session = 0;

static void *logger_main(void *arg)
{
    (void)arg;
    char line[LOGQ_LINE];
    for (;;) {
        unsigned len;
        pthread_mutex_lock(&logq_mx);
        while (logq_head == logq_tail) pthread_cond_wait(&logq_cv, &logq_mx);
        len = logq_len[logq_tail % LOGQ_N];
        memcpy(line, logq_buf[logq_tail % LOGQ_N], len);
        logq_tail++;
        pthread_mutex_unlock(&logq_mx);

        if (logf && log_bytes >= S573_LOG_SESSION_MAX) {
            /* this session is over its cap: say so once, then drop lines */
            if (!log_capped) {
                const char *m = "s573mp3: log: this session reached its size cap -- nothing more is logged\n";
                fwrite(m, 1, strlen(m), logf); fflush(logf); fsync(fileno(logf));
                log_capped = 1;
            }
            continue;
        }
        if (logf) {
            uint64_t lt0 = now_us();
            int more;
            log_bytes += len;
            fwrite(line, 1, len, logf);
            fflush(logf);
            /* fsync when the queue has drained, not per line: a burst of lines costs
             * one card commit instead of one per line (the per-line commits are what
             * overflowed the 64-entry queue on 09-28b). Power-off still loses at
             * most the lines of one burst. */
            pthread_mutex_lock(&logq_mx); more = (logq_head != logq_tail); pthread_mutex_unlock(&logq_mx);
            if (opt_log_fsync && !more) fsync(fileno(logf));
            {
                uint32_t lus = (uint32_t)(now_us() - lt0);
                if (lus > log_us_max) log_us_max = lus;   /* thread time, informational */
                log_us_sum += lus;
                log_writes++;
            }
        }
    }
    return 0;
}

static void s573_log(const char *fmt, ...)
{
    va_list ap;
    char line[LOGQ_LINE];
    int n;
    va_start(ap, fmt);
    {
        /* every line starts with the seconds since the session started, so a
         * report ("about four minutes into the credit") can be found in the log */
        uint64_t t = log_t0_us ? now_us() - log_t0_us : 0;
        int pre = snprintf(line, sizeof line, "[%6u.%01u] ", (unsigned)(t / 1000000u),
                           (unsigned)((t / 100000u) % 10u));
        n = vsnprintf(line + pre, sizeof line - pre, fmt, ap);
        if (n >= 0) n += pre;
    }
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    if (!logq_started) {                  /* before the thread exists: direct, as before */
        if (logf) { fwrite(line, 1, n, logf); fflush(logf); }
        return;                           /* no sink: diagnostics are off, say nothing */
    }
    pthread_mutex_lock(&logq_mx);
    if (logq_head - logq_tail >= LOGQ_N) {
        logq_dropped++;
    } else {
        memcpy(logq_buf[logq_head % LOGQ_N], line, n);
        logq_len[logq_head % LOGQ_N] = (uint16_t)n;
        logq_head++;
        pthread_cond_signal(&logq_cv);
    }
    pthread_mutex_unlock(&logq_mx);
}

/* for the card reader service (s573wio.cpp), which shares this session's log */
void s573_logf(const char *fmt, ...)
{
    char line[LOGQ_LINE];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    s573_log("%s", line);
}

static void logger_start(void)
{
    pthread_attr_t attr;
    cpu_set_t set;
    if (logq_started) return;
    /* Core #0, NOT Main's. Main pins itself to core #1 (main.cpp) and a thread
     * inherits its creator's affinity, so this thread -- woken by every queued
     * line, and running the FAT write + fsync path -- was competing with the
     * poll loop for the one core Main has. Upstream's own worker does exactly
     * this (offload.cpp: "Set affinity to core #0 since main runs on core #1"). */
    pthread_attr_init(&attr);
    CPU_ZERO(&set);
    CPU_SET(0, &set);
    pthread_attr_setaffinity_np(&attr, sizeof(set), &set);
    if (pthread_create(&logq_thr, &attr, logger_main, NULL) == 0) {
        pthread_detach(logq_thr);
        logq_started = 1;
    }
    pthread_attr_destroy(&attr);
}

/* ---- per-session log files (see S573_LOG_DIR, s573_logdir.c) ---- */
/* Main sets the clock from the network (NTP) when it has one. Before 2024 = none. */
static int log_clock(char *buf, size_t n, const char *fmt)
{
    time_t t = time(NULL);
    struct tm tm;
    if (t < 1704067200 || !localtime_r(&t, &tm)) { snprintf(buf, n, "no clock"); return 0; }
    strftime(buf, n, fmt, &tm);
    return 1;
}

static void log_index(const char *fmt, ...)
{
    FILE *f = fopen(S573_LOG_INDEX, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fflush(f); fsync(fileno(f)); fclose(f);
}

/* Open the sink BEFORE anything that can fail. A new file per session, so a later
 * core load cannot erase a 573 run's evidence. */
static void s573_open_log(void)
{
    char clk[40], path[256], name[96];
    if (logf) return;
    mkdir(S573_LOG_ROOT, 0777);
    mkdir(S573_LOG_DIR, 0777);
    {   /* the old single log moves in once, so nothing in it is lost */
        struct stat st;
        char old[256];
        snprintf(old, sizeof old, "%s/s573mp3-before-sessions.log", S573_LOG_DIR);
        if (!stat(S573_LOG_OLD, &st) && stat(old, &st)) rename(S573_LOG_OLD, old);
    }
    log_session = s573_logdir_prune(S573_LOG_DIR, S573_LOG_KEEP_BYTES, S573_LOG_KEEP_FILES) + 1;
    s573_logdir_name(name, sizeof name, log_session, (int64_t)time(NULL));
    snprintf(path, sizeof path, "%s/%s", S573_LOG_DIR, name);
    logf = fopen(path, "w");
    if (logf) {
        /* fully buffered: the logger thread hands it whole lines and flushes each */
        setvbuf(logf, NULL, _IOFBF, 8192);
        log_t0_us = now_us();
        log_clock(clk, sizeof clk, "%Y-%m-%d %H:%M:%S");
        fprintf(logf, "===== s573mp3 session %u start (clock: %s) =====\n", log_session, clk);
        fflush(logf); fsync(fileno(logf));
        log_index("session %05u  %-19s  %s\n", log_session, clk, name);
    }
    logger_start();
}

/* Once per session, when Main has mounted them: which game this session is. */
static void log_note_game(void)
{
    static int cd_done = 0, sav_done = 0;
    if (!logf) return;
    if (!cd_done) {
        const char *cd = GetIdx_S(1);
        if (cd && *cd) {
            s573_log("s573mp3: game: CD %s\n", cd);
            log_index("session %05u  game CD   %s\n", log_session, cd);
            cd_done = 1;
        }
    }
    /* The save is noted only once the CD is: Main keeps the index-4 path of the
       PREVIOUS core load until the launcher mounts the new .sav, so at session
       start it named the last game's save (2026-11-05 logs). Launchers mount the
       .sav before the CD (docs/2026-09-29-sav-mount-order.md), so by the time the
       CD is mounted index 4 is this game's. A title with no CD (flash only)
       gets it after 10 s. */
    if (!sav_done && (cd_done || now_us() - log_t0_us > 10000000)) {   /* flash-only titles: no CD */
        const char *sv = GetIdx_S(4);
        if (sv && *sv) {
            s573_log("s573mp3: game: save %s\n", sv);
            log_index("session %05u  game save %s\n", log_session, sv);
            sav_done = 1;
        }
    }
}

/* key=value lines, '#' comments. Absent file = diagnostics off. */
static int s573_read_debug_file(void)
{
    char line[128];
    FILE *f = fopen(S573_DEBUG_FILE, "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        int v;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || !*p) continue;
        if      (sscanf(p, "hb=%d", &v)    == 1) opt_hb   = (v != 0);
        else if (sscanf(p, "tone=%d", &v)  == 1) opt_tone = (v != 0);
        else if (sscanf(p, "atten=%d", &v) == 1) { if (v >= 0 && v <= 100) opt_atten = v; }
        else if (sscanf(p, "dump=%d", &v)  == 1) opt_dump = (v != 0);
        else if (sscanf(p, "ring_unsafe_ok=%d", &v) == 1) opt_unsafe_ring = (v != 0);
        else if (sscanf(p, "cdtrace=%d", &v) == 1) opt_cdtrace = (v != 0);
        else if (sscanf(p, "mp3_frames=%d", &v) == 1) { if (v >= 1 && v <= 64) opt_frames = v; }
        else if (sscanf(p, "mp3_budget_us=%d", &v) == 1) { if (v >= 0 && v <= 50000) opt_budget_us = v; }
        else if (sscanf(p, "log_fsync=%d", &v) == 1) opt_log_fsync = (v != 0);
        else if (sscanf(p, "pcprof=%d", &v) == 1) opt_pcprof = (v != 0);
        else if (sscanf(p, "npu=%d", &v) == 1) opt_npu = (v != 0);
    }
    fclose(f);
    return 1;
}

/* one-shot warnings */
static int warned_hz = 0, warned_mono = 0, warned_odd = 0;
static uint8_t last_rst_seen = 0;

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000);
}

/* ---------------------------------------------------------------- the gate --
 * See defect 1 above. Accept EITHER name: "System573" is what the .mgl
 * <setname> yields and is 573-specific; "Konami_System_573" keeps working if
 * the CONF_STR is ever renamed away from "PSX". */
static int is_573(void)
{
    const char *n  = user_io_get_core_name();
    const char *on = user_io_get_core_name(1);
    int hit = 0;

    if (n  && (!strncasecmp(n,  "System573", 9) ||
               !strncasecmp(n,  "Konami_System_573", 17))) hit = 1;
    if (on && (!strncasecmp(on, "System573", 9) ||
               !strncasecmp(on, "Konami_System_573", 17))) hit = 1;

    return hit;
}

/* ------------------------------------------------------------- SPI mailbox -- */
static void ptrs_exchange(s573_ptrs_t *p)
{
    /* Same-word response semantics: the word returned by the call that sends X
     * is the fabric's answer TO X (rtl/s573_hps_ext.v header). */
    uint16_t w0 = spi_uio_cmd_cont(CMD_573_PTRS);
    uint16_t w1 = spi_w(core.pcm_wr);              /* down: our ring writer     */
    uint16_t w2 = spi_w(s573_core_cons_word(&core));/* down: consumption credit */
    uint16_t w3 = spi_w(core.rst_ack);             /* down: reset-epoch ack     */
    DisableIO();

    p->fab_pcm_rd = w0;
    p->fab_pos_lo = w1;
    p->cfg_epoch  = w2;      /* the AUTHORITATIVE 16-bit epoch -- see defect 2 */
    p->rst_epoch  = (uint8_t)(w3 & 0xFF);
}

static void mp3cfg_exchange(s573_cfg_t *f)
{
    uint16_t w[12];
    int i;
    w[0] = spi_uio_cmd_cont(CMD_573_MP3CFG);
    for (i = 1; i <= 11; i++) w[i] = spi_w(0);
    DisableIO();

    memset(f, 0, sizeof(*f));
    f->epoch8    = (uint16_t)(w[0] & 0xFF);
    f->mp3_start = (uint32_t)w[1] | ((uint32_t)(w[2] & 0x01FF) << 16);
    f->mp3_end   = (uint32_t)w[3] | ((uint32_t)(w[4] & 0x01FF) << 16);
    f->key1      = w[5];
    f->key2      = w[6];
    f->key3      = w[7];
    f->flags     = w[8];
    f->gain_ll   = (uint32_t)w[9]  | ((uint32_t)(w[11] & 0x000F) << 16);
    f->gain_rr   = (uint32_t)w[10] | ((uint32_t)((w[11] >> 4) & 0x000F) << 16);
    f->gain_seen = (uint8_t)((w[11] >> 8) & 1);
}

extern int s573_resolve_ddrsbm(void);       /* s573resolve.cpp: the title's MP3 scheme */

static void ctrl_exchange(void)
{
    uint16_t base = spi_uio_cmd_cont(CMD_573_CTRL);

    /* word0 up carries the fabric's CURRENT cumulative baselines. If we have not
     * primed, adopt them and echo them straight back: the delta is then exactly
     * zero and no frame pulses are fabricated. Needed because the fabric's own
     * `rebaseline` covers its reset, not a bare Main restart. */
    if (!core.ctrl_primed) s573_core_adopt_ctrl_baseline(&core, base);

    spi_w(s573_core_ctrl_word1(&core));   /* down: {sync, idle} CUMULATIVE */
    /* down: bit1 = drain enable; bit0 = the title's MP3 descramble scheme
     * (s573resolve.cpp: from the launcher's title, ksys573.cpp set_ddrsbm_fpga).
     * Sent on EVERY exchange: a core reset clears it in the fabric, and the
     * poll's closing exchange (and the one right after a reset) puts it back. */
    spi_w((uint16_t)(core.ctrl_flags | (s573_resolve_ddrsbm() ? S573_CTRL_DDRSBM : 0)));
    DisableIO();
}

static uint16_t last_stage_dbg = 0, last_stage_dbg2 = 0, last_stage_dbg3 = 0;
/* Frame-time profile (STATUS words 17..23, rtl/s573_prof.v). Free-running
 * cumulative 16-bit fabric counters; what means anything is the DIFF between two
 * heartbeats, so keep the previous set. Tier-3 #1-#3: ddrextrm's loop halves while
 * a background movie plays and PSX Turbo (RAM waits) changed nothing on silicon,
 * so the question is whether the missing time is ours (573 bus waits, CD fetch)
 * or the PSX core's. prof[4] (watchdog kicks) is the loop-rate meter: every title
 * strobes 0x1f5c0000 once per main loop. */
static uint16_t prof[7], prof_prev[7];
/* The PSX half (STATUS words 24..29, rtl/s573_prof_gpu.v): rendered frames (GP1(05)
 * buffer flips), VBLANK irqs as the ~60/s reference, and the cycles a second spends
 * with the CPU paused for DMA, the CPU stalled on memory, the GPU drawing, and the
 * MDEC decoding. Run B showed the 573-side counters at ~0%, so the frame time is
 * being lost in here. */
static uint16_t profg[7], profg_prev[7];
/* words31..33: k573dio (0 on older RTL). 31 = posted-write FIFO {ovf sticky,
 * half-full sticky, wf_cnt[10:0], 000}; 32/33 = the DRAM WRITE pointer lo/hi,
 * the loader watermark (s573_core_loaded_limit). */
static uint16_t dio[3];
/* words34..36: the flip-interval histogram (rtl/s573_prof_gpu.v, 0 on older RTL).
 * Six 8-bit cumulative counts of buffer flips by how many vblanks passed since the
 * previous flip: word34 = {1, 0}, word35 = {3, 2}, word36 = {5 or more, 4}. */
static uint16_t fliph[3], fliph_prev[3];
static int      fliph_have_prev = 0;
static int      prof_have_prev = 0, profg_have_prev = 0;
/* zs01 packet-engine observability (STATUS words 6/7/8; rtl/zs01.v dbg). The engine
 * is multi-cycle and the real host neither clock-stretches nor waits, so 'did the
 * game clock the response before we finished' is a question only the board answers. */
static uint16_t last_sec_dbg = 0, last_sec_dbg2 = 0, last_sec_dbg3 = 0;
static uint16_t last_sec_dbg4 = 0, last_sec_size = 0;
static uint16_t last_sec_rd0 = 0, last_sec_rd1 = 0, last_sec_rd2 = 0;
static uint16_t last_sec_em0 = 0, last_sec_em1 = 0;
static uint16_t last_sec_cnt = 0;   /* word16: {0x1f400004 reads, latch writes} in the window */
#ifndef CMD_573_SECTRACE
#define CMD_573_SECTRACE 0x6D
#endif
#ifndef CMD_573_STAGETRACE
#define CMD_573_STAGETRACE 0x6C
#endif
#ifndef CMD_573_PCPROF
#define CMD_573_PCPROF 0x6E
#endif
/* gn845pwbb line-event trace: the first 128 changes of the stage-0 DO/CLK lines
 * after reset, each {dt[13:0] in 64-clk ticks, ck, do}. Dumped once, when the
 * count has stopped moving -- i.e. after the game's handshake (or the whole
 * boot) is over -- so a failed STAGE PCB INITIALIZE shows the exact waveform
 * the game put on the wire and what the multiplexor made of it. */
static uint16_t trace_dumped = 0;
static uint16_t sectrace_dumped = 0;

/* DIO event recorder (CMD_573_DIOTRACE, rtl/s573_dio_trace.v; built in only with
 * S573_DIO_TRACE). 64-bit entries in a 256-deep ring: {t_us[31:0], off[7:0],
 * kind[3:0], state[3:0], data[15:0]}. Each poll (at most every 20 ms) prints what
 * was recorded since the last one, oldest first. A build without the recorder
 * reads a count of 0 for ever and prints nothing. 0x64: 0x65 (the code on the
 * mp3-board branch, 2026-12-09) is CMD_573_NPU here. */
#ifndef CMD_573_DIOTRACE
#define CMD_573_DIOTRACE 0x64
#endif
static uint16_t dtr_seen = 0;           /* entries printed (same 16-bit wrap as the fabric's count) */
static int      dtr_reset = 1;          /* the fabric's count and clock restarted (core reset) */
static uint32_t dtr_last_t = 0;
static uint64_t dtr_t_hi = 0;
static void diotrace_poll(void)
{
    static const char *kind_name[16] = { "W", "R", "SYNC", "REL", "STRM+", "STRM-", "END", "AUD",
                                         "?8", "?9", "?a", "?b", "?c", "?d", "?e", "?f" };
    static uint64_t next = 0;
    uint16_t cnt, n, base, w[34];
    int i, chunks = 0;
    uint64_t now = now_us();
    if (now < next) return;
    next = now + 20000ull;

    cnt = spi_uio_cmd_cont(CMD_573_DIOTRACE);
    DisableIO();
    if (dtr_reset) {
        dtr_reset = 0; dtr_last_t = 0; dtr_t_hi = 0;
        dtr_seen = cnt > 256 ? (uint16_t)(cnt - 256) : 0;
        if (cnt) s573_log("s573mp3: diotrace: recorder present, %u entries since reset "
                          "(t = ms since the core reset; state = B/Mame model, Held counter, "
                          "Streaming, Ended)\n", cnt);
    }
    n = (uint16_t)(cnt - dtr_seen);
    if (!n) return;
    if (n > 256 && cnt <= 256) {
        /* the count went BACK: the fabric was reset without a core-reset ack we saw */
        s573_log("s573mp3: diotrace: recorder restarted (count %u < %u printed)\n", cnt, dtr_seen);
        dtr_seen = 0; dtr_last_t = 0; dtr_t_hi = 0;
        n = cnt;
    }
    if (n > 256) {
        s573_log("s573mp3: diotrace: %u entries lost (the 256-entry ring wrapped between polls)\n",
                 (unsigned)(n - 256));
        dtr_seen = (uint16_t)(cnt - 256);
    }
    while (dtr_seen != cnt && chunks++ < 32) {
        base = (uint16_t)(dtr_seen & 0xff);
        w[0] = spi_uio_cmd_cont(CMD_573_DIOTRACE);
        w[1] = spi_w(base);
        for (i = 2; i < 34; i++) w[i] = spi_w(0);
        DisableIO();
        if (w[1] != base) {
            s573_log("s573mp3: diotrace: base echo %u != %u -- protocol out of step\n", w[1], base);
            return;
        }
        for (i = 0; i < 8 && dtr_seen != cnt; i++) {
            const uint16_t *e = &w[2 + 4 * i];
            uint32_t t32  = (uint32_t)e[2] | ((uint32_t)e[3] << 16);
            unsigned off  = e[1] >> 8, kind = (e[1] >> 4) & 0xf, st = e[1] & 0xf;
            uint64_t t;
            if (t32 < dtr_last_t) dtr_t_hi += 1ull << 32;
            dtr_last_t = t32;
            t = dtr_t_hi | t32;
            if (kind <= 1)
                s573_log("s573mp3: diotrace %11.3f ms %-5s %02x=%04x [%c%c%c%c]\n", t / 1000.0,
                         kind_name[kind], off, e[0],
                         (st & 8) ? 'B' : 'M', (st & 4) ? 'H' : '-', (st & 2) ? 'S' : '-', (st & 1) ? 'E' : '-');
            else
                s573_log("s573mp3: diotrace %11.3f ms %-5s %s=%u [%c%c%c%c]\n", t / 1000.0,
                         kind_name[kind], kind == 2 ? "frames" : (kind == 3 || kind == 6 || kind == 7) ? "counter" : "ctrl", e[0],
                         (st & 8) ? 'B' : 'M', (st & 4) ? 'H' : '-', (st & 2) ? 'S' : '-', (st & 1) ? 'E' : '-');
            dtr_seen++;
        }
    }
}
static void stagetrace_dump(void)
{
    /* Incremental: once a second, print every entry recorded since the last
     * dump. The fabric keeps recording until its 128-entry buffer is full, so
     * a handshake that happens 30 s into the boot is still captured -- the
     * earlier one-shot "dump when still" fired on the idle boot event alone. */
    static uint64_t next = 0;
    uint16_t cnt, base, w[10];
    int i;
    uint64_t t = now_us();
    if (t < next) return;
    next = t + 1000000ull;
    cnt = spi_uio_cmd_cont(CMD_573_STAGETRACE);
    DisableIO();
    cnt &= 0xff;
    if (cnt <= trace_dumped) return;
    if (trace_dumped == 0)
        s573_log("s573mp3: stage trace: (dt = 64-clk ticks since previous event; ck/do = the k573dio lamp bits 13/12 = the logical CLK/DO levels)\n");
    for (base = trace_dumped & ~7; base < cnt; base += 8) {
        w[0] = spi_uio_cmd_cont(CMD_573_STAGETRACE);
        w[1] = spi_w(base);
        for (i = 2; i <= 9; i++) w[i] = spi_w(0);
        DisableIO();
        for (i = 0; i < 8 && base + i < cnt; i++)
            if (base + i >= trace_dumped)
                s573_log("s573mp3: stage trace[%3u]: dt=%5u ck=%u do=%u\n", base + i,
                         (w[2 + i] >> 2) & 0x3fff, (w[2 + i] >> 1) & 1, w[2 + i] & 1);
    }
    trace_dumped = cnt;
    if (cnt >= 128) s573_log("s573mp3: stage trace: buffer full (128 events)\n");
}
/* Cassette stimulus recorder (CMD_573_SECTRACE). Every cassette latch write and
 * every read of the misc word, in order, with the fabric's view at each -- i.e. the
 * STIMULUS, not one captured value. 256 entries, ARMED (and RE-armed) by the RST
 * rising edge that starts a response-to-reset, with a first-SCL-edge fallback, then
 * frozen when full -- so the window is the detector probe and not the boot-time
 * DS2401 bit-banging that swallowed the first 128-entry attempt. Word 0 bit 9 says
 * the window ever opened; if it is 0, neither RST nor SCL ever moved with the
 * cassette selected and the game never clocked the chip at all.
 *
 * The R entries carry the bit s573_io handed the CPU, so the value PSX.EXE
 * assembled is RECONSTRUCTED here from the trace rather than captured by a
 * register whose window length had to be guessed in advance (which is how three
 * bitstreams were wasted). */
static void sectrace_dump(void)
{
    static uint64_t next = 0;
    static uint64_t asm_bits = 0;       /* running MSB-first assembly of the R entries */
    static unsigned asm_reads = 0;
    uint16_t raw, cnt, base, w[10];
    unsigned armed;
    int i;
    uint64_t t = now_us();
    if (t < next) return;
    next = t + 1000000ull;
    raw = spi_uio_cmd_cont(CMD_573_SECTRACE);
    DisableIO();
    armed = (raw >> 9) & 1;
    cnt   = raw & 0x1ff;
    /* Say the window never opened, ONCE, after the boot has had time to run. A
     * silent zero-entry trace is exactly what the last three attempts produced and
     * it must not look like "no data" again. */
    if (!armed) {
        static unsigned quiet = 0;
        if (++quiet == 30)
            s573_log("s573mp3: cassette trace: NOT ARMED after 30 s -- neither RST nor SCL has "
                     "moved with the cassette selected, so the game has not clocked the chip\n");
    }
    /* The window RE-ARMS on the RST edge that starts a response-to-reset, so the
     * count can go BACKWARDS. Without this the incremental dump would sit behind a
     * stale high-water mark and print nothing at all for the real probe -- the same
     * silent-no-data failure, moved into the service. */
    if (cnt < sectrace_dumped) {
        s573_log("s573mp3: cassette trace: window RE-ARMED (%u -> %u entries) -- restarting the dump\n",
                 sectrace_dumped, cnt);
        sectrace_dumped = 0;
        asm_bits = 0;
        asm_reads = 0;
    }
    if (cnt <= sectrace_dumped) return;
    if (sectrace_dumped == 0)
        s573_log("s573mp3: cassette trace: ARMED=%u | evt W=latch write R=misc read | rst cs scl sda = "
                 "latch lines | ds=latch D4 (1-Wire) | dir=control bit6 | io0=what the chip drives | "
                 "cpu=bit2 handed to the CPU | "
                 "st=zs01 state (0 stop 1 rtr 2 cmd 3 proc 4 read) | dt=32-clk ticks since the "
                 "previous event (15=saturated, i.e. >~14 us)\n", armed);
    for (base = sectrace_dumped & ~7; base < cnt; base += 8) {
        w[0] = spi_uio_cmd_cont(CMD_573_SECTRACE);
        w[1] = spi_w(base);
        for (i = 2; i <= 9; i++) w[i] = spi_w(0);
        DisableIO();
        for (i = 0; i < 8 && base + i < cnt; i++) {
            uint16_t e = w[2 + i];
            if (base + i < sectrace_dumped) continue;
            s573_log("s573mp3:   [%3u] %c rst=%u cs=%u scl=%u sda=%u ds=%u dir=%u io0=%u cpu=%u st=%u dt=%u\n",
                     base + i, ((e >> 15) & 1) ? 'R' : 'W',
                     (e >> 14) & 1, (e >> 13) & 1, (e >> 12) & 1, (e >> 11) & 1,
                     (e >> 10) & 1, (e >> 9) & 1, (e >> 8) & 1, (e >> 7) & 1,
                     (e >> 4) & 7, e & 15);
            if ((e >> 15) & 1) {        /* a CPU read: this is a bit of the id */
                /* FIRST 32 reads only. The game keeps polling this word for coins
                 * long after the probe, so a "last 32" window would be idle noise --
                 * the same mistake, one layer up. */
                if (asm_reads < 32) asm_bits = (asm_bits << 1) | ((e >> 7) & 1);
                asm_reads++;
            }
        }
    }
    sectrace_dumped = cnt;
    if (asm_reads)
        s573_log("s573mp3: cassette trace: %u CPU reads in the window; the FIRST 32 assemble "
                 "0x%08lx (ZS01 id = 0x5a530001)%s\n",
                 asm_reads, (unsigned long)(asm_bits & 0xfffffffful),
                 (asm_reads < 32) ? "  <== fewer than 32 reads so far" :
                 ((asm_bits & 0xfffffffful) == 0x5a530001ul) ? "  <== the CPU GOT THE ID" : "");
    if (cnt >= 256) s573_log("s573mp3: cassette trace: buffer full (256 events)\n");
}
/* PC-sampling profile (CMD_573_PCPROF, rtl/s573_prof_pc.v, psx_patches 0031).
 * The fabric samples the R3000 fetch PC every 1024 clk1x (33,075/s) into 512
 * cumulative 16-bit bins of 2 KB over the first MB of RAM -- the game executable
 * loads at 0x80010000 -- plus three class counters (RAM above 1 MB, BIOS, other).
 * Once a second this pulls all 512 bins in 32 transactions, diffs them against the
 * previous dump, and prints (a) the split and the top bins as percentages of the
 * second, for reading in the log, and (b) the whole histogram as 512 hex words for
 * tools/pcprof_map.py to lay over the disassembly. Cumulative counters, so a
 * retried or skipped dump cannot double-count; the first dump only primes. */
static uint16_t pcprof_prev[512];
static uint16_t pcprof_prev_cls[4];      /* samples, ram_hi, bios, other */
static int      pcprof_have = 0;
static void pcprof_dump(void)
{
    static uint64_t next = 0;
    uint16_t cur[512], cls[4], w0, w1;
    unsigned d[512], dc[4], total, i, base, k;
    unsigned top[8], ntop = 0;
    uint64_t t = now_us();
    if (t < next) return;
    next = t + 1000000ull;

    for (base = 0; base < 512; base += 16) {
        w0 = spi_uio_cmd_cont(CMD_573_PCPROF);       /* word0: cnt_samples + class snapshot */
        w1 = spi_w((uint16_t)base);                  /* word1: base, echoed */
        for (i = 0; i < 16; i++) cur[base + i] = spi_w(0);
        if (base == 0) {
            cls[0] = w0;
            cls[1] = spi_w(0);                       /* word18: ram_hi (snapshot) */
            cls[2] = spi_w(0);                       /* word19: bios            */
            cls[3] = spi_w(0);                       /* word20: other           */
        }
        DisableIO();
        if (w1 != base) {
            s573_log("s573mp3: pcprof: base echo %u != %u -- protocol out of step, dump dropped\n",
                     w1, base);
            return;
        }
    }
    /* An older bitstream leaves word0 at whatever the snapshot bank held: the
     * profiler is present only if the sample counter is MOVING. */
    if (!pcprof_have) {
        for (i = 0; i < 512; i++) pcprof_prev[i] = cur[i];
        for (i = 0; i < 4; i++) pcprof_prev_cls[i] = cls[i];
        pcprof_have = 1;
        return;
    }
    for (i = 0; i < 4; i++) { dc[i] = (uint16_t)(cls[i] - pcprof_prev_cls[i]); pcprof_prev_cls[i] = cls[i]; }
    total = 0;
    for (i = 0; i < 512; i++) {
        d[i] = (uint16_t)(cur[i] - pcprof_prev[i]);
        pcprof_prev[i] = cur[i];
        total += d[i];
    }
    if (dc[0] == 0) return;                          /* no samples: RTL without the profiler */

    /* top 8 bins by samples (dc[0] is the denominator: every sample lands somewhere) */
    for (k = 0; k < 8; k++) {
        unsigned best = 0, bi = 512;
        for (i = 0; i < 512; i++) {
            unsigned j, seen = 0;
            for (j = 0; j < ntop; j++) if (top[j] == i) seen = 1;
            if (!seen && d[i] > best) { best = d[i]; bi = i; }
        }
        if (bi == 512 || best == 0) break;
        top[ntop++] = bi;
    }
    {
        char line[512];
        int n = snprintf(line, sizeof line,
                         "s573mp3: pcprof: samples=%u/s | ram<1M=%.1f%% ram>1M=%.1f%% bios=%.1f%% other=%.1f%% | top",
                         dc[0], 100.0 * total / dc[0], 100.0 * dc[1] / dc[0],
                         100.0 * dc[2] / dc[0], 100.0 * dc[3] / dc[0]);
        for (k = 0; k < ntop && n < (int)sizeof line - 32; k++)
            n += snprintf(line + n, sizeof line - n, " %08x:%.1f%%", 0x80000000u + top[k] * 0x800u, 100.0 * d[top[k]] / dc[0]);
        s573_log("%s\n", line);
    }
    {
        /* the whole histogram, 512 x 4 hex digits, for tools/pcprof_map.py */
        char line[32 + 512 * 4 + 8];
        int n = snprintf(line, sizeof line, "s573mp3: pcprof-hist:");
        for (i = 0; i < 512; i++) n += snprintf(line + n, sizeof line - n, "%04x", d[i] & 0xffff);
        s573_log("%s\n", line);
    }
}

/* Does this bitstream report the DIO write pointer (STATUS words 32/33)? An
 * older one returns 0 there; a real pointer is never 0 once the game has
 * written anything, and the loader gate is off until it is seen non-zero. */
static int dio_ptr_seen = 0;
static int dio_ptr_reported(void)
{
    if (dio[1] | (dio[2] & 0x1ff)) dio_ptr_seen = 1;
    return dio_ptr_seen;
}

static void status_exchange(uint16_t *flags, uint16_t *underrun, uint16_t *buflvl)
{
    *flags    = spi_uio_cmd_cont(CMD_573_STATUS);
    *underrun = spi_w(0);
    *buflvl   = spi_w(0);
    last_stage_dbg  = spi_w(0);   /* word3: gn845pwbb {en, id_seen, st0, sh0[12:0]} (0 on older RTL) */
    last_stage_dbg2 = spi_w(0);   /* word4: {edges0[7:0], bit0[4:0], ck0, do0, st1} */
    last_stage_dbg3 = spi_w(0);   /* word5: last mask value that was not 0xffff (sticky) */
    last_sec_dbg    = spi_w(0);   /* word6: {last_cmd[7:0], pkts[7:0]} (0 on older RTL) */
    last_sec_dbg2   = spi_w(0);   /* word7: {status[7:0], addr[7:0]} */
    last_sec_dbg3   = spi_w(0);   /* word8: {resp_bytes[7:0], cs_seen, loaded, crc_ok, overrun, -, state[2:0]} */
    last_sec_dbg4   = spi_w(0);   /* word9: {type[1:0], starts[5:0], rtr[7:0]} */
    last_sec_size   = spi_w(0);   /* word10: {1, cart_type[1:0], eep_max[12:0]} */
    last_sec_rd0    = spi_w(0);   /* word11: captured SDA bits [15:0]  */
    last_sec_rd1    = spi_w(0);   /* word12: captured SDA bits [31:16] */
    last_sec_rd2    = spi_w(0);   /* word13: {rtr_edges[7:0], reads-in-RTR[7:0]} */
    last_sec_em0    = spi_w(0);   /* word14: bits we drove [15:0]  */
    last_sec_em1    = spi_w(0);   /* word15: bits we drove [31:16] */
    last_sec_cnt    = spi_w(0);   /* word16: {0x1f400004 reads[7:0], cassette latch writes[7:0]} */
    for (int i = 0; i < 7; i++)
        prof[i]     = spi_w(0);   /* words17..23: the 573-side profile (0 on older RTL) */
    for (int i = 0; i < 7; i++)
        profg[i]    = spi_w(0);   /* words24..30: the PSX-side profile (0 on older RTL) */
    for (int i = 0; i < 3; i++)
        dio[i]      = spi_w(0);   /* words31..33: k573dio FIFO state + DRAM write pointer (0 on older RTL) */
    for (int i = 0; i < 3; i++)
        fliph[i]    = spi_w(0);   /* words34..36: flip-interval histogram (0 on older RTL) */
    DisableIO();
}


/* ---------------------------------------------------------- ring placement --
 * transport-design must-fix #2 is STILL OPEN: rtl/s573_pcm_ring.v calls
 * RING_OFF_BEAT "PROVISIONAL" and nobody has confirmed 0x33F10000 is clear of
 * the game's actual top-of-window sample-RAM usage. Getting that wrong means
 * writing 256 KiB of PCM over live game data -- silent corruption that would
 * present as a crash or a failed POST, i.e. as anything but itself.
 *
 * The design said to zero the ring at init. That is the single most destructive
 * thing this service can do while #2 is open, and it is NOT NEEDED: the fabric
 * reads only beats we advertise through hps_wr_ptr, which starts equal to
 * fab_rd_ptr, so nothing is read until we write. So instead of zeroing, PROBE:
 * checksum the region at init and again on the first config adoption, before we
 * have written a single byte. If it changed in between, the game owns that
 * memory and we must not touch it.
 *
 * Encouraging but not proof, so worth measuring rather than assuming: the MP3
 * windows observed on silicon top out at 0x00BE271A (11.9 MB) against a ring at
 * 31.1 MB -- 19.2 MB of headroom. Those are the MP3 windows only, not the
 * game's whole sample-RAM footprint. */
static void ring_probe(const char *when, uint32_t *sum_out, uint32_t *nz_out)
{
    const volatile uint32_t *w = (const volatile uint32_t *)(dio_map + S573_PCM_RING_OFF);
    uint32_t i, n = S573_PCM_BYTES / 4, sum = 2166136261u, nz = 0;
    for (i = 0; i < n; i++) {
        uint32_t v = w[i];
        if (v) nz++;
        sum = (sum ^ v) * 16777619u;
    }
    *sum_out = sum; *nz_out = nz;
    s573_log("s573mp3: ring probe (%s) at 0x%08x: sum=%08x nonzero_words=%u/%u\n",
             when, S573_PCM_PHYS, sum, nz, n);
}

static void ring_probe_verdict(void)
{
    uint32_t sum, nz;
    if (probe_done) return;
    probe_done = 1;
    ring_probe("first song, before we write", &sum, &nz);
    if (sum != probe_sum_init || nz != probe_nz_init) {
        ring_collides = 1;
        s573_log("s573mp3: *** RING COLLISION: 0x%08x changed while we wrote "
                 "NOTHING (init sum=%08x nz=%u, now sum=%08x nz=%u). The game "
                 "owns this memory -- transport-design must-fix #2 is VIOLATED. "
                 "PCM writes are DISABLED so the game is not corrupted. Move "
                 "RING_OFF_BEAT in rtl/s573_pcm_ring.v, or set "
                 "ring_unsafe_ok=1 to override. ***\n",
                 S573_PCM_PHYS, probe_sum_init, probe_nz_init, sum, nz);
    } else {
        s573_log("s573mp3: ring placement looks CLEAR (unchanged across boot and "
                 "the first song) -- must-fix #2 has an answer for this title\n");
    }
}

/* The decisive, build-free visibility check (transport-design plan step 7), run
 * from inside the service because this console has no shell to run
 * tools/mister_vram_dump.sh from. Dumps the RAW, still-scrambled window as the
 * HPS sees it; comparing it byte-for-byte against the scrambled MP3 in the disc
 * image proves the write path, the address contract AND word alignment in one
 * shot, and needs no keys. Alignment matters most: the key schedule is per-word
 * stateful with no resync point, so one skipped or duplicated word yields
 * plausible-but-wrong audio while 0xa8/0xca/0xcc all read GREEN. */
static void dump_window(const s573_cfg_t *f)
{
    static int dumped = 0;
    uint32_t len;
    FILE *g;
    if (dumped || !opt_dump) return;
    if (f->mp3_end <= f->mp3_start) return;
    dumped = 1;

    len = f->mp3_end - f->mp3_start;
    if (len > 65536u) len = 65536u;
    if ((uint64_t)f->mp3_start + len > S573_DIO_SIZE) {
        s573_log("s573mp3: dump SKIPPED -- window 0x%08x+%u runs past the "
                 "32 MiB window\n", f->mp3_start, len);
        return;
    }

    g = fopen("/media/fat/s573mp3_dump.bin", "wb");
    if (!g) { s573_log("s573mp3: dump FAILED to open the output file\n"); return; }
    fwrite((const void *)(dio_map + f->mp3_start), 1, len, g);
    fclose(g);

    g = fopen("/media/fat/s573mp3_dump.txt", "w");
    if (g) {
        fprintf(g, "phys      0x%08x\n", S573_DIO_PHYS + f->mp3_start);
        fprintf(g, "mp3_start 0x%08x\nmp3_end   0x%08x\nlength    %u of %u\n",
                f->mp3_start, f->mp3_end, len, f->mp3_end - f->mp3_start);
        fprintf(g, "key1      0x%04x\nkey2      0x%04x\nkey3      0x%04x\n",
                f->key1, f->key2, f->key3);
        fprintf(g, "ddrsbm    %u\nflags     0x%04x\n",
                (f->flags & S573_CFG_DDRSBM) ? 1u : 0u, f->flags);
        fclose(g);
    }
    s573_log("s573mp3: dumped %u raw scrambled bytes from 0x%08x to "
             "/media/fat/s573mp3_dump.bin\n", len, S573_DIO_PHYS + f->mp3_start);
}

/* ----------------------------------------------------------------- the ring -- */
static void pcm_write(const int16_t *src, uint32_t beats)
{
    uint32_t off;
    if (ring_collides && !opt_unsafe_ring) return;   /* see ring_probe_verdict */
    off = s573_core_pcm_byte_off(core.pcm_wr);
    uint32_t bytes = beats * S573_BEAT_BYTES;
    uint32_t first = S573_PCM_BYTES - off;   /* cannot underflow: byte_off masks */

    if (first > bytes) first = bytes;
    memcpy((void *)(dio_map + S573_PCM_RING_OFF + off), src, first);
    if (bytes > first)
        memcpy((void *)(dio_map + S573_PCM_RING_OFF),
               (const uint8_t *)src + first, bytes - first);

    /* Payload before pointer. The mapping is uncached, and the pointer does not
     * leave for the fabric until the next PTRS exchange, so this barrier is
     * belt-and-braces -- but the ordering is the whole reason pointers ride SPI
     * and not DDR3, and it should not depend on the poll happening to be later. */
    __sync_synchronize();

    s573_core_wrote_pcm(&core, beats);
}

static void pcm_ring_collapse(const char *why, uint32_t gap)
{
    uint32_t dropped, i;
    /* The collapse parks one beat AHEAD of the fabric's read pointer (see
     * s573_core_ring_collapse for why on-it is a race). That leaves exactly one
     * beat advertised which we have not written, so zero it: the fabric will
     * read it, and 2 samples of silence beats 2 samples of whatever was there.
     * Measured on hardware: the reader does consume it (wr=1 -> rd=1, buf=2). */
    for (i = 1; i <= gap; i++)
        memset((void *)(dio_map + S573_PCM_RING_OFF
                        + s573_core_pcm_byte_off((uint16_t)(core.pcm_rd + i))),
               0, S573_BEAT_BYTES);
    __sync_synchronize();
    dropped = s573_core_ring_collapse(&core, gap);
    s573_log("s573mp3: PCM FLUSH (%s, gap %u) -- dropped %u beats (%.3f s), wr=%u rd=%u\n",
           why, gap, dropped, (double)dropped * S573_BEAT_SAMPLES / 44100.0,
           core.pcm_wr, core.pcm_rd);
}

/* ---------------------------------------------------------------- the decode -- */
static void push_frame(const int16_t *pcm, int samples, int channels, uint32_t in_bytes)
{
    static int16_t stereo[S573_FRAME_SAMPLES * 2];
    uint32_t beats;

    if (channels == 1) {
        int i;
        if (!warned_mono) { warned_mono = 1;
            s573_log("s573mp3: WARNING mono frame -- duplicating to stereo\n"); }
        if (samples > (int)S573_FRAME_SAMPLES) samples = (int)S573_FRAME_SAMPLES;
        for (i = 0; i < samples; i++) { stereo[2*i] = pcm[i]; stereo[2*i+1] = pcm[i]; }
        pcm = stereo;
    }

    if ((samples & 1) && !warned_odd) { warned_odd = 1;
        s573_log("s573mp3: WARNING odd sample count %d -- dropping the spare\n", samples); }

    beats = (uint32_t)samples / S573_BEAT_SAMPLES;
    if (!beats) { s573_core_carry_bytes(&core, in_bytes); return; }

    if (opt_atten != 100) {
        static int16_t scaled[S573_FRAME_SAMPLES * 2];
        uint32_t i, n = beats * S573_BEAT_SAMPLES * 2;
        for (i = 0; i < n; i++)
            scaled[i] = (int16_t)(((int32_t)pcm[i] * opt_atten) / 100);
        pcm = scaled;
    }

    pcm_write(pcm, beats);
    /* Queued, NOT credited. frame_sync_cnt and cons_bytes are paid out in
     * s573_core_advance_played() as the fabric actually drains these beats. */
    s573_core_queue_frame(&core, beats, in_bytes);
    core.frames++;
}

static void push_tone(void)
{
    /* S573MP3_TONE=1: bisect DELIVERY from DECODE by pushing a known 440 Hz
     * sine through the identical ring path. First instrument to reach for if
     * the audio ever goes silent again. */
    static int16_t buf[S573_FRAME_SAMPLES * 2];
    uint32_t i;
    for (i = 0; i < S573_FRAME_SAMPLES; i++) {
        /* crude but dependency-free: a 100-step triangle at ~441 Hz */
        int32_t t = (int32_t)(tone_phase % 100);
        int16_t v = (int16_t)(((t < 50 ? t : 100 - t) - 25) * 500);
        buf[2*i] = v; buf[2*i+1] = v;
        tone_phase++;
    }
    pcm_write(buf, S573_FRAME_SAMPLES / S573_BEAT_SAMPLES);
    s573_core_queue_frame(&core, S573_FRAME_SAMPLES / S573_BEAT_SAMPLES, 0);
    core.frames++;
}

/* When decoding stops mid-song, the question is whether the bytes are not there
 * YET (the game streams a song into DIO RAM while it plays, so we can outrun the
 * loader) or whether we are reading the right place wrongly. The raw window
 * answers it: unwritten DDR3 reads as a constant, real scrambled MP3 does not. */
static void report_decode_stall(const char *why)
{
    static uint16_t reported_epoch = 0xFFFF;
    const volatile uint8_t *w;
    uint8_t b[16];
    int i, same = 1;

    if (reported_epoch == core.cfg_epoch) return;
    reported_epoch = core.cfg_epoch;
    if (core.desc.cur + 16 > S573_DIO_SIZE) return;

    w = dio_map + core.desc.cur;
    for (i = 0; i < 16; i++) b[i] = w[i];
    for (i = 1; i < 16; i++) if (b[i] != b[0]) same = 0;

    s573_log("s573mp3: decode STALL (%s) at cur=%08x (%u of %u bytes into the "
             "window, %u played) raw:"
             " %02x%02x %02x%02x %02x%02x %02x%02x%s\n",
             why, core.desc.cur, core.desc.cur - core.desc.mp3_start,
             core.desc.mp3_end - core.desc.mp3_start, core.cons_bytes,
             b[1], b[0], b[3], b[2], b[5], b[4], b[7], b[6],
             same ? " (constant fill)" : "");
}

static void decode_some(void)
{
    int budget = opt_frames;
    uint64_t t0 = now_us();
    uint32_t took;
    int decoded_here = 0;

    static int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];

    while (budget-- > 0 && s573_core_may_decode(&core)) {
        /* Bound the blocking time, not just the frame count: Main cannot service
         * a CD sector or a USB report while we are inside this loop. */
        if (opt_budget_us && decoded_here &&
            (uint32_t)(now_us() - t0) >= (uint32_t)opt_budget_us) break;
        mp3dec_frame_info_t info;
        int samples;
        uint32_t avail;

        if (opt_tone) { push_tone(); continue; }

        avail = core.in_len - core.in_pos;
        if (avail < S573_DECODE_MIN) {
            s573_core_refill(&core, (const uint8_t *)dio_map);
            avail = core.in_len - core.in_pos;
            if (avail < S573_DECODE_MIN && !s573_core_window_exhausted(&core)) {
                /* Waiting: for the loader (the watermark held the pull), for
                 * the lead bound, or for the rest of a frame. Not an idle
                 * event -- IDLE is a RECURRING per-no-frame-decode event
                 * (k573dio derives mpeg IDLE from its cadence) and it means
                 * the STREAM ENDED, so it is only sent when the window really
                 * is exhausted. And NOT a decode attempt: a torn frame would
                 * cost minimp3 its reservoir (see S573_DECODE_MIN) -- that
                 * was the "skips like a scratched CD" of 2026-09-29, one
                 * lost frame and a click at every watermark hold. */
                if (!avail) report_decode_stall("input starved, waiting");
                break;
            }
            if (!avail) {
                /* window spent and every byte consumed: the honest end
                 * (model B: the IDLE waits for the audio, s573_core_song_end) */
                s573_core_no_frame_at_end(&core);
                break;
            }
        }

        /* minimp3 leaves frame_offset untouched when it finds no whole frame
         * (it then reports frame_bytes == avail, the bytes it scanned -- not
         * 0), and that scan has already wiped its state, so keep a copy to put
         * back: the same bytes are read again next poll and the frame that
         * follows them must still have its reservoir. */
        info.frame_offset = -1;
        mp3d_saved = mp3d;
        samples = mp3dec_decode_frame(&mp3d, core.in_buf + core.in_pos,
                                      (int)avail, pcm, &info);
        if (info.frame_offset < 0) {
            mp3d = mp3d_saved;
            if (s573_core_no_frame(&core, (const uint8_t *)dio_map)) {
                /* the window is spent: what was left is the truncated final
                 * frame, now consumed, and the song may end (should_stop).
                 * Without this the residue held should_stop() closed forever
                 * and only an explicit fpga_ctrl bit14 clear could stop the
                 * audio (hardware 2026-09-14, dsfdr). */
                report_decode_stall("truncated tail at the window end");
                s573_core_no_frame_at_end(&core);
            } else {
                /* The bytes are NOT LOADED YET (the game streams the song in
                 * while it plays -- measured: the BIOS POST's memory-test
                 * fill was there instead), or a frame head whose rest the
                 * next pull brings. The pull is undone exactly and the same
                 * DRAM is read again next poll, when the loader has caught up.
                 * Never a skip: skipping a frame head desynchronises the
                 * stream. */
                report_decode_stall("bytes not loaded yet -- rewinding the pull");
            }
            break;
        }
        core.in_pos += (uint32_t)info.frame_bytes;
        if (!samples) {
            /* a frame minimp3 located and consumed but made no audio from: the
             * first frame(s) of a stream whose bit reservoir reaches back
             * before the window (L3_restore_reservoir), or one it rejected.
             * The bytes are real; their credit rides with the next frame. */
            s573_core_carry_bytes(&core, (uint32_t)info.frame_bytes);
            continue;
        }

        if (info.hz != 44100 && !warned_hz) {
            warned_hz = 1;
            s573_log("s573mp3: WARNING %d Hz stream -- the fabric drain is fixed at "
                   "44100, so pitch will be wrong (no resampler)\n", info.hz);
        }
        push_frame(pcm, samples, info.channels, (uint32_t)info.frame_bytes);
        decoded_here++;
    }

    /* How long this poll blocked Main, and how many frames it bought. */
    if (decoded_here) {
        took = (uint32_t)(now_us() - t0);
        if (took > dec_us_max) dec_us_max = took;
        dec_us_sum    += took;
        dec_bursts++;
        dec_frames_hb += (uint32_t)decoded_here;
    }
}

/* ------------------------------------------------------------------- startup -- */
static int s573_init(void)
{
    int fd;
    void *m;
    const char *e;

    s573_log("s573mp3: init -- opening /dev/mem\n");
    fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd < 0) {
        s573_log("s573mp3: FATAL open /dev/mem failed: %s (errno %d)\n",
                 strerror(errno), errno);
        return 0;
    }

    /* mmap ONLY -- STRICT_DEVMEM zeroes read()/dd here but allows mmap. phys is
     * 1:1 and the pointer must stay volatile: the fabric mutates underneath. */
    s573_log("s573mp3: init -- mmap 0x%08x + %u bytes\n", S573_DIO_PHYS, S573_DIO_SIZE);
    m = mmap(0, S573_DIO_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, S573_DIO_PHYS);
    close(fd);
    if (m == MAP_FAILED) {
        s573_log("s573mp3: FATAL mmap 0x%08x+%u failed: %s (errno %d)\n",
                 S573_DIO_PHYS, S573_DIO_SIZE, strerror(errno), errno);
        return 0;
    }
    s573_log("s573mp3: init -- mmap OK\n");
    dio_map = (volatile uint8_t *)m;

    s573_core_init(&core);
    mp3dec_init(&mp3d);

    /* the SD-card switch first, then let the environment override it */
    int dbg = s573_read_debug_file();
    if ((e = getenv("S573MP3_HB"))   && *e == '1') { opt_hb = 1; dbg = 1; }
    if ((e = getenv("S573MP3_TONE")) && *e == '1') { opt_tone = 1; dbg = 1; }
    if ((e = getenv("S573MP3_ATTEN"))) {
        int v = atoi(e);
        if (v >= 0 && v <= 100) opt_atten = v;
    }
    if (dbg) s573_open_log();

    ring_probe("init", &probe_sum_init, &probe_nz_init);

    s573_log("s573mp3: init -- DIO window 0x%08x+%u mapped, PCM ring at 0x%08x "
           "(%u beats = %.3f s), hb=%d tone=%d atten=%d%%\n",
           S573_DIO_PHYS, S573_DIO_SIZE, S573_PCM_PHYS, S573_PCM_BEATS,
           (double)S573_PCM_BEATS * S573_BEAT_SAMPLES / 44100.0,
           opt_hb, opt_tone, opt_atten);

    inited = 1;
    return 1;
}

/* Until the first PCM write, re-checksum the ring region every few seconds. If
 * it moves while we have written nothing, the game owns that memory and
 * transport-design must-fix #2 is violated. This runs independently of song
 * setup on purpose: the first hardware run never got a window at all, so the
 * verdict tied to the first song could not fire, and the boot answered nothing
 * about placement. */
static void ring_watch(void)
{
    static uint64_t next = 0;
    static int reported = 0;
    uint32_t sum, nz;
    uint64_t t;

    if (reported || probe_done || core.pcm_wr != 0) return;
    t = now_us();
    if (t < next) { if (!next) next = t + 5000000ull; return; }
    next = t + 5000000ull;

    ring_probe("watch, nothing written yet", &sum, &nz);
    if (sum != probe_sum_init || nz != probe_nz_init) {
        reported = 1; ring_collides = 1;
        s573_log("s573mp3: *** RING COLLISION: 0x%08x changed while we wrote "
                 "NOTHING (init sum=%08x nz=%u, now sum=%08x nz=%u). The game "
                 "owns this memory -- must-fix #2 VIOLATED. PCM writes are "
                 "DISABLED. Move RING_OFF_BEAT in rtl/s573_pcm_ring.v, or set "
                 "ring_unsafe_ok=1 to override. ***\n",
                 S573_PCM_PHYS, probe_sum_init, probe_nz_init, sum, nz);
    }
}

/* The loader watermark's input: the DIO write pointer, HPS STATUS words 32/33,
 * read with the rest of the status block. */
static uint64_t wp_next_refresh_us = 0;
static void refresh_write_ptr(void)
{
    uint16_t sf, ur, bl;
    status_exchange(&sf, &ur, &bl);
    s573_core_set_write_ptr(&core, (uint32_t)dio[1] | ((uint32_t)(dio[2] & 0x1ff) << 16),
                            dio_ptr_reported(), (uint32_t)now_us());
    wp_next_refresh_us = now_us() + 20000ull;
}

static void heartbeat(void)
{
    static uint64_t next = 0;
    uint16_t sf, ur, bl;
    uint64_t t = now_us();

    if (t < next) return;
    next = t + 1000000ull;

    status_exchange(&sf, &ur, &bl);
    s573_core_set_write_ptr(&core, (uint32_t)dio[1] | ((uint32_t)(dio[2] & 0x1ff) << 16), dio_ptr_reported(), (uint32_t)now_us());
    wp_next_refresh_us = now_us() + 20000ull;
    s573_log("s573mp3: rst=%u ack=%u cfg=%u have=%u | in=%u/%u cons=%u "
           "| dec=%u played=%u q=%u idle=%u | wr=%u rd=%u free=%u "
           "| ctrl=%04x flags=%04x underrun=%u buf=%u | flush=%u drop=%u torn=%u "
           "| lead=%u stalls=%u rewinds=%u\n",
           last_rst_seen, core.rst_ack, core.cfg_epoch, core.have_cfg,
           core.in_pos, core.in_len, core.cons_bytes,
           core.frames, core.frame_sync_cnt,
           (unsigned)((uint8_t)(core.pq_tail - core.pq_head) % S573_PQ_LEN),
           core.frame_idle_cnt,
           core.pcm_wr, core.pcm_rd, s573_core_pcm_free(&core),
           core.ctrl_flags, sf, ur, bl,
           core.flushes, core.beats_dropped, core.torn_cfg,
           core.pulled_bytes - core.cons_bytes, core.pull_stalls, core.rewinds);

    /* --- Main's poll loop and our decode bursts (both in microseconds) --- */
    {
        /* Snapshot the log counters BEFORE this line is written, so the line
         * reports the second that just passed and not its own commit. */
        uint32_t lmax = log_us_max, lsum = log_us_sum, lw = log_writes;
        log_us_max = log_us_sum = log_writes = 0;
        s573_log("s573mp3: poll: loop avg=%uus max=%uus over %u polls | decode avg=%uus "
                 "max=%uus over %u bursts, %u frames | log total=%uus max=%uus over %u writes "
                 "| ours avg=%uus max=%uus (before the worst gap: %uus) hb max=%uus "
                 "| logq dropped=%u | mp3_frames=%d mp3_budget_us=%d log_fsync=%d\n",
                 poll_gaps ? poll_gap_sum / poll_gaps : 0u, poll_gap_max, poll_gaps,
                 dec_bursts ? dec_us_sum / dec_bursts : 0u, dec_us_max, dec_bursts,
                 dec_frames_hb, lsum, lmax, lw,
                 ours_calls ? ours_us_sum / ours_calls : 0u, ours_us_max, gap_max_ours, hb_us_max,
                 logq_dropped, opt_frames, opt_budget_us, opt_log_fsync);
    }
    poll_gap_max = poll_gap_sum = poll_gaps = 0;
    ours_us_max = ours_us_sum = ours_calls = gap_max_ours = 0; hb_us_max = 0;
    dec_us_max = dec_us_sum = dec_bursts = dec_frames_hb = 0;

    /* --- frame-time profile: one line per second, deltas only --- */
    {
        /* clk1x = 33.8688 MHz and the cycle counters are cycles >> 10, so one
         * second of a permanently asserted level is 33075 counts. */
        const double per_sec = 33868800.0 / 1024.0;
        unsigned d[7];
        int any = 0;
        for (int i = 0; i < 7; i++) {
            d[i] = prof_have_prev ? (unsigned)(uint16_t)(prof[i] - prof_prev[i]) : 0u;
            if (prof[i]) any = 1;
            prof_prev[i] = prof[i];
        }
        prof_have_prev = 1;
        if (any) {
            s573_log("s573mp3: prof: loop=%u/s (watchdog kicks) | flash_wait=%.1f%% dio_wait=%.1f%% "
                     "cd_fetch=%.1f%% | sectors=%u ide_acc=%u exp1_acc=%u (raw %u %u %u %u %u %u %u)\n",
                     d[4], 100.0 * d[0] / per_sec, 100.0 * d[1] / per_sec, 100.0 * d[2] / per_sec,
                     d[3], d[5] * 16u, d[6] * 64u,
                     d[0], d[1], d[2], d[3], d[4], d[5], d[6]);
        }

        {
            unsigned g[7];
            int anyg = 0;
            for (int i = 0; i < 7; i++) {
                g[i] = profg_have_prev ? (unsigned)(uint16_t)(profg[i] - profg_prev[i]) : 0u;
                if (profg[i]) anyg = 1;
                profg_prev[i] = profg[i];
            }
            profg_have_prev = 1;
            if (anyg)
                /* mdec_mb/s is the decode RATE. At the modelled 2171 clk per
                 * macroblock in 15-bit mode the ceiling is 15600/s; a rate far below
                 * that with the MDEC busy means it is waiting for its input, which
                 * is a different problem from the timing model being too slow. */
                s573_log("s573mp3: gpu: FRAMES=%u/s vblank=%u/s | dma_paused=%.1f%% cpu_stall=%.1f%% "
                         "gpu_busy=%.1f%% mdec_busy=%.1f%% mdec_mb=%u/s (%.1f%% of the 2171-clk "
                         "ceiling) (raw %u %u %u %u %u %u %u)\n",
                         g[0], g[1], 100.0 * g[2] / per_sec, 100.0 * g[3] / per_sec,
                         100.0 * g[4] / per_sec, 100.0 * g[5] / per_sec,
                         g[6], 100.0 * g[6] / (33868800.0 / 2171.0),
                         g[0], g[1], g[2], g[3], g[4], g[5], g[6]);
        }
    }

    {
        /* Flip intervals. frames/s cannot see ONE late frame (59 or 61 in a second
         * is also the one-second window sliding); this can: every flip is counted
         * by the vblanks since the previous one. 60 fps = all in "1", a late frame
         * is a "2"; 30 fps = all in "2", a late frame is a "3". An older bitstream
         * leaves the three words 0 and the line stays silent. */
        unsigned b[6];
        int anyf = 0;
        for (int i = 0; i < 3; i++) {
            if (fliph[i]) anyf = 1;
            b[2*i]   = fliph_have_prev ? (unsigned)(uint8_t)((fliph[i] & 0xff) - (fliph_prev[i] & 0xff)) : 0u;
            b[2*i+1] = fliph_have_prev ? (unsigned)(uint8_t)((fliph[i] >> 8)   - (fliph_prev[i] >> 8))   : 0u;
            fliph_prev[i] = fliph[i];
        }
        fliph_have_prev = 1;
        if (anyf)
            s573_log("s573mp3: flips: by vblanks since the previous flip 0=%u 1=%u 2=%u 3=%u 4=%u 5+=%u\n",
                     b[0], b[1], b[2], b[3], b[4], b[5]);
    }

    {
        /* The DIO DRAM write pointer = the game's loader position, and the pull
         * limit the service derives from it (ddr3mj 2026-09-28: the game streams
         * each song into DRAM while it plays; 24 sectors/s reached DDR3 with the
         * FIFO never past 1, so the watermark is the whole fix). */
        if (dio_ptr_seen || (dio[0] & 0xc000))
            s573_log("s573mp3: dio: wp=%07x limit=%07x holds=%u lifts=%u | wfifo=%u/1024%s%s\n",
                     (unsigned)dio[1] | ((unsigned)(dio[2] & 0x1ff) << 16),
                     (unsigned)s573_core_loaded_limit(&core), (unsigned)core.wp_holds, (unsigned)core.wp_lifts,
                     (unsigned)((dio[0] >> 3) & 0x7ff),
                     (dio[0] & 0x8000) ? " *** OVERFLOWED (writes DROPPED) ***" : "",
                     (dio[0] & 0x4000) ? " (reached half full)" : "");
    }

    if (sf & 0x0008) s573_log("s573mp3: *** evt_ovf: the fabric LOST frame pulses ***\n");
    /* underrun_cnt is a saturating 16-bit fabric counter: once it pins at 65535
     * it says nothing more, and it pinned within seconds of every boot. Report
     * it only while it is still counting. */
    if (ur && ur != 65535) s573_log("s573mp3: underrun_cnt=%u -- the ring is starving\n", ur);
    s573_log("s573mp3: stage: en=%u id_seen=%u st0=%u st1=%u sh0=%04x (last 13 DO bits clocked in, LSB=first) "
             "bit0=%u clk0_edges=%u ck0=%u do0=%u last_mask=%04x (raw %04x %04x %04x)\n",
             (last_stage_dbg >> 15) & 1, (last_stage_dbg >> 14) & 1, (last_stage_dbg >> 13) & 1,
             last_stage_dbg2 & 1, last_stage_dbg & 0x1fff,
             (last_stage_dbg2 >> 3) & 31, (last_stage_dbg2 >> 8) & 255,
             (last_stage_dbg2 >> 2) & 1, (last_stage_dbg2 >> 1) & 1, last_stage_dbg3,
             last_stage_dbg, last_stage_dbg2, last_stage_dbg3);
    /* Only speak up once the cassette has actually been talked to: a game with no
     * ZS01 leaves every field 0 and the line would be pure noise. */
    if (last_sec_dbg || last_sec_dbg2 || last_sec_dbg3 || last_sec_dbg4 || last_sec_size) {
        unsigned pkts = last_sec_dbg & 0xff, cmd = (last_sec_dbg >> 8) & 0xff;
        unsigned addr = last_sec_dbg2 & 0xff, st = (last_sec_dbg2 >> 8) & 0xff;
        unsigned state = last_sec_dbg3 & 7, ovr = (last_sec_dbg3 >> 4) & 1;
        unsigned crcok = (last_sec_dbg3 >> 5) & 1, ld = (last_sec_dbg3 >> 6) & 1;
        unsigned rb = (last_sec_dbg3 >> 8) & 0xff, cs = (last_sec_dbg3 >> 7) & 1;
        unsigned rtr = last_sec_dbg4 & 0xff, starts = (last_sec_dbg4 >> 8) & 0x3f;
        unsigned etype = (last_sec_dbg4 >> 14) & 3;
        unsigned emax = last_sec_size & 0x1fff, ltype = (last_sec_size >> 13) & 3;
        /* bit 15 = the RTL really drives word 10 (see emu.sv). Older bitstreams leave
         * a previous command's value in the snapshot bank; printing it would be a
         * fabricated measurement, so say the instrument is absent instead. */
        unsigned size_valid = (last_sec_size >> 15) & 1;
        static const char *tn[4] = { "X76F100", "X76F041", "ZS01", "?" };
        /* The cassette type is inferred from the loaded .u1 SIZE alone. If the image
         * arrived short, the wrong model is selected, it answers the response-to-reset
         * with the wrong chip ID, and the game rejects the cassette without ever
         * sending a command packet -- which is exactly pkts=0. */
        if (size_valid)
            s573_log("s573mp3: zs01: .u1 max_byte=%u -> latched type %u (%s), selected %u (%s)%s\n",
                     emax, ltype, tn[ltype], etype, tn[etype],
                     (emax < 560) ? "   <== TOO SMALL FOR ZS01 (needs max_byte >= 560)" : "");
        else
            s573_log("s573mp3: zs01: .u1 size/type NOT REPORTED -- this bitstream predates "
                     "STATUS word 10. Rebuild the core; ignore any size below.\n");
        s573_log("s573mp3: zs01: cs_seen=%u rtr_probes=%u i2c_starts=%u\n", cs, rtr, starts);
        {
            unsigned reads = last_sec_rd2 & 0xff, edges = (last_sec_rd2 >> 8) & 0xff;
            unsigned long bits = ((unsigned long)last_sec_rd1 << 16) | last_sec_rd0;
            /* PSX.EXE's detector reads 0x1f400006 bit 2 once per clock with CS low and
             * wants 0x5a530001. This is what it actually assembled. */
            unsigned long emit = ((unsigned long)last_sec_em1 << 16) | last_sec_em0;
            if (size_valid)
                s573_log("s573mp3: zs01: RTR: we serviced %u falling edges and drove 0x%08lx; "
                         "the CPU read the misc word %u times in the probe window and assembled 0x%08lx "
                         "(ZS01 id = 0x5a530001)%s\n",
                         edges, emit, reads, bits,
                         (reads >= 32 && bits == 0x5a530001ul) ? "  <== id read CORRECTLY" :
                         (edges >= 32 && reads == 0) ? "  <== we emitted but the CPU never read in this window" :
                         (reads >= 32 && bits == 0xa5acfffeul) ? "  <== INVERTED id" :
                         (reads >= 32 && bits == 0x2d298000ul) ? "  <== the id, sampled one clock EARLY" :
                         (reads >= 32 && bits == 0xb4a60002ul) ? "  <== the id, sampled one clock LATE" :
                         (reads > 0 && edges > 0) ? "  <== the CPU saw this, not the id -- compare against 5a530001 bit by bit" :
                         (edges == 0) ? "  <== we never emitted" : "");
        }
        {
            unsigned io4 = (last_sec_cnt >> 8) & 0xff, lw = last_sec_cnt & 0xff;
            /* Disambiguates "the detector never read" from "it read the OTHER input
             * register" -- which would otherwise have cost a whole bitstream. */
            s573_log("s573mp3: zs01: in the armed window: %u cassette latch writes, %u reads of 0x1f400004 (I0-I7)%s\n",
                     lw, io4,
                     (io4 > 0 && (last_sec_rd2 & 0xff) == 0) ? "  <== it read the OTHER register, not the misc word" : "");
        }
        s573_log("s573mp3: zs01: pkts=%u last cmd=%02x addr=%02x -> status=%02x crc_ok=%u | "
                 "resp_bytes_clocked=%u state=%u loaded=%u OVERRUN=%u%s (raw %04x %04x %04x)\n",
                 pkts, cmd, addr, st, crcok, rb, state, ld, ovr,
                 ovr ? "  <== the game clocked the response before the engine finished" : "",
                 last_sec_dbg, last_sec_dbg2, last_sec_dbg3);
    }
    s573_log("s573mp3: cd: %u reads %u sectors this second | last disk=%d lba=%llu sz=%d %.1f s ago | total %u\n",
             cd_reads_hb, cd_secs_hb, cd_last_disk, (unsigned long long)cd_last_lba,
             cd_last_blksz, cd_last_us ? (double)(t - cd_last_us) / 1e6 : -1.0, cd_reads_total);
    cd_reads_hb = 0; cd_secs_hb = 0;
}

/* Called by Main for every block-device READ the fabric requests (any slot: the
 * CD image is slot 1 at 2352 bytes/sector; the flash save is slot 4). Cheap
 * unless cdtrace=1, when every read is a log line (~100/s while a movie
 * streams -- only for a short targeted run). */
void s573_cd_trace(int disk, unsigned long long lba, int blks, int blksz)
{
    uint64_t t;
    if (!inited) return;
    t = now_us();
    if (cd_last_us && t - cd_last_us > 3000000ull)
        s573_log("s573mp3: cd: reads RESUMED after %.1f s of silence (disk=%d lba=%llu)\n",
                 (double)(t - cd_last_us) / 1e6, disk, lba);
    cd_reads_hb++; cd_secs_hb += (uint32_t)blks; cd_reads_total++;
    cd_last_lba = lba; cd_last_us = t; cd_last_disk = disk; cd_last_blksz = blksz;
    if (opt_cdtrace)
        s573_log("s573mp3: cd rd disk=%d lba=%llu n=%d sz=%d\n", disk, lba, blks, blksz);
}

/* Called from user_io_file_mount() for every slot: may the mounted image GROW
 * past its size? Main allows it only for pre-sized (pre != 0) images, and an
 * .mgl type="s" item mounts with pre=0, so a core write one block past EOF is
 * clamped to zero bytes and dropped. The 573 core keeps the M48T58 timekeeper
 * (settings, bookkeeping -- ddrextrm NOTE 605 "RTC-RAM cleared", 2026-09-28) as
 * a 9 KB region APPENDED to the slot-4 .sav after the flash image(s), so a save
 * file made before that region existed must be allowed to grow. Slot 4 only;
 * the CD image on slot 1 stays read-only. user_io_get_core_name() is valid at
 * mount time (the .mgl is parsed after the core name is known); is_573() is the
 * same gate the MP3 service uses. */
int s573_sav_cangrow(int index)
{
    return (index == 4) && is_573();
}

/* support/psx/psx.cpp: do not auto-mount a per-CD .sav into slot 2 -- on this core
 * that slot is the card reader's player-1 card (s573wio.cpp, OSD S2) */
int s573_keep_card_slots(void)
{
    return is_573();
}

/* ---------------------------------------------------------------- the hook --
 * Register next to mdplus_poll()/psx_poll() in user_io_poll(). */
static void s573mp3_poll_body(void);
extern void s573wio_poll(void);
extern void s573msu_poll(void);
extern void s573npu_poll(void);
int s573_opt_npu(void) { return opt_npu; }
extern void s573ctl_poll(void);
extern void s573resolve_poll(void);         /* s573resolve.cpp */
/* s573ctl.cpp asks before it opens a launcher file: the same gate as everything here */
int s573_core_is_573(void)
{
    return is_573();
}
/* ---------------------------------------------------------------- SNAC pads --
 * PS1 controllers on the SNAC ports (rtl/s573_snac_pad.v, OSD "573 SNAC Pads"):
 * the core reads them itself, so all the log needs is what each pad reports --
 * the ID when it appears or goes, and its buttons every time they change -- so a
 * controller's buttons can be read off the log by pressing each one once. Plus
 * the poll rate every 10 s (the claim "about 1 kHz" needs a number). 5 SPI words
 * every 10 ms, only while the log is on. Older RTL does not claim 0x67 and reads
 * 0: bit 15 of word 0 is the presence bit. */
static const char *snac_id_name(uint8_t id)
{
    switch (id) {
    case 0x41: return "digital pad";
    case 0x73: return "analog pad, analog mode";
    case 0x53: return "analog stick";
    case 0x23: return "NeGcon";
    case 0x12: return "mouse";
    default:   return "unknown type";
    }
}

static void snac_watch(void)
{
    static uint64_t next = 0, rate_next = 0;
    static uint16_t prev[8];
    static int      have = 0, said_old = 0;
    static uint32_t tot1 = 0, tot2 = 0, totw = 0;
    uint16_t w[8];
    int wide;
    char names[160];
    uint64_t t = now_us();
    int p;

    if (t < next) return;
    next = t + 10000ull;
    w[0] = spi_uio_cmd_cont(CMD_573_SNAC);
    w[1] = spi_w(0); w[2] = spi_w(0); w[3] = spi_w(0); w[4] = spi_w(0);
    /* words 5..7: 16-bit polls1, polls2, waits (word 0 bit 8; older cores read 0) */
    w[5] = spi_w(0); w[6] = spi_w(0); w[7] = spi_w(0);
    DisableIO();
    wide = (w[0] >> 8) & 1;
    if (!(w[0] & 0x8000)) {
        if (!said_old) { s573_log("s573mp3: snac: this core has no SNAC pad support (0x67 unclaimed)\n"); said_old = 1; }
        return;
    }
    if (!have) {
        s573_log("s573mp3: snac: OSD \"573 SNAC Pads\" %s\n", (w[0] & 0x4000) ? "On" : "Off");
        memset(prev, 0, sizeof prev);
        prev[0] = (uint16_t)(w[0] & 0x4000);        /* so connection changes log below */
        prev[5] = w[5]; prev[6] = w[6]; prev[7] = w[7];
        rate_next = t + 10000000ull;
    } else {
        if (wide) {
            tot1 += s573_snac_delta(w[5], prev[5], 1);
            tot2 += s573_snac_delta(w[6], prev[6], 1);
            totw += s573_snac_delta(w[7], prev[7], 1);
        } else {
            tot1 += s573_snac_delta(w[2] & 0xff, prev[2] & 0xff, 0);
            tot2 += s573_snac_delta(w[2] >> 8,   prev[2] >> 8,   0);
            totw += s573_snac_delta(w[0] & 0xff, prev[0] & 0xff, 0);
        }
        if ((w[0] ^ prev[0]) & 0x4000)
            s573_log("s573mp3: snac: OSD \"573 SNAC Pads\" now %s\n", (w[0] & 0x4000) ? "On" : "Off");
    }
    for (p = 0; p < 2; p++) {
        int      c  = (w[0] >> (12 + p)) & 1, pc = (prev[0] >> (12 + p)) & 1;
        uint8_t  id = (uint8_t)(w[1] >> (8 * p)), pid = (uint8_t)(prev[1] >> (8 * p));
        uint16_t b  = w[3 + p], pb = prev[3 + p];
        if (c && (c != pc || id != pid))
            s573_log("s573mp3: snac port %d: pad connected, ID %02x (%s)\n", p + 1, id, snac_id_name(id));
        else if (!c && pc)
            s573_log("s573mp3: snac port %d: nothing connected\n", p + 1);
        if (c && (b != pb || !have || c != pc)) {
            s573_snac_names(b, names, sizeof names);
            s573_log("s573mp3: snac port %d: buttons %04x = %s\n", p + 1, b, names);
        }
    }
    if (have && (w[0] & 0x4000) && t >= rate_next) {
        s573_log("s573mp3: snac: polls in the last 10 s: port 1 %u, port 2 %u "
                 "(good replies only); waited for the card reader %u times%s\n",
                 (unsigned)tot1, (unsigned)tot2, (unsigned)totw,
                 wide ? "" : " (8-bit counts: an older core, undercounts across Main stalls)");
        tot1 = tot2 = totw = 0;
        rate_next = t + 10000000ull;
    }
    memcpy(prev, w, sizeof prev);
    have = 1;
}

void s573mp3_poll(void)
{
    uint64_t w0 = now_us();
    s573mp3_poll_body();
    /* PS1 pads on SNAC: what they report, for the log (only while it is on) */
    if (is_573() && inited && logf) snac_watch();
    /* the DDR card reader (s573wio.cpp): every pass, gated on this core here */
    if (is_573()) s573wio_poll();
    /* SIO1's cable to the Multisession Unit (s573msu.cpp) */
    if (is_573()) s573msu_poll();
    /* the e-Amusement network unit in PCMCIA slot 2 (s573npu.cpp), when a launch needs it */
    if (is_573()) s573npu_poll();
    /* the per-title control layout: button names and input map (s573ctl.cpp) */
    if (is_573()) s573ctl_poll();
    /* the launch-time resolver's report (s573resolve.cpp): log + OSD, once */
    if (is_573()) s573resolve_poll();
    ours_last_us = (uint32_t)(now_us() - w0);
    if (ours_last_us > ours_us_max) ours_us_max = ours_last_us;
    ours_us_sum += ours_last_us; ours_calls++;
}

static void s573mp3_poll_body(void)
{
    s573_ptrs_t p;
    uint64_t t;
    uint16_t wr_advertised;

    /* FIRST-CALL EVIDENCE, before the gate and before anything that can fail.
     * This was ordered the other way round and it cost a board cycle: the gate
     * decision and BOTH init failures went through a sink that did not exist
     * yet, so "gate missed", "open /dev/mem failed" and "mmap failed" were
     * indistinguishable from each other AND from the service not being in the
     * binary at all. Three causes, one empty file, no way to tell. */
    static int first = 0;
    if (!first) {
        const char *n  = user_io_get_core_name();
        const char *on = user_io_get_core_name(1);
        first = 1;
        /* The log, and its thread, exist only when the SD-card switch is there.
         * This ran unconditionally: every core, 573 or not, got the file opened
         * (with an fsync on Main's thread) and the logger thread started. */
        if (s573_read_debug_file()) s573_open_log();
        s573_log("s573mp3: poll reached -- gate=%d core_name='%s' orig_name='%s'\n",
                 is_573(), n ? n : "(null)", on ? on : "(null)");
        if (!is_573())
            s573_log("s573mp3: gate MISS -- the service will stay idle for this "
                     "core. Launch via a .mgl whose <setname> is System573.\n");
    }

    if (!is_573()) return;
    if (gave_up)   return;
    if (!inited && !s573_init()) { gave_up = 1; return; }
    log_note_game();

    t = now_us();
    /* Main's loop period as seen from inside it: the worst gap is how long a CD
     * sector request or a USB report can sit unserviced. Sampled on EVERY call,
     * before the due check, because that is the loop itself, not our cadence. */
    if (poll_last_us) {
        uint32_t gap = (uint32_t)(t - poll_last_us);
        if (gap > poll_gap_max) { poll_gap_max = gap; gap_max_ours = ours_last_us; }
        poll_gap_sum += gap;
        poll_gaps++;
    }
    poll_last_us = t;

    if (t < next_due_us) return;
    next_due_us = t + S573_POLL_US;

    wr_advertised  = core.pcm_wr;     /* what this exchange sends down */
    ptrs_exchange(&p);
    core.pcm_rd    = p.fab_pcm_rd;
    last_rst_seen  = p.rst_epoch;

    /* Pay out what the speakers have actually consumed since the last poll.
     * This is what puts the game's frame counter and stream position on the
     * drain instead of the decoder -- ~5 ms behind the audio instead of
     * ~1.5 s ahead of it. */
    s573_core_advance_played(&core, p.fab_pcm_rd);

    /* A core soft reset zeroes every fabric consumer while we keep running with
     * stale pointers. The fabric IGNORES our pointer words until we ack, so
     * rebaseline the writer, then ack immediately with a second exchange rather
     * than leaving the ring frozen for an extra poll. */
    if (p.rst_epoch != core.rst_ack || !core.ptrs_thawed) {
        if (s573_core_on_core_reset(&core, p.rst_epoch)) {
            mp3dec_init(&mp3d);
            dtr_reset = 1;            /* the DIO recorder's count and clock restart too */
            s573_log("s573mp3: core reset -- rst_epoch=%u acked, writer rebaselined\n",
                   p.rst_epoch);
            ctrl_exchange();          /* re-prime baselines, push cleared flags */
            ptrs_exchange(&p);        /* deliver the ack now */
            core.pcm_rd = p.fab_pcm_rd;
            return;                   /* pointers thaw on the next poll */
        }
    }

    if (!core.have_cfg || p.cfg_epoch != core.cfg_epoch) {
        s573_cfg_t f;
        int drain_before = (core.ctrl_flags & S573_CTRL_DRAIN_EN) ? 1 : 0;
        int act;

        mp3cfg_exchange(&f);
        act = s573_core_apply_cfg(&core, &f, p.cfg_epoch, drain_before);

        /* A re-arm trusts the write pointer afresh -- so read it NOW, not up
         * to 20 ms ago: 3rd Mix writes its first six sectors and arms in one
         * burst, and a pointer from before that burst is the previous
         * window's resting place. Past the new window's end that reads as
         * "fully loaded" and the first pull runs into unwritten DRAM. */
        if (act & S573_ACT_FLUSH) refresh_write_ptr();

        s573_log("s573mp3: CFG epoch=%u flags=%04x start=%08x end=%08x "
               "keys=%04x/%04x/%04x ddrsbm=%u gain=%05x/%05x seen=%u wp=%07x/%s%s%s\n",
               p.cfg_epoch, f.flags, f.mp3_start, f.mp3_end,
               f.key1, f.key2, f.key3, core.ddrsbm,
               f.gain_ll, f.gain_rr, f.gain_seen,
               core.wp, core.wp_valid ? "ok" : "unreported",
               (act & S573_ACT_DRAIN_ON)  ? " DRAIN ON"  : "",
               (act & S573_ACT_DRAIN_OFF) ? " DRAIN OFF via ENABLES" : "");

        if (f.mp3_end > f.mp3_start) { ring_probe_verdict(); dump_window(&f); }

        /* A null window (start == end == 0) is what the game presents before it
         * has set up a song. There is nothing buffered to discard, and parking
         * the writer one beat ahead would advertise one beat of whatever DDR3
         * happens to hold -- so skip it until there is a real window. */
        if ((act & S573_ACT_FLUSH) && f.mp3_end > f.mp3_start) {
            if (act & S573_ACT_FLUSH_DEFER) {
                /* The reader was LIVE when this window arrived (song-select scroll:
                 * the game re-arms while the previous preview still plays). MAME
                 * k573fpga.cpp update_mp3_decode_state() -> mas3507d reset_playback()
                 * discards every decoded-but-unplayed sample at that instant. The
                 * fabric can do the same, but only on a drain_en 1->0 edge
                 * (rtl/s573_mp3_pcm.v STOP FLUSH; rtl/s573_pcm_ring.v rd_en) -- so
                 * STOP IT FIRST, then read back where it actually froze, then park
                 * the writer one beat ahead of THAT. The previous scheme parked
                 * 1024 zeroed beats ahead of a stale snapshot while the reader kept
                 * running: any poll stall > 46 ms (decode bursts reach 68 ms, log
                 * fsync) let the reader overtake the park point and replay the old
                 * song; and with no stop edge the elastic buffer kept its 11.6 ms
                 * of the old preview. Both are the "previous preview plays briefly"
                 * report (2026-09-27). Cost: 2-9 extra SPI exchanges, microseconds.
                 * If the new config keeps the stream enabled, ctrl_flags still
                 * carries DRAIN_EN and the poll's closing ctrl_exchange() re-raises
                 * it AFTER decode_some() has prefilled the ring -- a clean 0->1
                 * start on fresh data, the same path a normal song start takes. */
                uint16_t want = core.ctrl_flags;
                s573_ptrs_t q;
                uint16_t rd0;
                int tries = 0;
                core.ctrl_flags = (uint16_t)(want & ~S573_CTRL_DRAIN_EN);
                ctrl_exchange();                       /* drain_en 1->0: fabric flush */
                ptrs_exchange(&q); rd0 = q.fab_pcm_rd;
                do {                                   /* one in-flight beat may land */
                    ptrs_exchange(&q);
                    if (q.fab_pcm_rd == rd0) break;
                    rd0 = q.fab_pcm_rd;
                } while (++tries < 8);
                core.pcm_rd = rd0;
                s573_core_advance_played(&core, rd0);
                pcm_ring_collapse(tries ? "re-arm, reader stopped (settled late)"
                                        : "re-arm, reader stopped", 1u);
                core.ctrl_flags = want;
            } else {
                pcm_ring_collapse("re-arm", 1u);       /* reader parked long ago */
            }
            mp3dec_init(&mp3d);
        }
        if (act & S573_ACT_SCHEME_BAD)
            s573_log("s573mp3: *** descramble scheme disagrees with the fabric ***\n");
    }

    /* The loader watermark wants a FRESH write pointer while a song streams in
     * behind its own playback (ddr3mj): the once-a-second heartbeat read would
     * hold the first pull a second behind the loader. 20 ms is 0.5 sector at
     * the game's 24 sectors/s and one STATUS exchange per 20 ms is noise
     * against the 1 ms poll loop. */
    if (core.have_cfg && now_us() >= wp_next_refresh_us) refresh_write_ptr();
    if (core.have_cfg && (core.ctrl_flags & S573_CTRL_DRAIN_EN)) decode_some();

    /* ADVERTISE WHAT WAS JUST WRITTEN before anything enables the drain. The
     * poll's opening PTRS carried the write pointer from BEFORE this poll's
     * decode (and before a re-arm's collapse), and the closing CTRL raises
     * DRAIN_EN -- so at every song start the fabric reader was switched on
     * against a pointer one beat ahead, read that beat and starved until the
     * next poll, 5 ms later, finally delivered the prefill. That is the
     * underrun count that "moves only at stream starts" in every log (13-152
     * samples each), and 5 ms of silence in front of every song and preview.
     * The fabric bench's own HPS model has always done it in this order
     * (sim/tb_s573_mp3_path.v: produce_beats -> ptrs_poll -> ctrl_poll); its
     * 2026-10-02 case shows both orders. One 4-word exchange, only when the
     * pointer moved. */
    if (core.pcm_wr != wr_advertised) {
        s573_ptrs_t q2;
        ptrs_exchange(&q2);
        core.pcm_rd = q2.fab_pcm_rd;
    }

    /* The honest song end. The enables are a START gate only: ddrsbm asserts
     * fpga_ctrl[14:13] once and never clears them for a song change, so waiting
     * on an enable edge here would mean the music never stops. */
    if (s573_core_should_stop(&core)) {
        core.ctrl_flags &= (uint16_t)~S573_CTRL_DRAIN_EN;
        s573_core_song_end(&core);            /* credit the tail: cur -> mp3_end, bit12 -> 0 */
        s573_log("s573mp3: song end -- window exhausted (cur=%08x end=%08x) and "
               "ring drained, DRAIN OFF via EXHAUSTION\n",
               core.desc.cur, core.desc.mp3_end);
    }

    ctrl_exchange();
    if (opt_hb) {
        uint64_t h0 = now_us();
        ring_watch(); heartbeat(); stagetrace_dump(); sectrace_dump(); diotrace_poll();
        if (opt_pcprof) pcprof_dump();    /* 579 SPI words a second: ~94 % of the heartbeat's cost */
        { uint32_t hus = (uint32_t)(now_us() - h0); if (hus > hb_us_max) hb_us_max = hus; }
    }
}
