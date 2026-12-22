#!/usr/bin/env python3
"""
gen_s573_resolve.py - write support/s573/s573_titles.inc, the title table that
MiSTer_System573's launch-time resolver (support/s573/s573_resolve.c) works from.

    python3 tools/gen_s573_resolve.py            # rewrite support/s573/s573_titles.inc
    python3 tools/gen_s573_resolve.py --check    # exit 1 if it is stale

The resolver makes, at launch, any file a launcher names that is not in
games/System573, out of the user's MAME romset (zip + CHD folder). It must make
exactly the bytes tools/s573_stage.py writes, so it works from the SAME table:
s573_stage.py's generated TABLE (itself generated from MAME's ksys573.cpp and the
shipped launchers by tools/gen_s573_titles.py, and checked by --check there). The
two facts the stager's table does not carry come from ksys573.cpp, the same file:
each set's MAME parent (the GAME() lines; the resolver searches MAME's way -- the
set, then its parent, then the BIOS and device sets) and whether its machine config
turns on the DDR Solo Bass Mix MP3 scheme (set_ddrsbm_fpga(true)). Also from the
GAME() lines: each set's other versions (the sets with the same top parent), whose
zips the resolver searches after MAME's own places -- a user with DrumMania 9th Mix
JAB's drmn9m.zip but no drmn9ma.zip still has every ROM the JAA launcher needs
(2026-12-12). And the stager's STANDINS, MAME's stand-in ROMs, are copied over, each
checked here against the table's CRC32 and SHA1.
"""
import argparse, hashlib, json, os, re, sys, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
STAGER = os.path.join(HERE, "s573_stage.py")
OUT = os.path.join(ROOT, "support", "s573", "s573_titles.inc")
DRIVER_DEFAULT = os.path.join(ROOT, "dumps", "mame573", "ksys573.cpp")

# the stager's READER_ROM (MAME k573mcr.cpp ROM_START(k573mcr))
READER = ("k573mcr", "885a01.bin", 0xE22D093F, 0x80000)

MAKE = {"rom": "MK_ROM", "zs01": "MK_ZS01", "cas": "MK_CAS", "fill": "MK_FILL",
        "flash": "MK_FLASH", "chd": "MK_CHD", "mode1": "MK_MODE1", "sav": "MK_SAV"}
CHIP_LEN = {"X76F041": 0x224, "X76F100": 0x084}


def die(msg):
    sys.exit("gen_s573_resolve: " + msg)


def stager_table():
    s = open(STAGER, encoding="utf-8").read()
    m = re.search(r'TABLE = json.loads\(r"""(.*?)"""\)', s, re.S)
    if not m:
        die("no TABLE in tools/s573_stage.py")
    return json.loads(m.group(1))


def stager_standins():
    s = open(STAGER, encoding="utf-8").read()
    m = re.search(r'STANDINS = json.loads\(r"""(.*?)"""\)', s, re.S)
    if not m:
        die("no STANDINS in tools/s573_stage.py")
    return json.loads(m.group(1))


def standin_bytes(sd):
    img = bytearray([sd["fill"]]) * sd["size"]
    for at, hx in sd["at"]:
        b = bytes.fromhex(hx)
        img[at:at + len(b)] = b
    return bytes(img)


def parents(driver):
    """{set: parent} from ksys573.cpp's GAME() lines ('0' = no parent)."""
    src = open(driver, encoding="utf-8", errors="replace").read()
    out = {}
    for m in re.finditer(r'^GAME\(\s*\d+\s*,\s*(\w+)\s*,\s*(\w+)\s*,', src, re.M):
        out[m.group(1)] = m.group(2)
    if not out:
        die(f"no GAME() lines in {driver}")
    return out


