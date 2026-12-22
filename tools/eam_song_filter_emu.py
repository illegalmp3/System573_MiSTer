#!/usr/bin/env python3
"""Run a game's own song filter on its hard-drive songs, original and patched
(needs unicorn, pycdlib). The four games with e-Amusement hard-drive songs:
GUITAR FREAKS 10th / 11th MIX, drummania 9th / 10thMIX.

  eam_song_filter_emu.py IMAGE DISC [--rows] [--cassette]

IMAGE: an installed flash image (.sav) or an install disc's GAME.DAT.
DISC:  the e-Amusement data disc as a raw 2352 or 2048 bin (chdman extractcd).
Every address is found by the shape of the code, so one tool serves all versions.
Prints the places to patch, the boot program's own checksums (original / patched /
branch only), and how many songs the Select Music filter lets through. --rows prints
the table rows for support/s573/s573_flashpatch.c; --cassette (GF10) adds the data installer's cassette check. Meaning and results:
docs/2026-12-14-e-amusement-network-unit-research.md sections 10 and 11.
No game data is in this repo."""
import sys, struct, io, pycdlib
from unicorn import *; from unicorn.mips_const import *
B = 0x80010000; EXE = 0x60000; CODE = EXE + 0x800
O_ON, N_ON = bytes.fromhex('0500401400000000'), bytes.fromhex('0500001040040000')
O_UN, N_UN = bytes.fromhex('010042380800e00301004230'), bytes.fromhex('020042380800e00300004230')
img = open(sys.argv[1], 'rb').read()[:0x1000000]
def exe(s, o):
    assert s[o:o+8] == b'PS-X EXE', 'no program at 0x%x: not installed?' % o
    n = struct.unpack_from('<I', s, o+0x1c)[0]; return s[o+0x800:o+0x800+n]
