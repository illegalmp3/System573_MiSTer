# Host tests for the 573 HPS MP3 service core. No cross toolchain needed.
CC      ?= gcc
CFLAGS  ?= -std=gnu99 -Wall -Wextra -Wno-unused-parameter -O1 -g
SRC      = test_s573mp3_core.c ../s573mp3_core.c ../s573_descramble.c
MUTS     = S573_MUT_WROTE_MASK15 S573_MUT_FREE_MASK15 S573_MUT_APPLY_NOFLUSH \
           S573_MUT_TAIL_STRICT S573_MUT_NO_WP_GATE S573_MUT_HOLD_SKIP S573_MUT_KEEP_TAIL \
           S573_MUT_SNAC_BYTES S573_MUT_SNAC_NARROW \
           S573_MUT_B_NO_FALL_FLUSH S573_MUT_B_END_REARM S573_MUT_NO_2N1 S573_MUT_B_ODD_CREDIT S573_MUT_B_IDLE_EARLY S573_MUT_B_NO_REPRIME S573_MUT_A_EPOCH_HEUR

all: test test_logdir ctl msu npu npufs flashpatch eamuse
	./test
	./test_logdir

test_logdir: test_s573_logdir.c ../s573_logdir.c ../s573_logdir.h
	$(CC) $(CFLAGS) test_s573_logdir.c ../s573_logdir.c -o test_logdir

test: $(SRC) ../s573mp3_core.h ../s573_descramble.h
	$(CC) $(CFLAGS) $(SRC) -o test

# Each mutation restores a defect that cost a hardware session. The suite must
# go RED under every one of them; a mutation that still passes means the test
# for that defect does not exist.
mutate: $(SRC)
	@rc=0; for m in $(MUTS); do \
	  $(CC) $(CFLAGS) -D$$m $(SRC) -o test_$$m 2>/dev/null || { echo "$$m: BUILD FAIL"; rc=1; continue; }; \
	  if ./test_$$m >/dev/null 2>&1; then echo "$$m: *** STILL PASSES - not tested ***"; rc=1; \
	  else echo "$$m: RED (good)"; fi; \
	done; rm -f test_S573_MUT_*; \
	if [ $$rc -eq 0 ]; then echo "MUTATION CHECK: PASS"; else echo "MUTATION CHECK: FAIL"; fi; exit $$rc

# The per-title control layout (s573_ctl.c) and its Main side (s573ctl.cpp, Main
# stubbed). test_ctl reads the core's own "J1," list from rtl/emu.sv. Each mutation
# must turn its test RED.
CTL_MUTS    = S573_CTL_MUT_NO_XOR S573_CTL_MUT_OSD_RAW S573_CTL_MUT_TRAILER_ANY
CTLSVC_MUTS = S573_CTLSVC_MUT_NO_RELOAD S573_CTLSVC_MUT_IDX_RAW
CXX        ?= g++
EMU_SV     ?= ../../../rtl/emu.sv
CTLSVC_CC   = $(CC) $(CFLAGS) -c ../s573_ctl.c -o ctl_c.o && \
              $(CXX) -std=gnu++14 -O1 -Wall -Wextra -DS573_HOST_TEST -I..

test_ctl: test_s573_ctl.c ../s573_ctl.c ../s573_ctl.h
	$(CC) $(CFLAGS) test_s573_ctl.c ../s573_ctl.c -o $@

test_ctlsvc: test_s573ctl.cpp ../s573ctl.cpp ../s573_ctl.c ../s573_ctl.h host_ctl_stubs.h
	$(CTLSVC_CC) test_s573ctl.cpp ../s573ctl.cpp ctl_c.o -o $@