def ddrsbm_sets(driver):
    """The sets whose machine config turns on the DDR Solo Bass Mix MP3 scheme:
    ksys573.cpp GAME(year, set, parent, MACHINE, ...) where MACHINE's body -- or a
    config it builds on, e.g. ddrsbm() calls k573d(config) -- calls
    set_ddrsbm_fpga(true) (k573dio -> k573fpga is_ddrsbm_fpga: decrypt_ddrsbm,
    key3 = 0, its own counter). MiSTer_System573 sends it to the core per title."""
    src = open(driver, encoding="utf-8", errors="replace").read()
    bodies = {}
    for m in re.finditer(r'^void\s+ksys573_state::(\w+)\(machine_config\s*&config\)\s*\{', src, re.M):
        depth, i = 1, m.end()
        while depth and i < len(src):
            depth += {"{": 1, "}": -1}.get(src[i], 0)
            i += 1
        bodies[m.group(1)] = src[m.end():i]

    def on(name, seen=()):
        b = bodies.get(name, "")
        if re.search(r'set_ddrsbm_fpga\(\s*true\s*\)', b):
            return True
        return any(on(c, seen + (name,)) for c in re.findall(r'\b(\w+)\(config\)', b)
                   if c not in seen and c != name)

    out = set()
    for m in re.finditer(r'^GAME\(\s*\d+\s*,\s*(\w+)\s*,\s*\w+\s*,\s*(\w+)\s*,', src, re.M):
        if on(m.group(2)):
            out.add(m.group(1))
    if not bodies:
        die("no machine configs found in the driver")
    return out


def eamuse_discs(driver):
    """{set: (disc, sha1)}: the e-Amusement song data disc of a set (the driver marks it
    "e-Amusement song data installer for HDD, requires NPU"). The "[e-Amusement data]"
    launchers name it <set>_eamuse.chd. It is optional, so the stager's table, which
    asks for every file of a title, does not list it. Only the sets s573_eamuse.c has a
    drive for: the Asian pcnfrk9m / pcnfrk10m have such discs too, but their programs are
    not in s573_flashpatch.c, so the songs would install and never be listed."""
    drives = set(re.findall(r'\{ "(\w+)",', open(os.path.join(ROOT, "support", "s573", "s573_eamuse.c"), encoding="utf-8").read()))
    src = open(driver, encoding="utf-8", errors="replace").read()
    out = {}
    for m in re.finditer(r'ROM_START\(\s*(\w+)\s*\)(.*?)ROM_END', src, re.S):
        for d in re.finditer(r'"(\w+)",\s*0,\s*(?:BAD_DUMP\s+)?SHA1\(([0-9a-f]{40})\)\s*\)\s*//[^\n]*e-Amusement song data installer', m.group(2)):
            if m.group(1) not in drives:
                continue
            if m.group(1) in out:
                die(f"{m.group(1)}: two e-Amusement data discs")
            out[m.group(1)] = (d.group(1), d.group(2))
    return out


