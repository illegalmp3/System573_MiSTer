#!/usr/bin/env python3
"""
test_s573_resolve.py - hold MiSTer_System573's launch-time resolver
(support/s573/s573_resolve.c) byte-equal to the stager we ship (tools/s573_stage.py).

    python3 test_s573_resolve.py --cli ./s573_rs_cli --work /root/rs_work \
        --roms ROMS [--roms ROMS2 ...] [--layouts flat,parent,split,merged,asis] [--only a,b]

For every title of the stager's table:
  REFERENCE  tools/s573_stage.py stages it from ROMS into ref/ (its copy_chd is
             replaced by a recorder: which CHD it would copy, not the copy).
  LAYOUTS    a games folder the way a user would drop MAME files in:
               asis    each ROMS folder linked in as a sub-folder, untouched
                       (illegalmp3's own collection: category folders, clone discs
                       in the parent's folder)
               flat    every zip and set folder side by side in the games folder
               parent  zips flat; every disc moved into its MAME PARENT's folder
                       (how MAME/ClrMamePro keep a merged CHD set)
               split   the BIOS in sys573.zip, the card reader ROM in k573mcr.zip,
                       each game zip without them (MAME split/non-merged-with-bios)
               merged  a clone's ROMs inside its parent's zip, no clone zip
               noserial as split, with every ZS01 game cassette's DS2401 serial (.u6)
                       taken out of every zip (a user's set had the ZS01 dump but not
                       MAME's serial, 2026-12-12): the resolver must read each such
                       serial out of its ZS01 dump and still match the stager's
                       reference (staged from the complete set) byte for byte
               bare    as split, with every ROM MAME's sets carry as a stand-in
                       (s573_stage.py STANDINS: every cassette serial .u6, every
                       install-header flash ROM of an upgrade title) taken out of
                       every zip (a user's older sets, 2026-12-12): every title must
                       still come out byte-equal, the stand-ins built from the table
               sibling as split, with a ROM two versions of a game share (sets with
                       the same top parent) kept in ONE of their zips only, the first
                       by name: the resolver must find it in the other version's zip
                       (a user's drmn9ma launcher, gcd09jaa.u1 only in drmn9m.zip;
                       ddr3mka's ge887ka.u1 only in ddr3ma.zip)
  NOTES      noserial/bare: an item whose serial must come out of the ZS01 dump says
             so, and one that needs a stand-in says so (the resolver's note)
  STANDINS   each stand-in the stager builds equals MAME's file in the sets
  DISC HINT  parent layout, a title's disc taken away: the resolver's message names
             the other version's disc it finds in the set/parent folder instead
             (a tester's 7th Mix power-up launcher with only drmn7ma's disc); and a
             file with the disc's name but another disc's bytes is called out as such
  CHECK      the resolver (through s573_rs_cli) makes every file the launcher names,
             and each is byte-equal to the reference; a disc resolves to the CHD
             the stager would have copied; a .sav / MODE1 cue+bin land in the games
             folder byte-equal to the stager's.
  STAGED     the reference files put in the games folder (what a user who ran the
             stager has): the resolver must leave every item alone and write nothing.
  MISSING    a title whose romset is incomplete must fail with a message, not crash.
  READER     the card reader boot ROM (885a01.bin, CRC e22d093f) comes out of the zips.
Exit 0 = all pass.
"""
import argparse, importlib.util, json, os, re, shutil, subprocess, sys, zipfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
FAILS = []


def bad(msg):
    FAILS.append(msg)
    print("  FAIL " + msg)


def load_stager():
    spec = importlib.util.spec_from_file_location("s573_stage", os.path.join(ROOT, "tools", "s573_stage.py"))
    S = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(S)
    S.progress = lambda *a, **k: None
    S.progress_done = lambda *a, **k: None
    return S


def mgl_items(path):
    s = open(path, encoding="utf-8").read()
    s = re.sub(r"<!--.*?-->", "", s, flags=re.S)
    return re.findall(r'<file[^>]*\bpath="([^"]+)"', s)