ctl: test_ctl test_ctlsvc
	./test_ctl $(EMU_SV)
	./test_ctlsvc
	@rc=0; for m in $(CTL_MUTS); do \
	  $(CC) $(CFLAGS) -D$$m test_s573_ctl.c ../s573_ctl.c -o test_$$m 2>/dev/null || { echo "$$m: BUILD FAIL"; rc=1; continue; }; \
	  if ./test_$$m $(EMU_SV) >/dev/null 2>&1; then echo "$$m: *** STILL PASSES - not tested ***"; rc=1; \
	  else echo "$$m: RED (good)"; fi; \
	done; \
	for m in $(CTLSVC_MUTS); do \
	  $(CTLSVC_CC) -D$$m test_s573ctl.cpp ../s573ctl.cpp ctl_c.o -o test_$$m 2>/dev/null || { echo "$$m: BUILD FAIL"; rc=1; continue; }; \
	  if ./test_$$m >/dev/null 2>&1; then echo "$$m: *** STILL PASSES - not tested ***"; rc=1; \
	  else echo "$$m: RED (good)"; fi; \
	done; rm -f test_S573_CTL_MUT_* test_S573_CTLSVC_MUT_*; \
	if [ $$rc -eq 0 ]; then echo "CTL MUTATION CHECK: PASS"; else echo "CTL MUTATION CHECK: FAIL"; fi; exit $$rc

# The loader simulation (see sim_loader.c): needs minimp3.h and an MP3.
MINIMP3_PATH ?= $(HOME)/minimp3/minimp3.h   # NOT "MINIMP3_H": that is the header's own include guard
MP3       ?= song.mp3
loader: sim_loader.c ../s573mp3_core.c ../s573_descramble.c
	$(CC) -std=gnu99 -O1 -g -w -DMINIMP3_PATH='"$(MINIMP3_PATH)"' sim_loader.c ../s573mp3_core.c ../s573_descramble.c -o sim_loader -lm
	./sim_loader $(MP3) 1 && ./sim_loader $(MP3) 0 && JUNK=old ./sim_loader $(MP3) 0 \
	  && PRELOAD=1 START=0x4077ea STALEWP=0x7044cc ./sim_loader $(MP3) 0

# The DDR card reader (s573_wio*.c, s573wio.cpp). Both need the board's boot ROM
# (MAME ddr3ma.zip 885a01.bin) and a DDR game's GAME.DAT (the reader program is in
# it; ddrextrm's at container offset 0x144678), neither of which is committed:
#   make wio WIO_ROM=/path/885a01.bin WIO_GAME=/path/GAME.DAT
#   test_wio_board    the board alone: the game's JVS sequence, a virtual card and
#                     (-ext) the SNAC byte engine stand-in; -slow interprets the
#                     reader program's loops instead of taking the shortcuts, so
#                     the same checks pass both ways
#   test_wio_service  the whole service with Main's thread, the board thread, the
#                     card file writer and a model of the fabric (rtl/s573_wio.v)
#   wio-red           the service test with the fabric reporting no reader: must FAIL
WIO_ROM  ?= 885a01.bin
WIO_GAME ?= GAME.DAT
WIO_SRC   = ../s573_wio.c ../s573_wio_cpu.c ../s573_wio_card.c
WIO_HDR   = ../s573_wio.h ../s573_wio_cpu.h ../s573_wio_card.h
CXX      ?= g++

test_wio_board: test_s573_wio.c $(WIO_SRC) $(WIO_HDR)
	$(CC) -std=gnu99 -O2 -Wall -Wextra test_s573_wio.c $(WIO_SRC) -o $@

wio_c.o: $(WIO_SRC) $(WIO_HDR)
	$(CC) -std=gnu99 -O2 -Wall -Wextra -c ../s573_wio.c -o wio_c.o
	$(CC) -std=gnu99 -O2 -Wall -Wextra -c ../s573_wio_cpu.c -o wio_cpu_c.o
	$(CC) -std=gnu99 -O2 -Wall -Wextra -c ../s573_wio_card.c -o wio_card_c.o

test_wio_service: test_s573wio.cpp ../s573wio.cpp host_main_stubs.h wio_c.o
	$(CXX) -std=gnu++14 -O2 -Wall -Wno-format-truncation -DS573_HOST_TEST -I.. test_s573wio.cpp ../s573wio.cpp wio_c.o wio_cpu_c.o wio_card_c.o -lpthread -o $@

test_wio_service_red: test_s573wio.cpp ../s573wio.cpp host_main_stubs.h wio_c.o
	$(CXX) -std=gnu++14 -O2 -Wall -Wno-format-truncation -DS573_HOST_TEST -DTEST_RED -I.. test_s573wio.cpp ../s573wio.cpp wio_c.o wio_cpu_c.o wio_card_c.o -lpthread -o $@