main = exe(img, EXE); w = struct.unpack('<%dI' % (len(main)//4), main)
ix = lambda a: (a-B)//4
jt = lambda v: (v & 0x3ffffff) << 2 | 0x80000000
off = lambda a: CODE + a - B
def start(a):
    i = ix(a) - 1
    while w[i] != 0x03e00008: i -= 1
    i += 2
    while w[i] == 0: i += 1
    return B + 4*i
def mem(a, n):                       # lui+offset pairs: (opcode, address)
    hi = {}; out = []
    for v in w[ix(a):ix(a)+n]:
        op, rs, rt, im = v >> 26, v >> 21 & 31, v >> 16 & 31, v & 0xffff
        s = im - 0x10000 if im & 0x8000 else im
        if op == 0xf: hi[rt] = im << 16
        elif rs in hi and op in (9, 0x20, 0x21, 0x23, 0x24, 0x25):
            out.append((op, hi[rs] + s & 0xffffffff))
            if op == 9: hi[rt] = hi[rs] + s & 0xffffffff
    return out
# 1. jal online; nop; bnez v0,+5; nop; jal is_hd_song; move a0,sX; bnez v0
sites = []
for k in range(len(w)-8):
    if w[k]>>26 == 3 and w[k+1] == 0 and w[k+2] == 0x14400005 and w[k+3] == 0 and w[k+4]>>26 == 3 \
       and w[k+5] & 0xfe1fffff == 0x02002021 and w[k+6]>>16 == 0x1440:
        h = ix(jt(w[k+4]))
        if any(v & 0x7ff == 0x182 and v>>26 == 0 for v in w[h:h+14]):       # srl r,r,6: flag bit 6
            sites.append((B+4*(k+2), jt(w[k]), jt(w[k+4])))
online, is_hd = sites[0][1], sites[0][2]
assert all(s[1:] == (online, is_hd) for s in sites)
sites = [s[0] for s in sites]
# 2. the unlock test: lui; addiu/lb..; srlv; xori v0,1; jr ra; andi v0,1 -- the one the filter calls last
un = [B+4*k for k in range(len(w)-3) if (w[k], w[k+1], w[k+2]) == (0x38420001, 0x03e00008, 0x30420001)]
def callers(a): return [B+4*i for i, v in enumerate(w) if v == (0x0c000000 | (a >> 2 & 0x3ffffff))]
fl = [f for f in {start(s) for s in sites}]
cand = [(u, start(u), callers(start(u))) for u in un]
cand = [c for c in cand if len(c[2]) == 1 and start(c[2][0]) in fl]
assert cand, 'no unlock test'
unlock, _, uc = min(cand, key=lambda c: c[1]); filt = start(uc[0])
places = [(off(a), O_ON, N_ON, a) for a in sites] + [(off(unlock), O_UN, N_UN, unlock)]
# 3. GF10's data installer: li v0,'A'; ...; beq v1,v0,+3 on the region's second letter, and MAME's JAB cassette says B
IN = [a for a in (B+4*k for k in range(len(w)-8)) if w[ix(a)] == 0x24020041 and w[ix(a)+4] >> 16 == 0x8223 and w[ix(a)+6] == 0x10620003]
if b'D10' in main and b'%s-%sA.' in main and b'GCD40' not in main:
    d = main.index(b'%s-%sA.'); assert len(IN) == 1
    if '--cassette' in sys.argv: places += [(off(IN[0]), bytes.fromhex('41000224'), bytes.fromhex('a3000224'), IN[0]), (off(IN[0])+0x18, bytes.fromhex('03006210'), bytes.fromhex('03000010'), IN[0]+0x18)]
places.sort()
assert all(img[o:o+len(f)] == f and o % 1024 + len(f) <= 1024 for o, f, t, a in places)
print('online %08x  is_hd_song %08x  Select Music filter %08x' % (online, is_hd, filt))
for o, f, t, a in places: print('  place %06x (%08x) %s -> %s' % (o, a, f.hex(), t.hex()))
if '--rows' in sys.argv:
    for o, f, t, a in places: print('    { XX, 0x%06x, %s },    /* 0x%08x */' % (o, 'ONLINE' if len(f) == 8 else 'UNLOCK', a))
# ---- run it
def mk():
    u = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 + UC_MODE_LITTLE_ENDIAN); u.mem_map(0, 0x800000); return u
P = lambda a: a & 0x7fffff
def call(u, fn, *a):
    for r, v in zip((UC_MIPS_REG_A0, UC_MIPS_REG_A1, UC_MIPS_REG_A2), a): u.reg_write(r, v & 0xffffffff)
    u.reg_write(UC_MIPS_REG_SP, 0x807f0000); u.reg_write(UC_MIPS_REG_RA, 0x807f8000)
    u.emu_start(fn, 0x807f8000, count=5000000); return u.reg_read(UC_MIPS_REG_V0)
def patched(s, base, which=(4, 8, 12)):
    s = bytearray(s)
    for o, f, t, a in places:
        if len(f) in which: s[o-base:o-base+len(t)] = t
    return bytes(s)
# the boot program (the same file in all these games) has its checksum at 0x803029c0
boot = exe(img, 0x24)
def bootsum(s, o):
    u = mk(); u.mem_write(0x300000, boot); u.mem_write(0x100000, s[o:o+0x20000])
    call(u, 0x803029c0, 0x80200000, 0x80100000, 0x20000); return bytes(u.mem_read(0x200000, 4)).hex()
pat = patched(img, 0)
naive = bytearray(img)
for o, f, t, a in places: naive[o:o+4] = t[:4]
for o in sorted({p[0] & ~0x1ffff for p in places}):
    a, b, c = bootsum(img, o), bootsum(pat, o), bootsum(bytes(naive), o)
    print('  boot checksum of block %06x: original %s  patched %s  first word only %s  %s' % (o, a, b, c, 'SAME' if a == b != c else 'WRONG'))
if '--cassette' in sys.argv:                     # the installer's step function up to its state switch
    f = start(IN[0]); s1 = [a for o, a in mem(f, 8) if o == 9][0]; end = IN[0] + 0x4c
    for nm, m in (('original', main), ('patched', patched(main, CODE))):
        r = []
        for letter in b'AB':
            u = mk(); u.mem_write(0x10000, m); u.mem_write(P(s1+0x580), bytes((0x4a, letter)))
            for a in (jt(w[ix(IN[0])-3]), jt(w[ix(IN[0])+10])): u.mem_write(P(a), struct.pack('<3I', 0x03e00008, 0x24020001, 0))   # disc and drive: ready
            u.reg_write(UC_MIPS_REG_SP, 0x807f0000); u.emu_start(f, end, count=1000)
            r.append('J%c: %s' % (letter, {0: 'goes on', 8: 'SECURITY CASSETTE IS WRONG'}[struct.unpack('<I', u.mem_read(P(s1+0x20), 4))[0]]))
        print('  data installer,', nm, '--', ', '.join(r))
# the songs on the e-Amusement disc, flagged as the game flags what it finds on the drive
raw = open(sys.argv[2], 'rb').read()
if raw[16*2048+1:16*2048+6] != b'CD001': raw = b''.join(raw[i*2352+16:i*2352+2064] for i in range(len(raw)//2352))
q = pycdlib.PyCdlib(); q.open_fp(io.BytesIO(raw))
def rd(n): b = io.BytesIO(); q.get_file_from_iso_fp(b, iso_path=n); return b.getvalue()
h = rd('/HD_DATA.BIN;1'); songs = []; files = {}
for i in struct.unpack('<%dH' % (len(h)//2), h)[1:]:
    m = bytearray(rd('/DATA8/I%04d/MI%04d.BIN;1' % (i, i))); m[4] |= 0x40; songs.append(bytes(m))
    files[i] = sum(1 for _ in q.list_children(iso_path='/DATA8/I%04d' % i)) - 2
songs.sort(key=lambda m: struct.unpack_from('<H', m)[0]); num = lambda m: struct.unpack_from('<H', m)[0]
name = lambda m: m[0x4c:0x5c].split(b'\0')[0].decode('ascii', 'replace')
# the variables the filter reads, from its code
jals = [jt(v) for v in w[ix(filt):ix(filt)+180] if v >> 26 == 3]
recs = [a for o, a in mem(is_hd, 12) if o == 0x23][0]; count = [a for o, a in mem(jals[1], 16) if o == 0x23][0]
base = [a for o, a in mem(filt, 8) if o == 9][0]; head = w[ix(filt):ix(filt)+30]
mode = base + [v & 0xffff for v in head if v >> 26 == 0x21][0] + (0x8000 if 0x34028000 in head[:16] else 0)
jo = [jt(v) for v in w[ix(online):ix(online)+16] if v >> 26 == 3]
use, state = mem(jo[1], 3)[-1][1], mem(jo[2], 3)[-1][1]
def shown(which, md, line=False):
    u = mk(); u.mem_write(0x10000, patched(main, CODE, which)); u.mem_write(P(count), struct.pack('<I', len(songs)))
    u.mem_write(P(recs), struct.pack('<I', 0x80700000)); u.mem_write(0x700000, b''.join(songs)); u.mem_write(P(mode), struct.pack('<h', md))
    if line: u.mem_write(P(use), b'\1'); u.mem_write(P(state), b'\5')
    return [bool(call(u, filt, i)) for i in range(len(songs))]
for md in (1, 2):
    r = [shown(*a) for a in (((), md), ((), md, True), ((8,), md), ((8, 12), md))]
    print('  mode %d, of %d songs: original off line %d, original on line %d, patched (on-line test) %d, + unlock test %d' % ((md, len(songs)) + tuple(map(sum, r))))
print('  songs only the unlock shows:', ', '.join('%d %s (%d files)' % (num(m), name(m), files[num(m)]) for m, a, b in zip(songs, r[2], r[3]) if b and not a))
print('  files per song: %s' % sorted(set(files.values())))