def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def generate(driver):
    T = stager_table()
    par = parents(driver)
    sbm = ddrsbm_sets(driver)
    eam = eamuse_discs(driver)
    roms = sorted(T["roms"])
    ridx = {k: i for i, k in enumerate(roms)}
    L = []
    w = L.append
    w("/* GENERATED by tools/gen_s573_resolve.py from tools/s573_stage.py's TABLE and")
    w(" * dumps/mame573/ksys573.cpp (GAME() parents). Do not edit by hand. */")
    w("")
    w("static const s573_rom_t s573_roms[] = {")
    for k in roms:
        r = T["roms"][k]
        w(f'    {{ {c_str(r["set"])}, {c_str(r["name"])}, 0x{int(r["crc"], 16):08X}u, {r["size"]}u }},')
    w("};")
    w(f"#define S573_NROMS {len(roms)}")
    w(f'static const s573_rom_t s573_reader_rom = {{ {c_str(READER[0])}, {c_str(READER[1])}, 0x{READER[2]:08X}u, {READER[3]}u }};')
    w("")

    # MAME's stand-ins (s573_stage.py STANDINS): runs of bytes over a fill
    SI = stager_standins()
    runs_of = {}
    for i, sha in enumerate(sorted(SI)):
        sd = SI[sha]
        img = standin_bytes(sd)
        if hashlib.sha1(img).hexdigest() != sha or "%08x" % (zlib.crc32(img) & 0xFFFFFFFF) != sd["crc"]:
            die(f"stand-in {sha[:12]}: its bytes do not give its SHA1/CRC")
        for j, (at, hx) in enumerate(sd["at"]):
            w(f"static const uint8_t SB_{i}_{j}[] = {{ " + ", ".join(f"0x{b:02X}" for b in bytes.fromhex(hx)) + " };")
        w(f"static const s573_run_t SR_{i}[] = {{ " + ", ".join(
            f"{{ {at}u, {len(bytes.fromhex(hx))}, SB_{i}_{j} }}" for j, (at, hx) in enumerate(sd["at"])) + " };")
        runs_of[sha] = (i, len(sd["at"]))
    used = 0
    w("static const s573_standin_t s573_standins[] = {")
    for k in roms:
        r = T["roms"][k]
        sd = SI.get(r["sha1"])
        if not sd:
            continue
        if sd["size"] != r["size"] or sd["crc"] != r["crc"]:
            die(f"stand-in for {k}: size/CRC do not match the table")
        i, n = runs_of[r["sha1"]]
        w(f"    {{ {ridx[k]}, {sd['fill']}, SR_{i}, {n} }},   /* {k} */")
        used += 1
    w("};")
    w(f"#define S573_NSTANDINS {used}")
    w("")

    def ri(key):
        if key is None:
            return -1
        if key not in ridx:
            die(f"unknown ROM {key}")
        return ridx[key]

    def parts_block(name, parts):
        w(f"static const s573_part_t {name}[] = {{")
        for p in parts:
            w(f'    {{ {p["base"]}u, {p["lane"]}, {ri(p["rom"])} }},')
        w("};")

    titles = sorted(T["titles"], key=lambda t: t["set"])
    for t in titles:
        if t["set"] in eam:
            t["files"][t["set"] + "_eamuse.chd"] = {"make": "chd", "disc": eam[t["set"]][0], "sha1": eam[t["set"]][1]}
    for t in titles:
        sid = t["set"]
        for fname, r in sorted(t["files"].items()):
            cid = re.sub(r"\W", "_", f"{sid}__{fname}")
            if r["make"] == "flash":
                parts_block(f"P_{cid}", r["parts"])
            if r["make"] == "sav" and r.get("seed"):
                parts_block(f"P_{cid}", r["seed"]["parts"])
            tr = bytes.fromhex(r.get("trailer", ""))
            if tr:
                w(f"static const uint8_t T_{cid}[] = {{ " + ", ".join(f"0x{b:02X}" for b in tr) + " };")
        w(f"static const s573_file_t F_{sid}[] = {{")
        for fname, r in sorted(t["files"].items()):
            cid = re.sub(r"\W", "_", f"{sid}__{fname}")
            m = r["make"]
            if m not in MAKE:
                die(f"{sid}/{fname}: unknown recipe {m}")
            tr = bytes.fromhex(r.get("trailer", ""))
            f = {"make": MAKE[m], "rom": -1, "ds2401": -1, "game_u6": -1, "install_u6": -1,
                 "install_u1": -1, "chip_len": 0, "fill": 0, "size": 0, "parts": "0", "nparts": 0,
                 "disc": "0", "sha1": "0", "bin": "0"}
            if m == "rom":
                f["rom"] = ri(r["rom"])
                f["chip_len"] = CHIP_LEN[r["chip"]] if r.get("chip") else 0
            elif m == "zs01":
                f["rom"] = ri(r["rom"])
                f["ds2401"] = ri(r.get("ds2401"))
            elif m == "cas":
                f["game_u6"], f["install_u6"], f["install_u1"] = ri(r["game_u6"]), ri(r["install_u6"]), ri(r["install_u1"])
                f["chip_len"] = CHIP_LEN[r["install_chip"]]
            elif m == "fill":
                f["fill"], f["size"] = r["byte"], r["size"]
            elif m == "flash":
                f["fill"], f["size"] = r["fill"], r["size"]
                f["parts"], f["nparts"] = f"P_{cid}", len(r["parts"])
            elif m in ("chd", "mode1"):
                f["disc"], f["sha1"] = c_str(r["disc"]), c_str(r["sha1"])
                if m == "mode1":
                    f["bin"] = c_str(r["bin"])
            elif m == "sav":
                f["size"] = r["size"]
                if r.get("seed"):
                    sd = r["seed"]
                    f["fill"] = sd["fill"]
                    f["parts"], f["nparts"] = f"P_{cid}", len(sd["parts"])
                    f["seed_size"] = sd["size"]
            w("    { %s, %s, %d, %d, %d, %d, %d, %d, %s, %d, %d, %uu, %uu, %s, %d, %s, %s, %s }," % (
                c_str(fname), f["make"], f["rom"], f["ds2401"], f["game_u6"], f["install_u6"],
                f["install_u1"], f["chip_len"], f"T_{cid}" if tr else "0", len(tr), f["fill"],
                f["size"], f.get("seed_size", 0), f["parts"], f["nparts"], f["disc"], f["sha1"], f["bin"]))
        w("};")
    w("")
    def top(s):
        while par.get(s, "0") not in ("0", "sys573"):
            s = par[s]
        return s

    MAX_SIB = 16
    for t in titles:
        sid = t["set"]
        if sid not in par:
            die(f"{sid}: no GAME() line in the driver")
        chain, p = [sid], par[sid]
        while p and p != "0" and p != "sys573":
            chain.append(p)
            p = par.get(p, "0")
        sib = sorted(s for s in par if s not in chain and s != "sys573" and top(s) == top(sid))
        if len(sib) > MAX_SIB:
            die(f"{sid}: {len(sib)} other versions, more than the resolver keeps ({MAX_SIB})")
        t["_sib"] = sib
        if sib:
            w(f"static const char *const S_{sid}[] = {{ " + ", ".join(c_str(x) for x in sib) + " };")
    w(f"#define S573_MAX_SIB {MAX_SIB}")
    w("")
    w("static const s573_title_t s573_titles[] = {")
    for t in titles:
        sid = t["set"]
        chain = []
        p = par[sid]
        while p and p != "0" and p != "sys573":
            chain.append(p)
            p = par.get(p, "0")
        if len(chain) > 2:
            die(f"{sid}: parent chain {chain} longer than the resolver keeps")
        chain += ["0"] * (2 - len(chain))
        cp = ", ".join(c_str(c) if c != "0" else "0" for c in chain)
        sib = t.pop("_sib")
        w(f'    {{ {c_str(sid)}, {{ {cp} }}, F_{sid}, {len(t["files"])}, {1 if sid in sbm else 0}, '
          f'{f"S_{sid}" if sib else "0"}, {len(sib)} }},')
    w("};")
    w(f"#define S573_NTITLES {len(titles)}")
    return "\n".join(L) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--driver", default=os.environ.get("KSYS573", DRIVER_DEFAULT))
    a = ap.parse_args()
    text = generate(a.driver)
    if a.check:
        have = open(OUT, encoding="utf-8").read() if os.path.exists(OUT) else ""
        if have != text:
            print("gen_s573_resolve: support/s573/s573_titles.inc is STALE")
            sys.exit(1)
        print("gen_s573_resolve: up to date")
        return
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print(f"gen_s573_resolve: wrote {OUT}")


if __name__ == "__main__":
    main()