wio: test_wio_board test_wio_service
	./test_wio_board $(WIO_ROM) $(WIO_GAME)
	./test_wio_board $(WIO_ROM) $(WIO_GAME) -ext
	./test_wio_board $(WIO_ROM) $(WIO_GAME) -slow
	./test_wio_board $(WIO_ROM) $(WIO_GAME) -slow -ext
	./test_wio_service $(WIO_ROM) $(WIO_GAME)

wio-red: test_wio_service_red
	@if ./test_wio_service_red $(WIO_ROM) $(WIO_GAME) >/dev/null 2>&1; then echo "wio-red: *** PASSES with no reader -- the test tests nothing ***"; exit 1; \
	else echo "wio-red: RED (good)"; fi

clean:
	rm -f test test_logdir test_ctl test_ctlsvc ctl_c.o test_S573_MUT_* test_S573_CTL_MUT_* test_S573_CTLSVC_MUT_* sim_loader test_wio_board test_wio_service test_wio_service_red wio_c.o wio_cpu_c.o wio_card_c.o

.PHONY: all mutate loader clean wio wio-red

# The Multisession Unit's server (s573_msu.c), against the frames DrumMania 5th Mix
# sent on the test machine. msu-red: the same test with stage 1's behaviour (no
# unit answering) must fail.
test_msu: test_s573_msu.c ../s573_msu.c ../s573_msu.h
	$(CC) $(CFLAGS) test_s573_msu.c ../s573_msu.c -o $@

msu: test_msu
	./test_msu
	@$(CC) $(CFLAGS) -DMSU_TEST_RED test_s573_msu.c ../s573_msu.c -o test_msu_red; \
	if ./test_msu_red >/dev/null 2>&1; then echo "MSU_TEST_RED: *** STILL PASSES ***"; rm -f test_msu_red; exit 1; \
	else echo "MSU_TEST_RED: RED (good)"; rm -f test_msu_red; fi; \
	$(CC) $(CFLAGS) -DS573_MUT_MSU_PAUSE_CLOCK test_s573_msu.c ../s573_msu.c -o test_msu_mut; \
	if ./test_msu_mut >/dev/null 2>&1; then echo "S573_MUT_MSU_PAUSE_CLOCK: *** STILL PASSES ***"; rm -f test_msu_mut; exit 1; \
	else echo "S573_MUT_MSU_PAUSE_CLOCK: RED (good)"; rm -f test_msu_mut; fi

# The e-Amusement network unit stand-in (s573_npu.c) against a model of the slot-2
# window and the game's own driver (2026-12-14). Each mutation restores a defect
# (the last one was found by this test) and must turn it RED.
NPU_MUTS = S573_NPU_MUT_HS_ECHO S573_NPU_MUT_LINK_PLAIN S573_NPU_MUT_NO_PING S573_NPU_MUT_RESET_EATS_CTL
test_npu: test_s573_npu.c ../s573_npu.c ../s573_npu.h ../s573_npufs.c ../s573_npufs.h
	$(CC) $(CFLAGS) test_s573_npu.c ../s573_npu.c ../s573_npufs.c -o $@
npu: test_npu
	./test_npu
	@rc=0; for m in $(NPU_MUTS); do \
	  $(CC) $(CFLAGS) -D$$m test_s573_npu.c ../s573_npu.c ../s573_npufs.c -o test_$$m 2>/dev/null || { echo "$$m: BUILD FAIL"; rc=1; continue; }; \
	  if ./test_$$m >/dev/null 2>&1; then echo "$$m: *** STILL PASSES - not tested ***"; rc=1; \
	  else echo "$$m: RED (good)"; fi; rm -f test_$$m; \
	done; exit $$rc

# The network unit's hard drive in a folder (s573_npufs.c, stage 2, 2026-12-21):
# requests and replies as the unit's handlers lay them out.
NPUFS_MUTS = S573_NPUFS_MUT_BIG_ENDIAN S573_NPUFS_MUT_POSIX_FLAGS S573_NPUFS_MUT_READ_NO_DATA S573_NPUFS_MUT_ONE_DEVICE S573_NPUFS_MUT_QUIET_SHORT
test_npufs: test_s573_npufs.c ../s573_npufs.c ../s573_npufs.h
	$(CC) $(CFLAGS) test_s573_npufs.c ../s573_npufs.c -o $@
