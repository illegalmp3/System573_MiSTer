# e-Amusement on GF11 / DM10: the Network PCB Unit, research notes (2026-12-14)

Research only: no RTL or firmware changes, no builds. Asked for by illegalmp3 after
users asked whether the e-amusement-locked songs of GuitarFreaks 11thMIX and
drummania 10thMIX can be played on the core.

## Sources used

| Source | What it gave |
|---|---|
| MAME `ksys573.cpp` (master) | gtfrk11m / drmn10m disc regions; the network unit is commented out of both machine configs |
| MAME `bus/pccard/k573npu.cpp` | board layout (TX3927, XC2S100, DP83815, 2.5" IDE HDD, 29F400 flash); stub device only |
| NaokiS28 Konami-System-573-Documentation, `Extra Hardware/Network PCB (PWB0000100991)` | "memory mapped only", lower PCMCIA slot, own RTOS |
| `k573npu.zip` supplied by illegalmp3: `29f400.24e` | CRC32 `8dcf294b`, SHA1 `efac79e18db22c30886463ec1bc448187da7a95a` -- identical to MAME's entry |
| gtfrk11m: `d39jaa02.chd` (game), `d39jba02.chd` (e-Amusement disc), `gtfrk11m.zip` | file trees, game program, the network unit's program |
| drmn10m / pcnfrk10m: `d40jaa02.chd`, `d40jca02.chd`, `drmn10m.zip` | same checks for DM10 |
| eamold (987123879113, public domain) | the server side: modules, replies, RC5/LZSS transport |

Why `k573npu.zip` is missing from current MAME sets: no machine in `ksys573.cpp`
instantiates the device (`// KONAMI_573_NETWORK_PCB_UNIT(...)` is commented out in
gtfrk10m, gtfrk11m, drmn9m, drmn10m), so set builders have no game that needs it.
The supplied dump matches MAME byte for byte.

## 1. What is on the discs

| Disc | Song folders (`DATA8/Ixxxx`) | `HD_DATA.BIN` |
|---|---|---|
| GF11 game disc `d39jaa02` | 119 | 2 bytes, `0000` (no hard-drive songs) |
| GF11 e-Amusement disc `d39jba02` (`D39JB-A02 2004-03-19`) | 78 | 158 bytes: `0001`, then the 78 song numbers |
| DM10 game disc `d40jaa02` | 120 | -- |
| DM10 e-Amusement disc `d40jca02` (`D40JC-A02 2004-03-19`) | 78 | byte-identical to GF11's list |

The 78 folders on the e-Amusement discs appear on neither game disc. They are the
songs installed onto the network unit's hard drive -- about 40% of the library,
including GF11's own new songs 1000, 1007, 1013, 1014 and 1016. Song numbers on the
hard drive:

16 104 110 133 300 312 402 404-408 412 413 434 501-503 506 508 510 513 515 516 537
538 600 604 609 610 612 700 704 705 708 709 712 716 718 721 728 731 734 735 750 751
753 754 800 801 806-809 812-819 826 827 833 837 900 901 909 914 917 923 939 1000
1007 1013 1014 1016

So "unlock the e-amusement songs" needs the hard drive to exist, not just unlock
flags: without the network unit the game has no data for these songs at all.

Both e-Amusement discs are complete installer discs (own `PSX.EXE`, `GAME.DAT`; GF11's
also has `PCCARD1.DAT`). `PSX.EXE` and `PCCARD1.DAT` on the GF11 e-Amusement disc are
identical to the game disc's; `GAME.DAT` differs (md5 `b69ca7c1...` vs `653cfdd0...`).

## 2. How the game is built (GAME.DAT)

GAME.DAT (16 MB onboard-flash image) holds:

| Offset | Content |
|---|---|
| `0x000024` | small boot PS-X EXE (loads at `0x80300000`) |
| `0x060000` | the game: PS-X EXE, loads at `0x80010000`, size `0x134800`, entry `0x8001ea4c` |
| `0x1dbde8`-`0x221838` | the network unit's program, big-endian MIPS: one upload record `{0x80100000, 0x45a50}` + code/data (netrpc, `netfcmd.c`, `pythonfs.c`, `disk.c`, `../drv/dp83815.c`, DHCP client). Base confirmed by call targets: 2036 of 3111 `jal` targets land on function starts at this base, 370 at the next-best |

Split of responsibilities, from where the strings and code sit:

* **573 side (little-endian game program):** the e-amusement client itself --
  `httpac.c` (HTTP client, `User-Agent:EAMUSE.Httpac/1.0`, host `http://services`),
  `xrpc.c` (XML RPC incl. `xrpc_crypt`), every request the server sees
  (`pcbtracker`, `services.get`, `gamedata.dataget` / `gametop` / `gameend` / `rend` /
  `cardcheck` / `cardregist` / `autoir`, `userid.addcard`, `eemall`, `shopinf`), and
  hard-drive paths `atam0:/D39/net_id.bin`, `atam0:/stage/i%s/data_ver.bin`.
* **Network unit side:** TCP/IP, DHCP, Ethernet driver, ATA + "pythonfs" file system,
  and the `netrpc` server that runs the 573's requests. The same components are in
  the unit's own flash (`29f400.24e`: image header `KONAMI TX3927` at ROM `0x1000`,
  loads at `0x80000000`, size `0x395f0`; strings `netrpc dispatch`, `netfcmd.c`,
  `DHCP client`, `EB4G7 aging start.`, `HDD read : OK`, self-flash erase/write).

