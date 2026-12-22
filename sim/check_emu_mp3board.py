#!/usr/bin/env python3
"""check_emu_mp3board.py EMU_SV - the OSD option "573 MP3 Board" (2026-12-21): with an
untouched OSD (status = 0) the core runs the bemani model, as the option's first entry
says; O[125], the option's bit in test builds whose first entry was MAME, is not read
(a saved setting from one must not pick a model)."""
import re, sys

src = open(sys.argv[1], encoding="utf-8", errors="replace").read()
code = re.sub(r"//[^\n]*", "", src)
fails = []
m = re.findall(r'"O\[(\d+)\],573 MP3 Board,([^,;"]+),([^,;"]+);"', code)
if len(m) != 1:
    fails.append(f"expected one 573 MP3 Board option, found {m}")
else:
    bit, first, second = m[0]
    if (first, second) != ("MAME (bemani)", "MAME"):
        fails.append(f"the entries are {first!r}, {second!r}: the first is the default")
    c = [x.replace(" ", "") for x in re.findall(r"\.mp3_model_b\s*\(([^)]*)\)", code)]
    if c != [f"~status[{bit}]"]:
        fails.append(f".mp3_model_b is {c}, not ~status[{bit}]")
    if len(re.findall(rf"status\[{bit}\]", code)) != 1:
        fails.append(f"status[{bit}] is used elsewhere too")
if re.search(r"status\[125\]|O\[125\]", code):
    fails.append("status[125] / O[125] is still used")
for f in fails:
    print("FAIL: " + f)
print("RESULT: " + ("PASS" if not fails else "FAIL"))
sys.exit(1 if fails else 0)