npufs: test_npufs
	./test_npufs
	@rc=0; for m in $(NPUFS_MUTS); do \
	  $(CC) $(CFLAGS) -D$$m test_s573_npufs.c ../s573_npufs.c -o test_$$m 2>/dev/null || { echo "$$m: BUILD FAIL"; rc=1; continue; }; \
	  if ./test_$$m >/dev/null 2>&1; then echo "$$m: *** STILL PASSES - not tested ***"; rc=1; \
	  else echo "$$m: RED (good)"; fi; rm -f test_$$m; \
	done; exit $$rc

# ---------------------------------------------------------------------------
# The launch-time resolver (s573_resolve.c): MiSTer_System573 makes the files a
# launcher names out of the user's MAME zip + CHD folder when they are not staged.
# test_s573_resolve.py holds it byte-equal to tools/s573_stage.py on every title,
# in eight drop-in layouts (noserial: the ZS01 serials taken out of the zips; bare: every
# MAME stand-in taken out; sibling: a ROM two versions share in one of their zips only),
# and checks a stager user's folder is left untouched.
#   make resolve [RS_ROMS="dir1 dir2"]    (needs Main's lib/ for miniz + libchdr)
#   make resolve-mutate                   each mutation must turn the test RED
MAIN_TREE ?= /root/s573build/Main_MiSTer
RS_ROMS   ?= ../../../dumps/mame573
RS_WORK   ?= /root/rs_work
RS_LAYOUTS ?= asis,flat,parent,split,merged,noserial,bare,sibling
RS_INC     = -I.. -I$(MAIN_TREE)/lib/miniz -I$(MAIN_TREE)/lib/libchdr/include -I$(MAIN_TREE)/lib/lzma -I$(MAIN_TREE)/lib/zstd/lib
RS_DFLAGS  = -DZSTD_DISABLE_ASM -D_7ZIP_ST -DHAVE_LROUND -DHAVE_STDINT_H -DHAVE_STDLIB_H -DHAVE_SYS_PARAM_H -DENABLE_64_BIT_WORDS=0 -D_FILE_OFFSET_BITS=64 -D_LARGEFILE64_SOURCE
RS_LIBSRC  = $(MAIN_TREE)/lib/miniz/miniz.c $(wildcard $(MAIN_TREE)/lib/libchdr/*.c) $(wildcard $(MAIN_TREE)/lib/lzma/*.c) \
             $(wildcard $(MAIN_TREE)/lib/zstd/lib/common/*.c) $(wildcard $(MAIN_TREE)/lib/zstd/lib/decompress/*.c)
RS_MUTS    = S573_RS_MUT_NONE S573_RS_MUT_NO_PARENT S573_RS_MUT_STAGED_LOSES S573_RS_MUT_NO_PAD S573_RS_MUT_NO_REMARRY S573_RS_MUT_NO_SERIAL \
             S573_RS_MUT_NO_STANDIN S573_RS_MUT_NO_SIBLING S573_RS_MUT_NO_DISC_HINT S573_RS_MUT_NO_NAMESAKE
RS_QUICK   = --only ddr3mj,ddr3mka,ddr4mj,ddrextrm,dsem,dsfdct,gtrfrk5m --layouts parent,merged,noserial,bare,sibling

rs_libs.a: $(RS_LIBSRC)
	rm -rf rs_obj && mkdir -p rs_obj
	cd rs_obj && $(CC) -O2 -w $(RS_DFLAGS) $(RS_INC) -c $(RS_LIBSRC)
	ar rcs $@ rs_obj/*.o

s573_rs_cli: s573_rs_cli.c ../s573_resolve.c ../s573_resolve.h ../s573_titles.inc rs_libs.a
	$(CC) -std=gnu99 -O1 -g -Wall -Wextra $(RS_DFLAGS) $(RS_INC) s573_rs_cli.c ../s573_resolve.c rs_libs.a -lz -lm -o $@

resolve: s573_rs_cli
	python3 ../../../tools/gen_s573_resolve.py --check --driver ../../../dumps/mame573/ksys573.cpp
	python3 test_s573_resolve.py --cli ./s573_rs_cli --work $(RS_WORK) --layouts $(RS_LAYOUTS) $(foreach r,$(RS_ROMS),--roms "$(r)")

resolve-mutate: rs_libs.a
	@rc=0; for m in $(RS_MUTS); do \
	  $(CC) -std=gnu99 -O1 -w -D$$m $(RS_DFLAGS) $(RS_INC) s573_rs_cli.c ../s573_resolve.c rs_libs.a -lz -lm -o rs_$$m || { echo "$$m: BUILD FAIL"; rc=1; continue; }; \
	  python3 test_s573_resolve.py --cli ./rs_$$m --work $(RS_WORK)-mut $(RS_QUICK) $(foreach r,$(RS_ROMS),--roms "$(r)") > rs_$$m.log 2>&1; t=$$?; \
	  if [ $$t -eq 0 ]; then echo "$$m: *** STILL PASSES - not tested ***"; rc=1; \
	  elif [ $$t -eq 1 ]; then echo "$$m: RED (good) -- $$(grep -c '  FAIL ' rs_$$m.log) failures, first: $$(grep -m1 '  FAIL ' rs_$$m.log | cut -c1-140)"; \
	  else echo "$$m: *** the test itself broke (exit $$t) ***"; tail -3 rs_$$m.log; rc=1; fi; rm -f rs_$$m.log; \
	done; rm -f rs_S573_RS_MUT_*; \
	if [ $$rc -eq 0 ]; then echo "RESOLVE MUTATION CHECK: PASS"; else echo "RESOLVE MUTATION CHECK: FAIL"; fi; exit $$rc

.PHONY: resolve resolve-mutate

# MODE1/2048 discs from the CHD (s573cdread.cpp, graft step 11): Main's own
# load_cue / load_chd / psx_read_cd, cut from the GRAFTED psx.cpp, must give the core
# the same TOC and sectors from the CHD as from the stager's cue/bin; RED with the
# 573 gate off (= stock Main). Needs a grafted Main tree and the discs:
#   make cdread CD_PAIRS="--pair dsem REF/dsem.cue CHDS/936eaa.chd ..."
CD_PAIRS ?=
cdread: rs_libs.a
	$(CC) -std=gnu99 -O2 -w $(RS_DFLAGS) $(RS_INC) -c ../s573_resolve.c -o rs_resolve.o
	python3 test_s573_cdread.py --main $(MAIN_TREE) --libs rs_libs.a --resolve-obj rs_resolve.o --work $(RS_WORK)-cd $(CD_PAIRS)

.PHONY: cdread

# When the e-Amusement unit is plugged in (s573_eamuse.c, 2026-12-21).
EAMUSE_MUTS = S573_EAMUSE_MUT_ALWAYS S573_EAMUSE_MUT_ANY_FOLDER
test_eamuse: test_s573_eamuse.c ../s573_eamuse.c ../s573_eamuse.h
	$(CC) $(CFLAGS) test_s573_eamuse.c ../s573_eamuse.c -o $@
eamuse: test_eamuse
	./test_eamuse
	@rc=0; for m in $(EAMUSE_MUTS); do \
	  $(CC) $(CFLAGS) -D$$m test_s573_eamuse.c ../s573_eamuse.c -o test_$$m 2>/dev/null || { echo "$$m: BUILD FAIL"; rc=1; continue; }; \
	  if ./test_$$m >/dev/null 2>&1; then echo "$$m: *** STILL PASSES - not tested ***"; rc=1; \
	  else echo "$$m: RED (good)"; fi; rm -f test_$$m; \
	done; exit $$rc
.PHONY: eamuse

# Game-program changes on the way to the core (s573_flashpatch.c, 2026-12-21).
FLASHPATCH_MUTS = S573_FLASHPATCH_MUT_NAIVE S573_FLASHPATCH_MUT_NO_UNDO
test_flashpatch: test_s573_flashpatch.c ../s573_flashpatch.c ../s573_flashpatch.h
	$(CC) $(CFLAGS) test_s573_flashpatch.c ../s573_flashpatch.c -o $@
flashpatch: test_flashpatch
	./test_flashpatch
	@rc=0; for m in $(FLASHPATCH_MUTS); do \
	  $(CC) $(CFLAGS) -D$$m test_s573_flashpatch.c ../s573_flashpatch.c -o test_$$m 2>/dev/null || { echo "$$m: BUILD FAIL"; rc=1; continue; }; \
	  if ./test_$$m >/dev/null 2>&1; then echo "$$m: *** STILL PASSES - not tested ***"; rc=1; \
	  else echo "$$m: RED (good)"; fi; rm -f test_$$m; \
	done; exit $$rc