So the 573 does the e-amusement protocol (HTTP + XML + encryption) itself; the
network unit is a remote **socket + file** service. That is the line to emulate.

## 3. The 573 <-> network unit window (from the GF11 game program)

Addresses are those of the program in the e-Amusement disc's GAME.DAT. DM10's game
uses the same driver: its TX data-path routine matches GF11's byte for byte (at
`0x800751f0` in DM10's game disc program); the rest is not yet diffed. The register
meanings below are read off how the game uses them.

**Selecting it.** Bank register `0x1f500000`: bits [5:4] = flash select (routine
`0x80043944`), bits [3:0] = 4 MB bank (`0x800438bc`). The driver selects **2**
(PCMCIA slot 2) and bank **0**, so the unit appears at `0x1f000000`, and restores the
previous select/bank afterwards (`0x80074240` ... `0x8007434c`).

**Registers** (16-bit, offsets from `0x1f000000`):

| Off | Read | Write |
|---|---|---|
| `0x00` | -- | control nibble, 573 -> unit (`0x8010cd94`) |
| `0x02` | status nibble, unit -> 573 (low 4 bits; `0x8010cdb4`) | -- |
| `0x04` | -- | unit reset: 0 = hold in reset, 1 = run |
| `0x06` | board ID, low nibble must be 5 | -- |
| `0x3c` | scratch: reads back what was written (link test) | scratch |
| `0x3a` | `0x5963` when the unit is present/ready -- checked before every transfer | -- |
| `0x20` | RX data FIFO (one 16-bit word per read) | TX data FIFO |
| `0x24` | TX FIFO free space, words | -- |
| `0x26` | RX FIFO words available | -- |
| `0x30` | non-zero while a write transfer is in flight | start transfer: `0x8000 \| words` = read, `words` (bit 15 clear) = write |
| `0x32` | non-zero while a read transfer is in flight | -- |
| `0x34` | unit's TX byte pointer (what it has sent) | 573's TX byte pointer |
| `0x36` | unit's RX byte pointer (what it has consumed of ours) | 573's RX byte pointer |

Pointers are 16-bit, even, and wrap: two 64 KB byte rings, one per direction.
RX available = `rd(0x34) - my_rx`; TX free = `~(my_tx - rd(0x36)) & 0xfffe`
(`0x80074f40`, `0x80074f9c`). Reset writes 0 to `0x34`/`0x36` and sets TX credit to
`0x10000` (`0x80074eec`). Every wait has a 3-tick timeout -> error `-5`.

**Packets** over those rings (`0x80074240` send, `0x80074388` receive): 6-byte header
`{u8 type, u8 ?, u16 id, u16 length}` then the payload; payload up to `0x1100` bytes.
A non-zero type gets an id and a reply is matched to it. Handlers for unsolicited
messages are registered per type (`0x80073d9c`, table at `0x801c6a5c`, 256 entries).

**Commands** -- names from the network unit's own handlers (second pass, below): the
game's wrapper for each type sits in an ordered table (sockets `0x8013de6c`, files
`0x8013dd9c`), and the unit registers one handler per type (`0x801128ac(type, fn)` in
its program; the socket handlers each call one library function, the file handlers one
`file-operation.c` / `filesystem.c` function whose assertion text names it).

System (handlers in the unit at `0x80112ca8`...`0x80112f60`; payload fields are
little-endian from the 573, byte-swapped by the big-endian unit):

| Type | Meaning | Payload -> reply |
|---|---|---|
| `0x01` | ping | -- -> empty |
| `0x80` | write unit memory | `{u32 addr, u16 len, data}` -> empty |
| `0x81` | read unit memory | `{u32 addr, u16 len}` -> data |
| `0x82` | run code at address (replies first, waits for the reply to drain, then jumps) | `{u32 addr}` |
| `0x83` | byte sum of unit memory | `{u32 addr, u32 len}` -> sum |
| `0xfe` | reply bookkeeping (matches an id) | -- |

Sockets (BSD-style, negative error codes; the ones the game calls are confirmed from
its call sites, e.g. `socket(2,1,1)` / `socket(2,2,3)`, `connect(fd, sockaddr_in, 16)`):

