#!/usr/bin/env python3
"""
test_s573_cdread.py - a MODE1/2048 CHD must reach the core exactly as the stager's
cue/bin does (support/s573/s573cdread.cpp, graft step 11).

    python3 test_s573_cdread.py --main MAIN_TREE --libs rs_libs.a --work DIR \
        --pair NAME CUE CHD [--pair ...] [--raw CHD] [--played NAME BIN]

MAIN_TREE is Main_MiSTer AFTER tools/build-hps-mp3.sh's graft. Main's own
load_cue, load_chd, load_cd_image and psx_read_cd are cut out of its grafted
support/psx/psx.cpp and compiled, with Main's real mister_chd.cpp and libchdr, into
a driver that loads a disc the way psx_mount_cd does and reads every sector the way
the core's requests do (psx_read_cd, one sector at a time, from 0 to past the end).

  --pair    the TOC the core is sent (track count, disc end, each track's start, end,
            index 1 and type -- everything send_cue_and_metadata uses) and every
            sector must be identical from CUE (the stager's make_mode1 output) and
            from CHD. RED: the same with the 573 gate off (= stock Main) must differ.
  --raw     a raw 2352-byte CHD reads identically with the gate on and off: the
            wrapper does not touch any other disc.
  --played  a bin actually played on the console: every sector both hold is
            identical to what the CHD now gives.
"""
import argparse, os, re, shutil, subprocess, sys

FAILS = []


def bad(msg):
    FAILS.append(msg)
    print("  FAIL " + msg)


FUNCS = ["static int sgets(", "static void unload_chd(", "static void unload_cue(",
         "static int load_chd(", "static int load_cue(", "static int load_cd_image(",
         "void psx_read_cd("]
GLOBALS = ["static uint8_t *chd_hunkbuf = NULL;", "static int chd_hunknum;",
           "#define CD_SECTOR_LEN 2352", "static toc_t toc = {};"]


def body(src, sig):
    i = src.index(sig)
    j = src.index("{", i)
    depth = 0
    for k in range(j, len(src)):
        if src[k] == "{":
            depth += 1
        elif src[k] == "}":
            depth -= 1
            if depth == 0:
                return src[i:k + 1]
    raise SystemExit("unbalanced " + sig)


