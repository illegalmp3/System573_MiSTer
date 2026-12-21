#!/usr/bin/env python3
"""Run drummania 10thMIX's own code on the hard-drive songs (needs unicorn, pycdlib).

  dm10_song_filter_emu.py drmn10m.sav d40jca02.bin

drmn10m.sav: an installed flash image. d40jca02.bin: the e-Amusement data disc as a
raw 2352 bin (chdman extractcd). Prints (1) the boot program's checksum of the flash
block the patch is in, original / patched / branch-only, from its routine 0x803029c0;
(2) how many of the 78 songs the Select Music test 0x800fca00 lets through, off line,
on line and patched. Result and meaning: docs/2026-12-14-e-amusement-network-unit-
research.md section 10. No game data is in this repo."""
import sys
import struct,io,pycdlib
from unicorn import *; from unicorn.mips_const import *
sav=open(sys.argv[1],'rb').read()
def exe(o):
    n=struct.unpack_from('<I',sav,o+0x1c)[0]; return sav[o+0x800:o+0x800+n]
main=exe(0x60000); boot=exe(0x24)
OLD=bytes.fromhex('0500401400000000'); NEW=bytes.fromhex('0500001040040000')
SITES=[0x800f074c,0x800f096c,0x800fcb28,0x800fcdec,0x800fcfb0]
def off(a): return 0x60800+a-0x80010000
def mk():
    u=Uc(UC_ARCH_MIPS,UC_MODE_MIPS32+UC_MODE_LITTLE_ENDIAN); u.mem_map(0x0,0x800000); return u
P=lambda a:a&0x7fffff
def call(u,fn,*a):
    # run in kseg0 (unicorn maps kseg0 -> physical)
    for r,v in zip((UC_MIPS_REG_A0,UC_MIPS_REG_A1,UC_MIPS_REG_A2),a): u.reg_write(r,v&0xffffffff)
    u.reg_write(UC_MIPS_REG_SP,0x807f0000); u.reg_write(UC_MIPS_REG_RA,0x807f8000)
    u.emu_start(fn,0x807f8000,count=5000000); return u.reg_read(UC_MIPS_REG_V0)
def ok(): 
    # checksum with the boot program's own routine 803029c0(out, addr, len)
    pat=bytearray(sav)
    for s in SITES:
        o=off(s); assert bytes(pat[o:o+8])==OLD,(hex(s),pat[o:o+8].hex()); pat[o:o+8]=NEW
    bad=bytearray(sav)
    for s in SITES: bad[off(s)+2:off(s)+4]=b'\0\x10'     # the naive 2-byte patch
    res=[]
    for img in (sav,pat,bad):
        u=mk(); u.mem_write(0x300000,boot); u.mem_write(0x100000,bytes(img[0x140000:0x160000])); call(u,0x803029c0,0x80200000,0x80100000,0x20000)
        res.append(u.mem_read(0x200000,4).hex())
    print('boot checksum of block 0x140000: original',res[0],' patched',res[1],' naive 2-byte patch',res[2])
    print('bytes changed outside block 0x140000:',sum(1 for i in range(len(sav)) if sav[i]!=pat[i] and not 0x140000<=i<0x160000),' total bytes changed',sum(1 for i in range(len(sav)) if sav[i]!=pat[i]))
def songs():
    q=pycdlib.PyCdlib(); q.open(sys.argv[2])
    b=io.BytesIO(); q.get_file_from_iso_fp(b,iso_path='/HD_DATA.BIN;1'); hd=b.getvalue(); ids=struct.unpack('<%dH'%(len(hd)//2),hd)[1:]
    out=[]
    for i in ids:
        b=io.BytesIO(); q.get_file_from_iso_fp(b,iso_path='/DATA8/I%04d/MI%04d.BIN;1'%(i,i)); m=bytearray(b.getvalue()); m[4]|=0x40; out.append(bytes(m))
    return sorted(out,key=lambda m:struct.unpack_from('<H',m)[0])
def filt(patched,mode,online=False,kind=0):
    u=mk(); m=bytearray(main)
    if patched:
        for s in SITES: o=s-0x80010000; assert bytes(m[o:o+8])==OLD; m[o:o+8]=NEW
    u.mem_write(0x10000,bytes(m)); S=songs()
    u.mem_write(P(0x801a8878),struct.pack('<I',len(S))); u.mem_write(P(0x801ae47c),struct.pack('<I',0x80600000)); u.mem_write(0x600000,b''.join(S))
    u.mem_write(P(0x8032ea20)+0x7fa,struct.pack('<h',mode)); u.mem_write(P(0x8032ea20)+0x7f8,struct.pack('<h',kind))
    if online: u.mem_write(P(0x801c3bf0),b'\x01'); u.mem_write(P(0x80166581),b'\x05')
    return sum(1 for i in range(len(S)) if call(u,0x800fca00,i))
if __name__=='__main__':
    ok()
    for mode in (0,1,2): print('mode',mode,'songs shown of 78: original offline',filt(0,mode),' original ONLINE',filt(0,mode,True),' patched offline',filt(1,mode))
