#!/usr/bin/env python3
"""check_emu_ddrsbm.py EMU_SV - the MP3 descramble scheme is wired the way
tb_s573_ddrsbm_auto.v simulates it (2026-12-07): every cfg_ddrsbm in emu.sv comes
from s573_hps_ext's ctrl_flags[0] (set by MiSTer_System573 per title), and the OSD
option O[101] "573 MP3 Descramble" is gone. RED on the old emu.sv (status[101])."""
import re, sys

src = open(sys.argv[1], encoding="utf-8", errors="replace").read()
code = re.sub(r"//[^\n]*", "", src)              # comments may mention the old wiring
fails = []
if "MP3 Descramble" in code:
    fails.append('the OSD option "573 MP3 Descramble" is still in CONF_STR')
if re.search(r"status\[101\]", code):
    fails.append("status[101] is still referenced")
conns = re.findall(r"\.cfg_ddrsbm\s*\(([^)]*)\)", code)
if len(conns) != 2:
    fails.append(f"expected 2 .cfg_ddrsbm connections (mailbox, system573_top), found {len(conns)}")
for c in conns:
    if c.replace(" ", "") != "mp3_ctrl_flags[0]":
        fails.append(f".cfg_ddrsbm({c.strip()}) is not mp3_ctrl_flags[0]")
m = re.search(r"wire\s*\[15:0\]\s*mp3_status_flags\s*=\s*\{(.*?)\};", code, re.S)
if not m or not m.group(1).replace(" ", "").replace("\n", "").endswith("mp3_ctrl_flags[0]"):
    fails.append("mp3_status_flags bit0 (the cfg_ddrsbm echo) is not mp3_ctrl_flags[0]")
decl = code.find("wire [15:0] mp3_ctrl_flags")
first = code.find("mp3_ctrl_flags")
if decl < 0 or decl > first:
    fails.append("mp3_ctrl_flags is used before it is declared")
for f in fails:
    print("FAIL: " + f)
print("RESULT: " + ("PASS" if not fails else "FAIL"))
sys.exit(1 if fails else 0)