| Type | Call | Game uses it |
|---|---|---|
| `0x2e` | socket | yes (TCP and UDP) |
| `0x21` | bind | -- (bind confirmed from the unit's DHCP code) |
| `0x23` | connect | yes |
| `0x2a` | send `(fd, buf, len, 0)` | yes |
| `0x28` | recv `(fd, buf, len, 0)`; -0x10 / -0x13 = nothing yet | yes |
| `0x2b` | sendto `(fd, buf, len, 0, sockaddr, 16)` | yes -- DNS queries to port 53 (`0x800358b8`) |
| `0x29` | recvfrom | yes |
| `0x2c` | setsockopt `(fd, 0xffff, 0x400 / 0x200, timeval, 8)` -- timeouts | yes |
| `0x22` | close | yes |
| `0x2f` / `0x31` / `0x33` | set IP address / subnet / gateway (named from the DHCP client's error texts `ne_set_ipAddr`, `ne_set_subNet`, `ne_set_defGate`) | -- |
| `0x30` / `0x32` / `0x34` | the matching gets (by pattern) | -- |
| `0x3a` | read a DHCP lease option `(code, buf, len)`: codes 0x101 (own address), 1 (subnet), 3 (router), 15 (domain), 6 (DNS servers), 54 (DHCP server), 42 (NTP servers) | yes, at start-up |
| `0x20`, `0x24`-`0x27`, `0x2d`, `0x35`-`0x38` | not called directly by the game; each maps to one library call in the unit (listen/accept/shutdown/getsockopt and similar by position, unconfirmed) | rarely / no |

Files (the unit's file system layer; device `atam` = ATA master, file system
"PythonFS"):

| Type | Call | Type | Call | Type | Call |
|---|---|---|---|---|---|
| `0x40` | FileSystem_Initialize | `0x47` | dopen | `0x4e` | chstat |
| `0x41` | open | `0x48` | dclose | `0x4f` | rename |
| `0x42` | close | `0x49` | dread | `0x50` | chdir |
| `0x43` | read | `0x4a` | remove | `0x51` | mount |
| `0x44` | write | `0x4b` | mkdir | `0x52` | umount |
| `0x45` | lseek | `0x4c` | rmdir | `0x53` | devctl |
| `0x46` | ioctl | `0x4d` | getstat | `0x54` | format |

All 21 have callers in the game. `getstat` fills mode, attr, size, ctime/atime/mtime,
sizeH and six private words (the unit's own `fstest` prints exactly these).

### The game reaches the server by name

The game asks the unit for its DHCP lease (type `0x3a`, incl. the DNS servers) and
resolves names itself: its UDP code next to `httpac` opens a UDP socket and sends to
port 53 (`0x800357d0`...`0x80035900`). The HTTP request to `http://services` then goes
out through connect/send/recv. So a stand-in decides where `services` points simply by what it
answers for the DNS server and the query.

## 3b. How the game brings the unit up (`0x8010c2f0`...`0x8010c530`)

1. Board ID: `0x06` low nibble must be 5.
2. Reset: `0x04` <- 0, control <- 0, short delay, `0x04` <- 1; status must read 0.
3. Nibble handshake (`0x8010c560`): control <- `3, c, f, 5, a, 0`; status must answer
   `c, 3, 0, a, 5, 0` (tables at `0x80142cfc` / `0x80142d04`), each within a timeout.
4. Wait for `0x3a == 0x5963`.
5. Link self-test (`0x8010c838`): control steps 1, 2, 3 ... and the unit must echo each
   step in status; the stages are
   * scratch register `0x3c`: write/read back `ffff ff00 00ff f0f0 0f0f cccc 3333 aaaa
     5555 1248 0000` (table `0x8001b504`);
   * ring reset, then 0x1400 bytes sent (words 0..0x9ff);
   * 0x1400 bytes received, each word must be the complement of its index;
   * packet layer start-up (`0x800735dc`); done when status reads 8.
6. **Upload** (`0x8010c680`): the game walks its own copy of the unit's program,
   records `{u32 addr, u32 size}` (big-endian) followed by `size` bytes, written with
   type `0x80` in chunks of up to 0x7f8 bytes; a record with size 0 gives the entry
   point, which is started with type `0x82`. The copy in GF11's GAME.DAT is one record:
   load `0x80100000`, size `0x45a50`, at GAME.DAT `0x1dbde8`. (Another path,
   `0x8010cb10`, takes the program from elsewhere -- not yet read.)
7. Wait for status `0xf` and `0x3a == 0x5963`, reset the rings, start the packet layer,
   control <- `0xf`, wait for the link flag.
8. Read the unit's identity with type `0x81` (`0x8010bf40`): 8 bytes at `0x80e00000`
   (the DS2401 serial number; the game turns it into a 20-character id starting
   `0140`), 6 bytes at `0x80e00008` (MAC address), 1 byte at `0x80e00010`
   (`eb4g7_hdd_exist`).

So the game uploads the unit's working program on every boot: the ROM in the unit only
has to start up, pass the link test and take the upload. A stand-in must answer steps
1-8 exactly as above; it does not have to run the uploaded program, only accept the
writes and answer any read or sum (types `0x81` / `0x83`) over them consistently.

## 4. The server side already exists

eamold implements every module the game calls for D39 (GF11) and D40 (DM10):
`services`, `posevent`, `pcbtracker`, `numbering`, `userid`, `binary`, `shopinf`,
`eemall`, `local` (gamedata) and `keepalive`, plus the HTTP transport
(`X-Eamuse-Info` RC5 encryption, `X-Compress` LZSS). Its GF11 `gamedata.dataget`
returns all five GITADOLAND areas with `hidden="31"` ("everything unlocked").

It is public domain and pure Go (SQLite via `modernc.org/sqlite`, no cgo).
Cross-compiled here for the MiSTer's CPU: `GOOS=linux GOARCH=arm GOARM=7
CGO_ENABLED=0 go build` -> 15.9 MB static ARMv7 ELF. Not yet run on a MiSTer.

Because the 573 builds the HTTP requests itself and the unit only moves bytes, a
stand-in that passes the socket calls to real Linux sockets lets the game talk to
eamold unchanged -- no re-implementation of the XML, encryption or compression.

## 5. Card readers

Per-player features (GITADOLAND progress, skill-point unlocks stored on the card --
eamold README) use magnetic card R/W units, one per player side (`MagCardMemReadImage`,
`MagCardMemWriteImage`, `PLAYER1 SIDE CARD R/W`, `CARD R/W UNIT fatal error(-n)`).
The card code (`0x80097xxx`-`0x8009bxxx`) queues `{node, command, data}` packets
through `0x8008fed8`, which looks like the JVS command queue -- not yet confirmed.
No hardware documentation found (not in MAME, NaokiS28's docs or 573in1).

## 6. Proposed design (HLE at the window)

No TX3927 emulation and no use of the network unit's own code at run time.

1. **Fabric:** when the bank register selects slot 2, decode the window registers
   above; back the two directions with small FIFOs bridged to the HPS. Expected to be
   small (a register block and two FIFOs); to be measured in a fit.
2. **MiSTer_System573:** a network-unit stand-in.
   * Ring/packet layer and the boot/system messages (memory reads such as the MAC
     address answered with fixed values).
   * File API `0x40`-`0x54` on a folder on the T7 (one "hard drive" per title).
     Filled by running the game's own installer from the e-Amusement disc, which
     MAME sets already carry (`gtfrk11m/d39jba02.chd`, `pcnfrk10m/d40jca02.chd`), so
     drag-and-drop staging holds.
   * Socket API on Linux sockets. The lease (type `0x3a`) names the stand-in as DNS
     server; DNS queries the game sends are answered by the stand-in, `services` ->
     the server's address.
   * Bring-up: steps 1-8 of section 3b (ID, handshake, link test, accept the upload,
     identity bytes with a generated DS2401 number and MAC, `hdd_exist` = 1).
3. **Server:** eamold, either bundled (started by MiSTer_System573 for these titles,
   listening on 127.0.0.1, no network needed) or run by the user on a home network.
4. **Card readers:** separate follow-up once the transport is confirmed.

The unit's firmware is needed only as documentation; users would not need
`k573npu.zip`.

## 7. Open questions, next steps

Answered in the second pass (2026-12-14): the command names, the boot handshake, the
upload of the unit's program, and how the game finds the server.

Still open:
1. Exact argument / reply byte layouts per command -- to be taken from each wrapper
   while writing the stand-in (the wrappers are short and regular).
2. PythonFS on-disk details the game may rely on (e.g. what `devctl`, `format` and
   `getstat`'s private words return); plan is to emulate at the call level on a host
   folder, so only the replies matter.
3. Time: the server's keepalive names an NTP server; the console has no clock set.
   Decide what the stand-in answers for NTP.
4. Whether the hard-drive songs are listed with no card inserted once the unit and
   server answer, or need a card (RemyWiki says the revived songs need an
   e-AMUSEMENT account).
5. How the installer disc is booted on the core (it is the "install" disc region of
   the MAME set), and the `0x8010cb10` upload path.
6. The card R/W transport (JVS or otherwise).

Proposed next step: a fabric + firmware stand-in limited to steps 1-8 of the bring-up,
proven first in an Icarus testbench that replays the game's register sequence, then on
the console with the game's own NETWORK CHECK / HDD CHECK in test mode.

Test plan once a first stand-in exists: replay the game's driver sequences in an
Icarus testbench against the window RTL; then on the console, boot the e-Amusement
disc and confirm the install writes the 78 song folders; then the game's own
NETWORK CHECK / HDD CHECK screens in test mode.

## 8. Stage 1 built (2026-12-14, branch npu-eamuse): the bring-up

Simulated, not yet built or run on the console.

| piece | file | what it does | proof |
|---|---|---|---|
| the window | `rtl/s573_npu.v` | the registers of section 3 in slot 2 (banks 32-47), two 4096-word FIFOs, the pointer pair; packets become visible only on the HPS's commit; a 573 unit reset clears the window at once and voids a racing exchange | `sim/tb_s573_npu.v` (RED under `NPU_COMMIT_PER_WORD`, `NPU_POP_EACH_CYCLE`, `NPU_RESET_NOVOID`) |
| the decode | `rtl/system573_top.v` | slot 2 goes to the window while the HPS has the unit plugged in; the flash never sees those accesses; slot-2 card detect reads "inserted" (`emu.sv`) | `tb_system573_top` part 3c (RED with the decode removed) |
| the channel | `rtl/s573_hps_ext.v` | CMD_573_NPU (0x65), the new bottom of the claimed range | `tb_s573_hps_ext` P16 |
| the unit | `support/s573/s573_npu.c` | section 3b steps 1-8; the ROM's and the program's packet server for types 0x01, 0x80-0x83; sockets/files answered -1 | `tests/test_s573_npu.c`: the game's driver ported from the disassembly, against a model of the window, four poll patterns, a game restart, no unit (RED under 4 mutations, one of them a bug this test found: a reset swallowing the handshake's first nibble) |
| model = RTL | `sim/tb_s573_npu_replay.v` | the host test's full bring-up trace (36,394 HPS words, 5,701 game reads) replayed on the RTL: every value equal | `make -C sim s573_npu_replay` |
| the glue | `support/s573/s573npu.cpp` | plugs the unit in for gtfrk11m / drmn10m when `s573mp3.debug` has `npu=1`; log lines `s573npu:` | compiled against stub headers only |

Expected on the console with `npu=1` (stage 1): the game gets through its network unit
start-up; what it does next with its socket and file requests answered "error" is the
first thing the log will show. Without `npu=1` nothing changes.

## 9. Stage 2 (2026-12-21, branch mp3-dio-2024): the hard drive in a folder

Goal set by illegalmp3: the e-Amusement-locked songs playable, by any means that
works -- accuracy to the cabinet is not required. Plan, simplest first: (1) the
unit's hard drive as a folder, filled by the game's own data install from the
e-Amusement disc; see whether the songs are offered with no server; (2) only if
not, a local stand-in for the server (eamold, or a few fixed answers); (3) a game
patch only as a last resort.

What the game does at start-up (DM10, GAME.DAT program at 0x80010000):
`mt_hd_init` (0x80055e40) calls `ebfs_initialize` (type 0x40), formats the local
`ram:80500000,9M` PythonFS, mounts `atam:` ("atam:0,4G", fs "pythonfs"), reads
devctl 2 of `atam:` into 0x20 bytes and checks it against its own format arguments
{8, 1, 1, 2, 0x4000} (GAME.DAT 0x8013971c): `{(sectors - a0) / (a1 + a2), a1, a2,
a4 >> 9}` with sectors from "4G" (4 << 21). A failed mount or a mismatch makes it
format the drive and mount again. Session 92 (stage 1, everything answered -1):
0x37, then 0x40 -> -1 ("ebfs_initialize() failed"), then 0x4d.

Request layouts, from the unit's handlers (payload offsets; all words
little-endian on the wire, the unit swaps):

| type | call | request | reply |
|---|---|---|---|
| 0x37 | (socket layer) set a 16-bit size, at least 0x400 (0x8010ea98) | u32 | 0 |
| 0x40 | FileSystem_Initialize (0x8010f19c) | u32, u32 | int |
| 0x41 | open (0x8010f25c) | name[0x100], flags, mode | int fd |
| 0x42 | close (0x8010f320) | fd | int |
| 0x43 | read (0x8010f3b4) | fd, n | int, then the data (reply 4 + n) |
| 0x44 | write (0x8010f488) | fd, n, data | int |
| 0x45 | lseek (0x8010f548) | fd, offset, whence | int |
| 0x46 | ioctl (0x8010f630) | fd, cmd, arglen, buflen, args | int, buf -- not served (-22), not seen yet |
| 0x47 / 0x48 | dopen / dclose (0x8010f820 / 0x8010f890) | name[0x100] / fd | int |
| 0x49 | dread (0x8010f924) | fd | int, iox_dirent_t (0x144): reply 0x148 |
| 0x4a / 0x4c | remove / rmdir | name[0x100] | int |
| 0x4b | mkdir (0x8010fb30) | name[0x100], mode | int |
| 0x4d | getstat (0x8010fc3c) | name[0x100] | int, iox_stat_t (0x40): reply 0x44 |
| 0x4e | chstat (0x8010fdb8) | name[0x100], stat (0x40), mask | int |
| 0x4f | rename (0x8010ff54) | old[0x100], new[0x100] | int |
| 0x50 | chdir (0x8010ffcc) | name[0x100] | int |
| 0x51 | mount (0x8011003c) | dev[0x40], arglen, fs[0x40], flag, args | int |
| 0x52 | umount (0x80110160) | name[0x40] | int |
| 0x53 | devctl (0x801101d0) | name[0x40], cmd, arglen, buflen, args | int, buf (reply 4 + buflen) |
| 0x54 | format (0x8011039c) | dev[0x40], fs[0x40], arglen, args | int |

iox_stat_t = mode, attr, size, ctime[8], atime[8], mtime[8], hisize, private[6];
mode 0x1000 = folder, 0x2000 = file (iomanX). Open flags 1/2/3, 0x100 append,
0x200 create, 0x400 truncate, 0x800 exclusive: DM10's installer opens with 0x602
(0x8011bc78). Errors are negative errno; the installer treats a getstat of -2 as
"not there yet" (0x8011ba70).

Built: `support/s573/s573_npufs.c` serves all of these from
`games/System573/<title>.hdd/` (`drmn10m.hdd`, `gtfrk11m.hdd`); a format empties
the folder and keeps the format arguments in `.npufs-format`, which mount and
devctl read back. Names lose their device prefix ("atam0:/stage/..." ->
`<folder>/stage/...`); ".." is refused. Every request except reads and writes is
logged (`s573npu: fs ...`); reads and writes are summed per file at close.
Tests: `make -C support/s573/tests npufs` (layouts and DM10's own start-up check;
RED under S573_NPUFS_MUT_BIG_ENDIAN, _POSIX_FLAGS, _READ_NO_DATA) and `npu` (a file
written and read back through the ring, the largest reply 0x1100 bytes);
`sim/s573_npu_replay` replays that trace on the RTL window.

The e-Amusement disc is booted by a second launcher with the same flash, cassette
and save as the play launcher and MAME's `pcnfrk10m/d40jca02.chd` as its disc.
Its GAME.DAT program is nearly the play disc's (two strings differ; the play disc
is dated 2004-03-25, the e-Amusement disc 2004-03-19); both hold the data
installer ("- DATA INSTALLATION MODE -", "Now installing <%04d>...", files written
as /stage/i%04d/...). Not known yet, to be read from the log: what the install
does to the flash, and whether the play disc lists the drive's songs.

### Stage 2, first run on the console (sessions 94-95, 2026-12-21)

Session 94 (e-Amusement data launcher, Boot Device = Flash ROM): the game took the
drive, formatted it, and its DATA INSTALLATION MODE wrote all 78 songs to
`/stage/iNNNN/` (14-16 files each: `iNNNNdm.dat`, `NNNN_gbk.dat`, `NNNN__bk.dat`,
`dNNNN.fcn`, `spuNNNNd.vas/.pss`, `bgmNNNN.dat/.fcn`, `freNNNN.bin`, `bindNNNN.bin`,
`miNNNN.bin`, `imgNNNN.dat`, `idxNNNN.dat`, `filelist.bin`, then `data_ver.bin`),
opening each with 0x303 and reading every file back after writing it -- read =
written for every file; 216,026 packets each way, about 30 minutes.

Session 95 (play launcher): at start-up the game formats and mounts the unit's
RAM DISK, "ram:80500000,9M" -- a second device on the unit -- before it mounts
"atam:". The stand-in had one folder for every device, so that format emptied the
drive and replaced its format record; the drive's devctl check then failed and the
game formatted the drive: the installed songs were lost. After that the game read
`game_type.bin`, listed `/D40` and `/stage`, asked for `/D40/net_id.bin` (-2, not
there) and made no other request -- no socket request at all.

Fix: each device has its own folder ("ram:" -> /tmp/s573npu-ram on the MiSTer,
anything else -> the drive), its own chdir and format record; a format closes and
empties only its own device. Bench: the start-up order of sessions 94/95 replayed
in test_s573_npufs.c (RED under S573_NPUFS_MUT_ONE_DEVICE: 5 checks fail).
Also: mount's request is fs[0x40] then dev[0x40] at 0x44 ("mount(pythonfs, atam:0,4G)").

### Second run (sessions 96-97, 2026-12-21): the drive stays installed

All 78 songs are on the drive after the install (1,229 files, 422,415,672 bytes) and
still there after the play launcher ran; no format. The play disc finds them
(`/stage/iNNNN/filelist.bin`, `data_ver.bin` for each), reads every `miNNNN.bin` into
its music table, and checks their data files again at 140 s. No socket request at all.
Select Music showed no new song.

"DEVICE 7 NOT FOUND" is not the drive: it is the magnetic card reader (`0x8008b810`
sets that line from the card-unit search `0x80099930`). With an install disc in the
drive the test is skipped and the line just says COMPLETE (`0x80055ddc` = 1).

## 10. Why the drive's songs are not listed, and the patch (2026-12-21)

Every test for listing a song (`0x800fca00`, `0x800fccc4`, `0x800fce88`; the ranking
lists `0x800f06a0`, `0x800f08e4`) has the same step:

    if (!online() && is_hd_song(n)) skip;      jal 0x80028678 / jal 0x8004f988

* `is_hd_song`: bit 6 of the music record's flags, set for all 78.
* `online`: test-menu "use e-Amusement" on, not in session play, and network state 5
  (`0x80166581`, state machine `0x8003c450`). It is a state of the MACHINE. No card or
  account is part of it.
* A second test (`0x8004fa7c`, flag bit 5 -> the ee'MALL setting and the list of songs
  a player owns, `0x800b6be4`) IS per player -- but none of the 78 has bit 5.

Run with the game's own code on the 78 records of the e-Amusement disc
(`tools/eam_song_filter_emu.py`):

| Select Music, category mode 1 or 2 | songs let through |
|---|---|
| original, off line | 0 |
| original, on line | 73 |
| patched, off line | 73 |

(In mode 0 it is 0 in all three; the other 5 records carry a flag that these modes skip
on line too.)

**The patch** (illegalmp3 asked for the songs by any means that works, accuracy not
required): the `bnez v0,+5` after `online()` becomes `beq zero,zero,+5` in the five
places. The boot program sums each 128 KB of flash per chip (`0x803029c0`: even bytes,
odd bytes) against a table, so the branch's delay slot changes from one no-op to
another (`0x00000440`) that puts both sums back: b1bfeb2d before and after; the branch
alone gives 71bed72d.

It is made in `support/s573/s573_flashpatch.c` while Main sends the .sav to the core and
undone when a block is written back, so the .sav on disk is never changed. Only with
`npu=1`, only for drmn10m.sav, only where the expected bytes are found. Tests:
`make -C support/s573/tests flashpatch` (RED: _MUT_NAIVE, _MUT_NO_UNDO).

Played on the console (session 98, 2026-12-21, aff403c): 5 of 5 places changed, songs
0600, 0827 and 0709 loaded from the drive (~4.5 s, then the MP3 over ~20 s) and played.

## 11. All four games, and the songs the service handed out (2026-12-21)

illegalmp3: the same for every GF/DM that has these songs. MAME fits the network unit in
four machine configurations: gtfrk10m, gtfrk11m, drmn9m, drmn10m.

**The stand-in needs nothing new.** The bring-up, send, receive and hard-drive start-up
code is the same in the four programs (instruction for instruction, addresses aside), so
are the drive's format arguments {8, 1, 1, 2, 0x4000} and the program uploaded to the unit
(0x45a50 bytes, md5 871877c9...). The one difference: GF11 / DM10 ask for the cabinet's
region before the bring-up, GF10 / DM9 do not.

**The songs still hidden by section 10's patch** fail a second test that has nothing to do
with being on line: a list in the program and a bit per entry, set from what the service
sent.

| game | songs on the drive | shown with section 10's patch | the rest |
|---|---|---|---|
| GF11, DM10 | 78 | 73 | 1000 YURA TUM KAHAN, 1007 Passion, 1013, 1014, 1016 -- RemyWiki: GITADOLAND unlocks, e-AMUSEMENT PASS only |
| GF10, DM9 | 36 | 30 | 506 BALALAIKA, 508 WAKE ME UP!, 900 r.p.m.RED, 909 Electric Sun, 914, 917 Funky sonic World -- RemyWiki: EX CHALLENGE unlocks, e-AMUSEMENT PASS only |

The test's end is `xori v0,v0,1; jr ra; andi v0,v0,1` (1 = locked). It becomes
`xori v0,v0,2; jr ra; andi v0,v0,0`: always "not locked", and the byte sums do not change.
Its only caller is the Select Music filter. A neighbouring test with its own list (GF10 /
DM9: 907, 905, 902, 920; GF11 / DM10: 920, 1006, 1010, 1003, 1004) is for songs that are
not on the drive and are earned by playing; it is left alone.

Places, as offsets in the .sav (GAME.DAT); found by the shape of the code, each game's own
filter then run on every record of its own disc:

| program | on-line test | unlock test | original off line / on line | patched |
|---|---|---|---|---|
| drmn10m | 140f4c 14116c 14d328 14d5ec 14d7b0 | 0b29f4 | 0 / 73 of 78 | 78 |
| gtfrk11m | 146810 146a30 1536fc 1539c0 153b84 | 0b2438 | 0 / 73 of 78 | 78 |
| gtfrk10m (as on d10jba02) | 13f758 14bf1c | 0b5d18 | 0 / 30 of 36 | 36 |
| gtfrk10m JAB (d10jab01) | 14012c 14f358 | 0b5d4c | 0 / 30 of 36 | 36 |
| drmn9ma (as on d09jca02) | 13a280 145dd8 | 0b6060 | 0 / 30 of 36 | 36 |
| drmn9m JAB (d09jab01) | 13a2e4 14881c | 0b60a4 | 0 / 30 of 36 | 36 |

Boot checksums of every changed block, from the boot program's own routine: the same before
and after in all six (`tools/eam_song_filter_emu.py IMAGE DISC` prints all of this). The
two versions of GF10 and of DM9 share a drive folder (gtfrk10m.hdd, drmn9m.hdd).

Not covered: the Asian sets pcnfrk9m / pcnfrk10m (their own data discs, d09aba02 and
d40aca02).
On the console (sessions 99-103, 2026-12-21, 685043d): GF11 and DM9 installed (936 and 576
files) and their songs play; DM10 needed no new install; GF10's installer stopped, see 12.

## 12. GF10's cassette, and when an install is safe on the disk (2026-12-21)

**SECURITY CASSETTE IS WRONG / PLEASE INSERT SECURITY CASSETTE D10-JA.** (session 103). The
cassette itself reads without an error (16 packets, CRC good). The installer's step function
(0x8010be60 in the program on d10jba02, 0x8010c87c in JAB's) compares the second letter of
the region with 'A' and nothing else. MAME's cassette for gtfrk10m (gcd10jab.u1) says JB;
MAME lists d10jba02 as the first install disc of gtfrk10ma, whose cassette is gcd10jaa.u1,
and as "install2" of gtfrk10m. The JAB program has the same check, so with that cassette no
version can install. No other code in the program tests the letter (the other callers of the
region function, 0x8010e3dc, use its third character), so playing is not affected.

Patch, both versions: `beq v1,v0,ok` -> `beq zero,zero,ok`, and the letter the branch no
longer uses, 0x41 -> 0xa3, to keep the byte sums. Run in the emulator
(`tools/eam_song_filter_emu.py ... --cassette`): original JA goes on, JB "wrong"; patched
both go on. The other games' cassettes say JA.

**After INSTALLATION COMPLETED.** The step function copies a song's files, writes
/stage/iNNNN/data_ver.bin (0x8010d144) and only after the last song's goes to the state that
draws that screen. Logs: last request 1841.0 / 1606.4 / 903.4 s, then nothing for 734 / 180 /
249 s (sessions 96, 99, 101). The flash is not written: drmn9ma.sav equals the disc's
GAME.DAT afterwards except the first page, as before. So changing the launcher right away is
safe -- the data is with Linux, which outlives the core. Cutting the power is not covered:
nothing asked Linux to write it out. Now, once the drive has been quiet for 10 s after writes
(the longest pause inside an install was 6.7 s), the firmware calls syncfs() on a thread and
shows "e-Amusement songs saved" (npufs_settled(), RED: S573_NPUFS_MUT_QUIET_SHORT).

On the console (sessions 104, 105, 2782632): GF10's installer wrote its 36 songs (431 files,
173,037,802 bytes; last request 758.5 s, drive synced 768.6 s in 13 ms, message shown by the
same code), and 0917, 0402 and 0110 loaded in full and played, 0917 being one of the unlocked
ones.

## 13. On by itself (2026-12-21)

Until here all of it needed `npu=1` in s573mp3.debug. Now the unit is plugged in when a
launch needs it (`s573_eamuse.c`): the launcher names the game's data disc, or the drive
folder holds a finished song (stage/iNNNN/data_ver.bin, the last file of each). Otherwise the
slot is empty and the program is served as it is, as for every title before. Whether the
flash is served before or after the CD is mounted depends on the launcher (after it, 6.9 s
against 5.7 s, in session 104), so the program change asks by the save's name and the launcher's items, not by
the mounted disc. `npu=0` / `npu=1` still force it.

Five `[e-Amusement data]` launchers (`tools/stage_573.py --eamuse`) name the disc
`<set>_eamuse.chd`; the launch-time resolver finds it in the MAME files by the SHA1 of the
driver's "e-Amusement song data installer" line (`tools/gen_s573_resolve.py`). It is optional:
the stager's table does not ask for it.

On the console (sessions 106-109, ca77b47, no `npu=` line): GF10 with its drive folder taken
away -- unit not plugged in, 0 changes to the program, played as before; the data launcher --
the disc found in the MAME folder, 173,037,804 bytes installed and synced, the message seen;
the normal launcher -- songs back, 0900 played (one of the unlocked ones); DM10 -- unit in,
1016 played (unlocked). DIO trace: GF11, DM9, GF10 and DM10 songs with the MP3 board's bemani
model (sessions 98-109), GF10 also with the MAME one (108).