GLUE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "file_io.h"
fileTYPE::fileTYPE() { filp = 0; mode = 0; type = 0; zip = 0; size = 0; offset = 0; path[0] = name[0] = 0; }
fileTYPE::~fileTYPE() {}
int fileTYPE::opened() { return filp != 0; }
int FileOpen(fileTYPE *f, const char *name, char) {
    struct stat st;
    f->filp = fopen(name, "rb");
    if (!f->filp) return 0;
    fstat(fileno(f->filp), &st); f->size = st.st_size; f->offset = 0;
    snprintf(f->path, sizeof f->path, "%s", name);
    return 1;
}
int FileClose(fileTYPE *f) { if (f->filp) fclose(f->filp); f->filp = 0; return 1; }
int FileSeek(fileTYPE *f, __off64_t off, int origin) { if (fseeko(f->filp, off, origin)) return 0; f->offset = ftello(f->filp); return 1; }
int FileReadAdv(fileTYPE *f, void *p, int len, int) { int n = (int)fread(p, 1, len, f->filp); f->offset += n; return n; }
int FileLoad(const char *name, void *p, int size) {
    FILE *f = fopen(name, "rb"); int n; if (!f) return 0;
    n = (int)fread(p, 1, size, f); fclose(f); return n ? n : 1;
}
const char *getFullPath(const char *name) { return name; }   /* the test passes absolute paths */
int s573_core_is_573(void) { return S573_GATE; }
'''

DRIVER = r'''
int main(int argc, char **argv)
{
    static uint8_t buf[CD_SECTOR_LEN];
    FILE *o;
    if (argc < 3 || !load_cd_image(argv[1], &toc) || !toc.last) { fprintf(stderr, "cannot load %s\n", argv[1]); return 2; }
    fflush(stdout);
    printf("\nTOC: last=%d end=%d\n", toc.last, toc.end);
    for (int i = 0; i < toc.last; i++)
        printf("\nTOC: track %d start=%d end=%d index1=%d type=%d\n", i, toc.tracks[i].start, toc.tracks[i].end,
               toc.tracks[i].indexes[1], (int)toc.tracks[i].type);
    if (!(o = fopen(argv[2], "wb"))) return 2;
    for (int lba = 0; lba < toc.end + 2; lba++) { psx_read_cd(buf, lba, 1); fwrite(buf, 1, CD_SECTOR_LEN, o); }
    fclose(o);
    return 0;
}
'''


def build(a, gate):
    g = os.path.join(a.work, f"glue{gate}")
    if os.path.exists(g):
        shutil.rmtree(g)
    for d in ("support/psx", "support/chd", "support/s573"):
        os.makedirs(os.path.join(g, d))
    for f in ("file_io.h", "cd.h"):
        shutil.copy(os.path.join(a.main, f), g)
    open(os.path.join(g, "spi.h"), "w").write("#ifndef SPI_H\n#define SPI_H\n#include <inttypes.h>\n#endif\n")
    for f in ("mister_chd.h", "mister_chd.cpp"):
        shutil.copy(os.path.join(a.main, "support", "chd", f), os.path.join(g, "support", "chd"))
    for f in ("s573cdread.cpp", "s573_resolve.h"):
        shutil.copy(os.path.join(a.main, "support", "s573", f), os.path.join(g, "support", "s573"))
    src = open(os.path.join(a.main, "support", "psx", "psx.cpp"), encoding="utf-8", errors="replace").read()
    if "s573_chd_read_sector(" not in src:
        bad("support/psx/psx.cpp is not grafted (no s573_chd_read_sector call) -- run the graft first")
    head = ['#include <stdio.h>', '#include <stdlib.h>', '#include <string.h>', '#include <inttypes.h>',
            '#include "../../file_io.h"', '#include "../../cd.h"', '#include "../chd/mister_chd.h"',
            '#include <libchdr/chd.h>',
            'extern chd_error s573_chd_read_sector(chd_file *chd, int frame, int addr, int sector_size, '
            'uint8_t *dst, uint8_t *hunkbuf, int *hunknum);']
    for gl in GLOBALS:
        if gl not in src:
            bad(f"psx.cpp no longer has: {gl}")
    parts = head + GLOBALS + [body(src, f) for f in FUNCS] + [DRIVER]
    slice_cpp = os.path.join(g, "support", "psx", "slice.cpp")
    open(slice_cpp, "w").write("\n".join(parts) + "\n")
    open(os.path.join(g, "glue.cpp"), "w").write(GLUE)
    inc = [f"-I{os.path.join(a.main, 'lib', 'libchdr', 'include')}", f"-I{g}"]
    exe = os.path.join(a.work, f"cdread{gate}")
    cmd = ["g++", "-std=gnu++14", "-O2", "-w", f"-DS573_GATE={gate}", *inc, slice_cpp,
           os.path.join(g, "glue.cpp"), os.path.join(g, "support", "chd", "mister_chd.cpp"),
           os.path.join(g, "support", "s573", "s573cdread.cpp"), a.resolve_obj, a.libs, "-lz", "-lm", "-o", exe]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[-3000:])
        raise SystemExit("build failed")
    return exe


def read_disc(exe, disc, out):
    # Main's loaders print their own diagnostics (not always text): keep our lines
    r = subprocess.run([exe, disc, out], capture_output=True)
    if r.returncode:
        return None
    return "".join(l + "\n" for l in r.stdout.decode("utf-8", "replace").splitlines() if l.startswith("TOC: "))


def same_prefix(a, b, n):
    with open(a, "rb") as fa, open(b, "rb") as fb:
        left = n
        while left:
            k = min(left, 1 << 20)
            if fa.read(k) != fb.read(k):
                return False
            left -= k
    return True


def first_diff(a, b):
    with open(a, "rb") as fa, open(b, "rb") as fb:
        sec = 0
        while True:
            x, y = fa.read(2352), fb.read(2352)
            if x != y:
                return sec
            if not x:
                return None
            sec += 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--main", required=True)
    ap.add_argument("--libs", required=True)
    ap.add_argument("--resolve-obj", dest="resolve_obj", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--pair", nargs=3, action="append", default=[], metavar=("NAME", "CUE", "CHD"))
    ap.add_argument("--raw", action="append", default=[])
    ap.add_argument("--played", nargs=2, action="append", default=[], metavar=("NAME", "BIN"))
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    on, off = build(a, 1), build(a, 0)
    chd_of = {}
    for name, cue, chd in a.pair:
        print(f"== {name}: {os.path.basename(cue)} vs {os.path.basename(chd)}")
        chd_of[name] = chd
        oc, oh, ox = (os.path.join(a.work, f"{name}.{k}") for k in ("cue.out", "chd.out", "chdoff.out"))
        tc, th, tx = read_disc(on, cue, oc), read_disc(on, chd, oh), read_disc(off, chd, ox)
        if tc is None or th is None or tx is None:
            bad(f"{name}: a disc did not load")
            continue
        if not tc.startswith("TOC: last="):
            bad(f"{name}: the disc's track count / end did not reach the comparison")
        print("   TOC from the cue: " + tc.strip().replace("\n", " | "))
        if tc != th:
            bad(f"{name}: the TOC differs -- CHD gives: {th.strip()}")
        n = os.path.getsize(oc) // 2352
        d = first_diff(oc, oh)
        if d is None:
            print(f"   {n} sectors (0..end+1): every one identical from the CHD")
        else:
            bad(f"{name}: sector {d} differs between the cue/bin and the CHD")
        dx = first_diff(oc, ox)
        if dx is None:
            bad(f"{name}: with the 573 gate off (stock Main) the CHD reads the same -- the test tests nothing")
        else:
            print(f"   RED check: with the gate off (stock Main) sector {dx} already differs (good)")
    for chd in a.raw:
        print(f"== raw 2352 disc {os.path.basename(chd)}: gate on vs off")
        o1, o0 = os.path.join(a.work, "raw.on"), os.path.join(a.work, "raw.off")
        t1, t0 = read_disc(on, chd, o1), read_disc(off, chd, o0)
        if t1 is None or t1 != t0 or first_diff(o1, o0) is not None:
            bad(f"{chd}: reads differently with the wrapper on -- it must only touch 2048-byte tracks")
        else:
            print(f"   {os.path.getsize(o1) // 2352} sectors identical")
    for name, binp in a.played:
        print(f"== {name}: {os.path.basename(binp)} (played on the console) vs the CHD")
        tag = os.path.basename(binp)
        d = os.path.join(a.work, f"played-{name}-{tag}")
        os.makedirs(d, exist_ok=True)
        lb = os.path.join(d, "played.bin")
        if os.path.lexists(lb):
            os.remove(lb)
        os.symlink(binp, lb)
        open(os.path.join(d, "played.cue"), "w").write('FILE "played.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n')
        op, oh = os.path.join(d, "played.out"), os.path.join(a.work, f"{name}.chd.out")
        tp = read_disc(on, os.path.join(d, "played.cue"), op)
        if tp is None or not os.path.exists(oh):
            bad(f"{name}: cannot compare (load failed or no --pair for it)")
            continue
        n = min(os.path.getsize(op), os.path.getsize(oh)) - 2 * 2352     # not the two reads past the end
        nplayed = os.path.getsize(binp) // 2352
        if same_prefix(op, oh, n):
            print(f"   sectors 0..{n // 2352 - 1} identical (the played bin holds {nplayed} data sectors; "
                  f"TOC: {tp.strip().splitlines()[0]})")
        else:
            bad(f"{name}: sector {first_diff(op, oh)} differs from the bin played on the console")
    print("\nRESULT: " + ("PASS" if not FAILS else f"FAIL ({len(FAILS)})"))
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