def same(a, b):
    if os.path.getsize(a) != os.path.getsize(b):
        return False
    with open(a, "rb") as fa, open(b, "rb") as fb:
        while True:
            x, y = fa.read(1 << 20), fb.read(1 << 20)
            if x != y:
                return False
            if not x:
                return True


def link(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not os.path.lexists(dst):
        os.symlink(os.path.abspath(src), dst)


# ------------------------------------------------------------------ the layouts
def collect(roots):
    """zips {set: path}, set folders {set: path}, chds [(path)] from the ROMS folders
    and their immediate sub-folders (illegalmp3's collection keeps category folders)."""
    zips, chds = {}, []
    for r in roots:
        for dp, dns, fns in os.walk(r):
            dns[:] = [d for d in dns if not d.startswith(".")]
            for fn in fns:
                if fn.startswith("."):
                    continue
                p = os.path.join(dp, fn)
                if fn.lower().endswith(".zip"):
                    zips.setdefault(fn[:-4], p)
                elif fn.lower().endswith(".chd"):
                    chds.append(p)
    return zips, chds


def zs01_serials(S):
    """The ROM keys that are the DS2401 serial of a ZS01 game cassette (s573_stage.py
    serial_from_dump can recover them from the cassette dump), and their (crc, size)."""
    keys = {r["ds2401"] for t in S.TABLE["titles"] for r in t["files"].values()
            if r["make"] == "zs01" and r.get("ds2401")}
    return keys, {(int(S.TABLE["roms"][k]["crc"], 16), S.TABLE["roms"][k]["size"]) for k in keys}


def standin_keys(S):
    """The ROM keys MAME's sets carry as stand-ins (s573_stage.py STANDINS), and their
    (crc, size)."""
    keys = {k for k, r in S.TABLE["roms"].items() if r["sha1"] in S.STANDINS}
    return keys, {(int(S.TABLE["roms"][k]["crc"], 16), S.TABLE["roms"][k]["size"]) for k in keys}


def top(s, parent):
    while parent.get(s, "0") not in ("0", "sys573"):
        s = parent[s]
    return s


def build_layout(kind, S, roots, games, parent):
    if os.path.exists(games):
        shutil.rmtree(games)
    os.makedirs(games)
    zips, chds = collect(roots)
    if kind == "asis":
        for i, r in enumerate(roots):
            link(r, os.path.join(games, f"roms{i}"))
        return
    title_of_sha = {}
    for t in S.TABLE["titles"]:
        for r in t["files"].values():
            if r.get("sha1"):
                title_of_sha.setdefault(r["sha1"], t["set"])
    for p in chds:
        ident = S.chd_ident(p)
        owner = os.path.basename(os.path.dirname(p))
        if ident and ident[1] in title_of_sha:
            owner = title_of_sha[ident[1]]
            if kind == "parent":
                while parent.get(owner, "0") not in ("0", "sys573"):
                    owner = parent[owner]
        link(p, os.path.join(games, owner, os.path.basename(p)))
    if kind in ("flat", "parent"):
        for s, p in zips.items():
            link(p, os.path.join(games, s + ".zip"))
        return
    # split / merged: rebuild the zips
    bios = {(int(r["crc"], 16), r["size"]) for k, r in S.TABLE["roms"].items() if r["set"] == "sys573"}
    bios |= {(0x131E0359, 64), (0x508B057D, 64), (0x11812EF8, 0x80000), (0x39EBB0CA, 0x80000), (0x6CF852AF, 0x80000)}
    reader = (int(S.READER_ROM["crc"], 16), S.READER_ROM["size"])
    drop = zs01_serials(S)[1] if kind == "noserial" else standin_keys(S)[1] if kind == "bare" else set()
    sys_members, rdr_members, members = {}, {}, {}
    for s, p in zips.items():
        with zipfile.ZipFile(p) as z:
            for i in z.infolist():
                if i.is_dir():
                    continue
                key = (i.CRC, i.file_size)
                if key in drop:
                    continue
                data = z.read(i)
                if key in bios:
                    sys_members[i.filename] = data
                elif key == reader:
                    rdr_members[i.filename] = data
                else:
                    members.setdefault(s, {})[i.filename] = data
    if kind == "sibling":
        # a ROM two versions of a game share: kept in one zip of the family only
        keep = {}
        for s in sorted(members):
            for n, d in members[s].items():
                key = (zlib.crc32(d) & 0xFFFFFFFF, len(d))
                fam = top(s, parent)
                keep.setdefault((fam, key), s)
        for s in list(members):
            members[s] = {n: d for n, d in members[s].items()
                          if keep[(top(s, parent), (zlib.crc32(d) & 0xFFFFFFFF, len(d)))] == s}
    out = {"sys573": dict(sys_members), "k573mcr": dict(rdr_members)}
    for s, m in members.items():
        dest = s
        prefix = ""
        if kind == "merged":
            while parent.get(dest, "0") not in ("0", "sys573"):
                dest = parent[dest]
            if dest != s:
                prefix = s + "/"
        out.setdefault(dest, {})
        for n, d in m.items():
            out[dest][prefix + n] = d
    for s, m in out.items():
        with zipfile.ZipFile(os.path.join(games, s + ".zip"), "w", zipfile.ZIP_DEFLATED) as z:
            for n, d in sorted(m.items()):
                z.writestr(n, d)


def mame_missing(S, t, games, parent, recoverable=frozenset(), standins=frozenset()):
    """An independent model of where the resolver looks: the ROMs of `t` that are
    NOT in the zips of its set, its parents, the ROM's own set, sys573, k573mcr or
    another version of the game (a set with the same top parent, from the driver's
    GAME() lines), in the games folder or a folder directly inside it -- and are not
    a ZS01 serial whose dump is found (`recoverable`) or one of MAME's stand-ins
    (`standins`, built from the table). The stager takes a ROM from any zip, so a
    title it can stage may still be one the resolver cannot."""
    roots = [games] + [os.path.join(games, d) for d in sorted(os.listdir(games))
                       if not d.startswith(".") and os.path.isdir(os.path.join(games, d))]
    cache = {}

    def members(zp):
        if zp not in cache:
            try:
                with zipfile.ZipFile(zp) as z:
                    cache[zp] = {(i.CRC, i.file_size) for i in z.infolist() if not i.is_dir()}
            except (OSError, zipfile.BadZipFile):
                cache[zp] = set()
        return cache[zp]

    chain = [t["set"]]
    p = parent.get(t["set"], "0")
    while p not in ("0", "sys573"):
        chain.append(p)
        p = parent.get(p, "0")
    sib = sorted(s for s in parent if s not in chain and s != "sys573" and top(s, parent) == top(t["set"], parent))
    out = []
    serial_of = {r["ds2401"]: r["rom"] for r in t["files"].values() if r["make"] == "zs01" and r.get("ds2401")}
    for key in dict.fromkeys(S.needs(t)[0]):
        if key in standins:
            continue
        r = S.TABLE["roms"][key]
        if key in recoverable and key in serial_of:
            # a ZS01 game serial: found when its ZS01 dump is (serial_from_dump)
            r = S.TABLE["roms"][serial_of[key]]
        want = (int(r["crc"], 16), r["size"])
        sets = chain + [r["set"], "sys573", "k573mcr"] + sib
        if not any(want in members(os.path.join(d, s + ".zip")) for s in sets for d in roots
                   if os.path.isfile(os.path.join(d, s + ".zip"))):
            out.append(r["name"])
    return out


# ------------------------------------------------------------------------ main
def run_cli(cli, games, tmp, items, extra=()):
    r = subprocess.run([cli, games, tmp, *extra, *items], capture_output=True, text=True)
    if r.returncode not in (0, 1):
        return None, r.stderr
    rows = {}
    for line in r.stdout.splitlines():
        p = line.split("\t")
        if len(p) >= 3:
            rows[p[0]] = (int(p[1]), p[2], p[3] if len(p) > 3 else "")
    return rows, r.stderr


def item_keys(r):
    """The ROM keys one launcher item is made from."""
    ks = [r.get(k) for k in ("rom", "ds2401", "game_u6", "install_u6", "install_u1")]
    ks += [p["rom"] for p in r.get("parts", [])] + [p["rom"] for p in r.get("seed", {}).get("parts", [])]
    return [k for k in ks if k]


def tree_state(d):
    out = {}
    for dp, dns, fns in os.walk(d):
        for fn in fns:
            p = os.path.join(dp, fn)
            st = os.lstat(p)
            out[p] = (st.st_size, st.st_mtime_ns)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--roms", action="append", required=True)
    ap.add_argument("--layouts", default="asis,flat,parent,split,merged")
    ap.add_argument("--only", default="")
    ap.add_argument("--driver", default=os.path.join(ROOT, "dumps", "mame573", "ksys573.cpp"))
    a = ap.parse_args()
    cli = os.path.abspath(a.cli)
    S = load_stager()
    parent = {}
    for m in re.finditer(r'^GAME\(\s*\d+\s*,\s*(\w+)\s*,\s*(\w+)\s*,', open(a.driver, errors="replace").read(), re.M):
        parent[m.group(1)] = m.group(2)
    mgl = {os.path.basename(p): mgl_items(os.path.join(ROOT, "mgl", p))
           for p in os.listdir(os.path.join(ROOT, "mgl")) if p.endswith(".mgl")}
    only = set(x for x in a.only.split(",") if x)
    os.makedirs(a.work, exist_ok=True)
    src_root = os.path.join(a.work, "src")
    if os.path.exists(src_root):
        shutil.rmtree(src_root)
    os.makedirs(src_root)
    # the stager's Sources walks one folder and does not follow folder links:
    # mirror the ROMS folders with real folders and linked files
    for i, r in enumerate(a.roms):
        for dp, dns, fns in os.walk(r):
            dns[:] = [d for d in dns if not d.startswith(".")]
            rel = os.path.relpath(dp, r)
            for fn in fns:
                # zips and CHDs only: a MAME romset is those, and the resolver reads
                # nothing else (the stager also takes loose files)
                if not fn.startswith(".") and fn.lower().endswith((".zip", ".chd")):
                    link(os.path.join(dp, fn), os.path.join(src_root, f"r{i}", rel, fn))
    src = S.Sources(src_root)

    # ---- reference
    ref = os.path.join(a.work, "ref")
    if os.path.exists(ref):
        shutil.rmtree(ref)
    os.makedirs(ref)
    rec = {}
    S.copy_chd = lambda path, dest, sha1, dry, log, name: rec.__setitem__(name, path)
    # the stager reads no FLAC hunks (gtrfrk5ma's a26aaa02.chd has them; the firmware's
    # libchdr does): its reference is then made from chdman's copy of the same disc
    make_mode1 = S.make_mode1

    def make_mode1_any(path, *rest):
        try:
            return make_mode1(path, *rest)
        except S.Fail as x:
            if "'cdfl' is not supported" not in str(x):
                raise
        copy = os.path.join(a.work, "noflac-" + os.path.basename(path))
        if not os.path.exists(copy):
            subprocess.run(["chdman", "copy", "-i", os.path.realpath(path), "-o", copy, "-c", "cdlz,cdzl"],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if S.chd_ident(copy)[1] != S.chd_ident(path)[1]:
            raise S.Fail(f"{copy}: chdman's copy is another disc")
        print(f"reference: {os.path.basename(path)}: FLAC hunks, read from chdman's copy (same SHA1)")
        return make_mode1(copy, *rest)
    S.make_mode1 = make_mode1_any
    ready, missing, converted = [], [], set()
    for t in S.TABLE["titles"]:
        if only and t["set"] not in only:
            continue
        if S.check(src, t):
            missing.append(t)
            continue
        try:
            S.stage(src, t, ref, False, False, [])
        except S.Fail as x:
            if "MODE1/2048" not in str(x):
                print(f"reference: {t['set']}: the stager fails: {x}")
                missing.append(t)
                continue
            # the stager refuses a MODE1/2048 disc a launcher loads as <set>.chd; the
            # resolver serves it the way dsem's is served, so the reference is the
            # stager's own make_mode1 for this disc (test_s573_cdread.py compares)
            t = json.loads(json.dumps(t))
            for it, r in t["files"].items():
                if r["make"] == "chd":
                    t["files"][it] = {"make": "mode1", "bin": t["set"] + ".bin", "disc": r["disc"], "sha1": r["sha1"]}
            S.stage(src, t, ref, False, False, [])
            converted.add(t["set"])
            print(f"reference: {t['set']}: MODE1/2048 disc, the stager's make_mode1 is the reference")
        ready.append(t)
    print(f"reference: {len(ready)} titles staged, {len(missing)} incomplete in ROMS: "
          + ", ".join(t["set"] for t in missing))
    if not ready:
        bad("no title could be staged from ROMS -- nothing tested")

    # ---- the serial out of the ZS01 dump (s573_stage.py serial_from_dump, the twin of
    # s573_resolve.c serial_get) must equal MAME's own .u6 wherever the set has both
    n_ser, n_bad = 0, 0
    for t in ready:
        for r in t["files"].values():
            if r["make"] == "zs01" and r.get("ds2401"):
                got = S.serial_from_dump(src, t, r["ds2401"])
                if got != src.rom(r["ds2401"]):
                    bad(f"serial: {t['set']}: {S.TABLE['roms'][r['ds2401']]['name']} out of the ZS01 dump "
                        f"= {got.hex() if got else None}, MAME's = {src.rom(r['ds2401']).hex()}")
                    n_bad += 1
                n_ser += 1
    print(f"serial: {n_ser - n_bad}/{n_ser} ZS01 serials read out of their dumps equal MAME's .u6")

    # ---- MAME's stand-ins (s573_stage.py STANDINS): each built ROM is MAME's file --
    # the table's CRC32 + SHA1, and byte-equal to the copy in the sets where there is one
    sk = standin_keys(S)[0]
    n_si, n_cmp = 0, 0
    for k in sorted(sk):
        r = S.TABLE["roms"][k]
        b = S.standin_rom(r)
        if b is None:
            bad(f"standin: {k}: not built (its bytes do not give the table's CRC/SHA1)")
            continue
        n_si += 1
        try:
            have = src.rom(k, standin=False)
        except S.Fail:
            continue
        n_cmp += 1
        if have != b:
            bad(f"standin: {k}: differs from the file in the sets")
    print(f"standin: {n_si}/{len(sk)} stand-ins built to MAME's CRC32+SHA1, {n_cmp} compared equal to the file in the sets")
    if not sk:
        bad("standin: the stager has no stand-ins")

    def items_of(t):
        out = []
        for l in t["launchers"]:
            for it in mgl.get(l, []):
                if it not in out:
                    out.append(it)
        return out

    # ---- each layout
    for kind in [k for k in a.layouts.split(",") if k]:
        print(f"\n== layout {kind}")
        games = os.path.join(a.work, "games-" + kind)
        build_layout(kind, S, a.roms, games, parent)
        tmp = os.path.join(a.work, "tmp-" + kind)
        n_ok, n_mame = 0, []
        for t in ready:
            items = items_of(t)
            if os.path.exists(tmp):
                shutil.rmtree(tmp)
            rows, err = run_cli(cli, games, tmp, items)
            if rows is None:
                bad(f"{kind}/{t['set']}: the resolver crashed ({err.strip()[:200]})")
                continue
            gone = mame_missing(S, t, games, parent, zs01_serials(S)[0], sk)
            if gone:
                # not loadable the MAME way in this layout: the resolver must say so
                fails = [it for it in items if rows.get(it, (0,))[0] < 0]
                if not fails:
                    bad(f"{kind}/{t['set']}: {gone} are not where MAME looks, yet nothing failed")
                else:
                    n_mame.append(f"{t['set']} ({gone[0]}: {rows[fails[0]][1]})")
                continue
            if rows.get("TITLE", (-1, ""))[1] != t["set"]:
                bad(f"{kind}/{t['set']}: launcher taken for title {rows.get('TITLE')}")
                continue
            # the MP3 scheme: MAME's ksys573.cpp turns set_ddrsbm_fpga on for the
            # ddrsbm machine only (DDR Solo Bass Mix)
            if rows.get("DDRSBM", (None,))[0] != (1 if t["set"] == "ddrsbm" else 0):
                bad(f"{kind}/{t['set']}: Solo Bass Mix MP3 scheme flag = {rows.get('DDRSBM')}")
            good = True
            for it in items:
                rc, path = rows.get(it, (None, ""))[:2]
                r = t["files"][it]
                if rc != 1:
                    bad(f"{kind}/{t['set']}: {it}: rc={rc} {path}")
                    good = False
                    continue
                if r["make"] == "chd":
                    want = S.chd_ident(rec[it])
                    if S.chd_ident(path) != want or os.path.getsize(path) != os.path.getsize(rec[it]):
                        bad(f"{kind}/{t['set']}: {it}: resolved to {path}, the stager would copy {rec[it]}")
                        good = False
                elif r["make"] == "mode1":
                    # used in place: the stager's raw bin is what Main's CD read path
                    # must produce from this CHD, sector by sector -- test_s573_cdread.py
                    if (S.chd_ident(path) or (0, ""))[1] != r["sha1"]:
                        bad(f"{kind}/{t['set']}: {it}: resolved to {path}, not disc {r['disc']}")
                        good = False
                    if os.path.exists(os.path.join(games, r["bin"])):
                        bad(f"{kind}/{t['set']}: {r['bin']} was written; nothing should be built")
                        good = False
                else:
                    if not same(path, os.path.join(ref, it)):
                        bad(f"{kind}/{t['set']}: {it} differs from the stager's ({path})")
                        good = False
                # the note says how: a serial out of its ZS01 dump, MAME's stand-in
                if kind in ("noserial", "bare"):
                    keys = item_keys(r)
                    ser = zs01_serials(S)[0] & set(keys)
                    note = rows[it][2]
                    if ser and "ZS01 dump" not in note:
                        bad(f"{kind}/{t['set']}: {it}: its serial is not read out of the ZS01 dump: {note!r}")
                        good = False
                    if kind == "bare" and (set(keys) & sk) - ser and "stand-in" not in note:
                        bad(f"{kind}/{t['set']}: {it}: no stand-in noted: {note!r}")
                        good = False
            n_ok += good
        print(f"   {n_ok}/{len(ready) - len(n_mame)} titles byte-equal to the stager")
        for m in n_mame:
            print(f"   not a complete MAME set in this layout, reported: {m}")
        if n_ok + len(n_mame) != len(ready):
            pass  # each shortfall was reported by bad() above
        # clean the made saves / discs out of this games folder for the next layout
        shutil.rmtree(games)

    # ---- the disc hint: a title's disc missing, another version's disc in its folder
    if "parent" in a.layouts.split(","):
        print("\n== disc hint (parent layout, each title's disc taken away in turn)")
        games = os.path.join(a.work, "games-hint")
        build_layout("parent", S, a.roms, games, parent)
        tmp = os.path.join(a.work, "tmp-hint")
        disc_of = {}   # sha1 -> launcher titles
        for t in S.TABLE["titles"]:
            for r in t["files"].values():
                if r["make"] in ("chd", "mode1"):
                    disc_of.setdefault(r["sha1"], set()).add(t["set"])
        n_chk = 0
        for t in ready:
            for it, r in t["files"].items():
                if r["make"] not in ("chd", "mode1") or it not in items_of(t):
                    continue
                folder = os.path.join(games, top(t["set"], parent))
                if not os.path.isdir(folder):
                    continue
                mine = [f for f in os.listdir(folder) if (S.chd_ident(os.path.join(folder, f)) or (0, ""))[1] == r["sha1"]]
                others = [f for f in os.listdir(folder) if f not in mine and f.lower().endswith(".chd")
                          and (disc_of.get((S.chd_ident(os.path.join(folder, f)) or (0, ""))[1], set()) - {t["set"]})]
                if not mine or not others:
                    continue
                for f in mine:
                    os.rename(os.path.join(folder, f), os.path.join(folder, f + ".hidden"))
                try:
                    if os.path.exists(tmp):
                        shutil.rmtree(tmp)
                    rows, err = run_cli(cli, games, tmp, items_of(t))
                finally:
                    for f in mine:
                        os.rename(os.path.join(folder, f + ".hidden"), os.path.join(folder, f))
                n_chk += 1
                rc, msg = (rows or {}).get(it, (None, ""))[:2]
                if rc != -1 or not any(o in msg for o in others):
                    bad(f"hint/{t['set']}: {it} without its disc: rc={rc}, message does not name {others}: {msg!r}")
                # a file with the disc's NAME but another disc's bytes: the message says
                # it is there and is not MAME's (a user's drmn7m/c07jca02.chd, 2026-12-12)
                fake = os.path.join(folder, r["disc"] + ".chd")
                for f in mine:
                    os.rename(os.path.join(folder, f), os.path.join(folder, f + ".hidden"))
                os.symlink(os.path.realpath(os.path.join(folder, others[0])), fake)
                try:
                    if os.path.exists(tmp):
                        shutil.rmtree(tmp)
                    rows, err = run_cli(cli, games, tmp, items_of(t))
                finally:
                    os.remove(fake)
                    for f in mine:
                        os.rename(os.path.join(folder, f + ".hidden"), os.path.join(folder, f))
                rc, msg = (rows or {}).get(it, (None, ""))[:2]
                want = f"{os.path.relpath(fake, games)} is there, but it is not MAME's"
                if rc != -1 or want not in msg:
                    bad(f"hint/{t['set']}: {it}: a wrong {r['disc']}.chd is not reported as such: rc={rc} {msg!r}")
        print(f"   {n_chk} titles checked")
        shutil.rmtree(games)

    # ---- staged: a stager user's games folder
    print("\n== staged (the files the stager wrote are in the games folder)")
    games = os.path.join(a.work, "games-staged")
    if os.path.exists(games):
        shutil.rmtree(games)
    os.makedirs(games)
    staged_titles = [t for t in ready if t["set"] not in converted]   # the stager cannot stage those
    for t in staged_titles:
        for it, r in t["files"].items():
            if r["make"] == "chd":
                link(rec[it], os.path.join(games, it))
            elif r["make"] == "mode1":
                for n in (t["set"] + ".cue", r["bin"]):
                    link(os.path.join(ref, n), os.path.join(games, n))
            else:
                link(os.path.join(ref, it), os.path.join(games, it))
    before = tree_state(games)
    tmp = os.path.join(a.work, "tmp-staged")
    if os.path.exists(tmp):
        shutil.rmtree(tmp)
    n_ok = 0
    for t in staged_titles:
        rows, err = run_cli(cli, games, tmp, items_of(t))
        if rows is None:
            bad(f"staged/{t['set']}: crashed")
            continue
        moved = [it for it in items_of(t) if rows.get(it, (None,))[0] != 0]
        if moved:
            bad(f"staged/{t['set']}: the resolver touched staged items {moved}")
        else:
            n_ok += 1
    if tree_state(games) != before or os.path.exists(tmp) and os.listdir(tmp):
        bad("staged: the games folder or the scratch folder changed")
    print(f"   {n_ok}/{len(staged_titles)} titles left exactly as staged")

    # ---- the "[e-Amusement data]" launchers: the same files, the set's song data disc
    print("\n== e-Amusement data launchers")
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    from gen_s573_resolve import eamuse_discs
    eam = eamuse_discs(a.driver)
    have = {(S.chd_ident(p) or (0, ""))[1]: p for p in collect(a.roms)[1]}
    n_ok = n_all = 0
    for kind in ("asis", "flat", "parent"):
        games = os.path.join(a.work, "games-eamuse")
        build_layout(kind, S, a.roms, games, parent)
        for t in ready:
            s = t["set"]
            l = [x for x in t["launchers"] if not x.endswith("[Install].mgl")][0][:-4] + " [e-Amusement data].mgl"
            if (s in eam) != (l in mgl):
                bad(f"eamuse/{s}: data disc in the driver {s in eam}, launcher {l in mgl}")
            if s not in eam or l not in mgl or eam[s][1] not in have:
                continue
            n_all += 1
            it = s + "_eamuse.chd"
            if [x for x in mgl[l] if x != it] != [x for x in items_of(t) if x != s + ".chd"]:
                bad(f"eamuse/{s}: the launcher's other files are not the normal launcher's")
            rows, err = run_cli(cli, games, os.path.join(a.work, "tmp-eamuse"), mgl[l])
            rc, path = (rows or {}).get(it, (None, ""))[:2]
            if (rows or {}).get("TITLE", (-1, ""))[1] != s or rc != 1 or (S.chd_ident(path) or (0, ""))[1] != eam[s][1]:
                bad(f"eamuse/{kind}/{s}: {it}: rc={rc} {path}")
                continue
            n_ok += 1
        shutil.rmtree(games)
    print(f"   {n_ok}/{n_all} found by SHA1 in the MAME files (3 layouts)")

    # ---- missing
    print("\n== incomplete romsets")
    games = os.path.join(a.work, "games-missing")
    build_layout("flat", S, a.roms, games, parent)
    for t in missing:
        rows, err = run_cli(cli, games, os.path.join(a.work, "tmp-missing"), items_of(t))
        if rows is None:
            bad(f"missing/{t['set']}: crashed")
            continue
        fails = [(it, rows[it][1]) for it in items_of(t) if it in rows and rows[it][0] < 0]
        if not fails:
            bad(f"missing/{t['set']}: incomplete set, yet nothing failed")
        else:
            print(f"   {t['set']}: {fails[0][0]}: {fails[0][1]}")

    # ---- reader ROM
    ddr = [t for t in ready if t["set"] in getattr(S, "READER_SETS", ())]
    if ddr:
        t = ddr[0]
        out = os.path.join(a.work, "885a01.out")
        games = os.path.join(a.work, "games-reader")
        build_layout("flat", S, a.roms, games, parent)
        rows, err = run_cli(cli, games, os.path.join(a.work, "tmp-reader"), items_of(t),
                            extra=("--rom", S.READER_ROM["crc"], str(S.READER_ROM["size"]), out))
        ok = rows and rows.get("ROM", (0,))[0] == 1 and os.path.exists(out) and \
            zlib.crc32(open(out, "rb").read()) & 0xFFFFFFFF == int(S.READER_ROM["crc"], 16)
        print(f"\n== reader ROM from {t['set']}'s zips: {'ok' if ok else 'FAIL'}")
        if not ok:
            bad(f"reader ROM: {rows}")

    print("\nRESULT: " + ("PASS" if not FAILS else f"FAIL ({len(FAILS)})"))
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    # exit 1 = a check failed (RED); a crash of the test itself is exit 2, so a
    # mutation run (make resolve-mutate) never counts a broken test as RED
    try:
        main()
    except SystemExit:
        raise
    except BaseException:
        import traceback
        traceback.print_exc()
        sys.exit(2)
