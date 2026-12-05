# DrumMania 10th Mix in MAME against our Multisession Unit server

A reference run for the unit emulation (support/s573/s573_msu.c): MAME 0.264
runs drmn10m, and dm10.lua moves the bytes of the game's SIO1 driver to and
from msu_bridge, which runs the unit server on MAME's emulated clock. MAME's
SIO1 does not transmit here (no CTS), so dm10.lua drains the driver's transmit
ring and fills its receive ring directly (driver context found by its
signature: [0] = 0x1f801050, [0xc] = 0x3ff, [0x10] = ctx + 0x424). It also logs
the game's multisession client and BGM loader as they change.

    gcc -O2 -Isupport/s573 tools/mame-msu/msu_bridge.c support/s573/s573_msu.c -o msu_bridge
    ./msu_bridge up.bin down.bin > bridge.log &
    UP=up.bin DOWN=down.bin OUT=dm10.log SNAPS=20 TESTAT=10 \
      mame drmn10m -autoboot_script tools/mame-msu/dm10.lua -video none -sound none -nothrottle ...

The flash must be installed by MAME itself (an image from our core fails the
BIOS checksum, ERROR 177: the header is tied to the board's IDs); TESTAT
presses TEST once to get past NOTE 605 after the install.
MAME drops memory taps when the driver re-maps the space, so dm10.lua
re-installs its taps every 0.5 s.
