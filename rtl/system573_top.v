// -----------------------------------------------------------------------------
// system573_top.v - System 573 core fabric
//
// Wires the EXP1 address decoder and the 573 peripherals together. The EXP1
// master bus is brought out as ports here: in the build it is the PlayStation
// core's EXP1 port (psx_patches/0001, wired in rtl/emu.sv), in sim/ a testbench.
// This module is plain Verilog so it elaborates and simulates without the MiSTer
// sys/ framework.
//
// Verilog-2005. Released under the GNU GPL v2.
// -----------------------------------------------------------------------------
module system573_top #(
    parameter integer CLK_FREQ_HZ      = 33_868_800,
    parameter [47:0]  CART_SERIAL      = 48'h0000_0000_0001,
    // Watchdog bite time in clk cycles. psx-spx registers.md "0x1f5c0000": the
    // Konami 058232's watchdog resets the board if it is not cleared for 350-400 ms
    // (reset held ~50 ms); 350 ms at 33.8688 MHz = 11,854,080. The bite output is
    // NOT connected to the core reset in rtl/emu.sv (see the note there).
    parameter integer WDOG_TIMEOUT     = 32'd11_854_080,
    // SIM_BACKING=1 (default, iverilog): inline flash_nor BRAM (flash_wait=0).
    // 0 (Quartus/HW, set from emu.sv): 16 MB SDRAM-backed flash line buffer.
    parameter integer FLASH_SIM_BACKING = 1,
    // 1 (default, iverilog): k573dio keeps its small inline DRAM array.
    // 0 (Quartus/HW, set from emu.sv): the DIO board's 32 MiB sample RAM lives
    // in DDR3 behind the dio_mem_* channels (s573_ddram_arb client).
    parameter integer DIO_SIM_BACKING = 1
)(
    input  wire        clk,
    input  wire        rst,

    // EXP1 master (from the PS1 core / CPU)
    input  wire [23:0] exp1_addr,
    // CPU load width (psx_patches/0010: memorymux reqsize_buf). 00=lb/lbu, 01=lh/lhu,
    // 10=lw. The PSX external-bus byte/halfword load-align is UNCONDITIONAL [7:0]/[15:0]
    // (cpu.vhd) with no addr-rotate, so a byte read needs the addressed byte already in
    // exp1_rdata[7:0]. This slave is halfword-native, so we rotate by addr[0] for lb/lbu.
    input  wire [1:0]  exp1_reqsize,
    input  wire [15:0] exp1_wdata,
    input  wire        exp1_we,
    input  wire        exp1_re,
    output reg  [15:0] exp1_rdata,

    // EXP1 read wait handshake (-> psx memorymux bus_exp1_wait, psx_patches/0006).
    // High while a flash array read is stalled on its SDRAM line fill; the PSX
    // external-bus FSM holds in its read-strobe state until this drops. Always 0
    // for every non-flash EXP1 access and for flash ID reads / HITs.
    output wire        flash_wait,

    // PCMCIA slot-2 card present (OSD "573 PCMCIA Card"). 0 = empty slot: banks
    // 32-47 read 0xFFFF, matching MAME pccard_slot_device::read_memory with no card
    // device attached. Tier 1/2 titles run with this at 0.
    input  wire        card_en,
    input  wire        card_slot1,      // 1 = the card is in slot 1 (banks 16-31), see s573_flash

    // SDRAM flash line-fill port (used only when FLASH_SIM_BACKING=0; driven by
    // emu.sv's SDRAM read client into the 16 MB onboard-flash image or, when
    // flash_mem_card=1, the 32 MB PCMCIA card image).
    output wire        flash_mem_req,
    output wire [26:0] flash_mem_addr,
    output wire        flash_mem_card,
    input  wire [127:0] flash_mem_q,
    input  wire        flash_mem_ready,

    // SDRAM flash single-word WRITE-BACK port (FLASH_SIM_BACKING=0): NOR program
    // makes the onboard flash writable for a CD game's installer. emu.sv muxes this
    // into the free SDRAM ch3 writer and returns the ch3 completion on flash_wr_ack.
    output wire        flash_wr_req,
    output wire        flash_wr_busy,
    output wire [26:0] flash_wr_addr,
    output wire        flash_wr_card,
    output wire [15:0] flash_wr_data,
    input  wire        flash_wr_ack,

    // DEBUG passthrough: s573_flash trigger-state observers (HW bring-up).
    output wire [23:0] flash_dbg,

    // EXP1 read wait for a DIO-RAM b4 read miss (DIO_SIM_BACKING=0; always 0
    // otherwise). Same patch-0006 contract as flash_wait: emu.sv ORs the two
    // into the psx exp1_wait. Never asserts for writes or other offsets.
    output wire        dio_wait,

    // DIO-RAM external backing channels (DIO_SIM_BACKING=0; idle otherwise):
    // 4-phase level handshakes to emu.sv's DDR3 arbiter DIO client.
    output wire        dio_mem_rd_req,
    output wire [21:0] dio_mem_rd_addr,   // 64-bit beat index in the 32 MiB window
    input  wire [63:0] dio_mem_rd_q,
    input  wire        dio_mem_rd_ack,
    output wire        dio_mem_wr_req,
    output wire [23:0] dio_mem_wr_addr,   // 16-bit word index in the window
    output wire [15:0] dio_mem_wr_data,
    input  wire        dio_mem_wr_ack,
    // sticky DIO posted-write FIFO overflow (fault observer, never silent)
    output wire        dio_dbg_ovf,
    output wire        dio_dbg_hi_write,  // game wrote above real-board DRAM (P4b ring guard)
    output wire [47:0] dio_dbg_cnt,       // {7'b0, ram_adr[24:0], wfifo_state} (HPS STATUS 31..33)
    // MP3 descramble scheme (MAME set_ddrsbm_fpga); emu.sv ties 0 until P4
    input  wire        cfg_ddrsbm,
    input  wire [4:0]  chart_ofs_ms,   // OSD 573 Chart Offset, signed ms -> k573dio
    input  wire        mp3_model_b,    // OSD 573 MP3 Board (O[125]) -> k573dio

    // M48T58 NVRAM image load (e.g. hyperbbc 876ea.22h), streamed in at reset.
    input  wire        nvram_we,
    input  wire [12:0] nvram_addr,
    input  wire [7:0]  nvram_din,

    // M48T58 NVRAM image SAVE-BACK (hps_io ioctl upload -> config/nvram/*.nvm).
    // Read port into the timekeeper (write-port idle cycles, 1-cycle latency,
    // sav_rd_ok=0 -> the saver retries) + a "game wrote the timekeeper" strobe
    // for emu.sv's dirty flag -> ioctl_upload_req (OSD autosave request).
    input  wire [12:0] nvram_sav_addr,
    output wire [7:0]  nvram_sav_dout,
    output wire        nvram_sav_rd_ok,
    output wire        nvram_written,
    // M48T58 clock set from the host RTC (see m48t58.v set_*): BCD
    // {year, month, date, day-of-week 1..7, hours, minutes, seconds}.
    input  wire        rtc_set_valid,
    input  wire        rtc_set_stb,
    input  wire [55:0] rtc_set_data,

    // Security-cartridge image load (e.g. pnchmn2 gqa09ja.u1 / .u6), streamed in at
    // reset. cart_type selects the EEPROM model: 0 = X76F100, 1 = X76F041.
    input  wire [1:0]  sec_cart_type,
    input  wire        sec_eep_we,    // EEPROM (.u1: 548 B x76f041 / 4116 B zs01) byte write
    input  wire [12:0] sec_eep_addr,  // 13-bit covers the padded 4116-byte ZS01 .u1
    input  wire [7:0]  sec_eep_din,
    input  wire        sec_ser_we,    // DS2401 (.u6, 8-byte serial image) byte write
    input  wire [2:0]  sec_ser_addr,
    input  wire [7:0]  sec_ser_din,
    input  wire        sec_eep_zs01_only, // 1 = sec_eep_* is the ZS01 NVRAM restore, not the .u1
    // The second (INSTALL) cassette -- MAME cassxzi/cassyyi titles (s573_seccart.v).
    input  wire        sec_inst_sel,   // 1 = the install cassette is in the slot
    input  wire        sec_inst_type,  // install EEPROM: 0 = X76F100, 1 = X76F041
    input  wire        sec_ieep_we,    // install EEPROM image byte write (0..547)
    input  wire [9:0]  sec_ieep_addr,
    input  wire [7:0]  sec_ieep_din,
    input  wire        sec_iser_we,    // install cassette DS2401 serial byte write (0..7)
    input  wire [2:0]  sec_iser_addr,
    input  wire [7:0]  sec_iser_din,
    // ZS01 cassette NVRAM persistence (s573_cass_nv in emu.sv): dump port + change strobe
    input  wire [7:0]  sec_dump_addr,
    output wire [7:0]  sec_dump_data,  // 2-clock latency
    output wire        sec_nv_wr,      // 1-clock: a cassette WRITE changed persisted state

    // Board inputs (JAMMA / coins / DIP) from the MiSTer host
    input  wire [3:0]  dip_sw,
    input  wire [7:0]  p1_ctrl,
    input  wire [7:0]  p2_ctrl,
    input  wire        stage_mux_en,    // 1 = standard cab: GN845-PWB(B) stage PCBs on the
                                        // JAMMA direction bits (gn845pwbb.v); 0 = Solo cab
    input  wire [1:0]  coin_sw,
    input  wire        service_btn,
    input  wire        test_btn,
    input  wire        btn5_p1,         // JAMMA P1 BUTTON5 line, ACTIVE-LOW (idle high).
    input  wire        btn5_p2,         // JAMMA P2 BUTTON5 line, ACTIVE-LOW (idle high).
                                        //   Unused on a standard cab (JAMMA carries three
                                        //   buttons per player); on a DDR Solo cab these are
                                        //   "P1 Select L"/"P1 Select R" -- the song wheel.
    input  wire [1:0]  pcmcia_present,
    input  wire        cd_present,      // 1 = ATAPI CD drive attached; 0 = no_cdrom flash config (MAME konami573 no_cdrom)

    // ---- mounted CD-image sector stream (Feature B) ----
    // cd_image=1 routes ATAPI READ(10/12) data from a mounted CD image (via the
    // s573_cdimg reader on the MiSTer CUECHD sd-block host stream) instead of the
    // SIM-only disc[] store. The cd_* ports below are emu.sv's sd_lba1/sd_rd[1]/
    // sd_ack[1]/sd_buff_wr/sd_buff_dout (the same channel cd_top used pre-patch-0011).
    input  wire        cd_image,        // 1 = a CD image is mounted (drive READ from it)
    output wire        cd_hps_req,      // -> sd_rd[1]      (request a raw sector)
    output wire [31:0] cd_hps_lba,      // -> sd_lba1       (Main MSF-space LBA = user+150)
    input  wire        cd_hps_ack,      // <- sd_ack[1]
    input  wire        cd_hps_write,    // <- sd_buff_wr    (one 16-bit word per pulse)
    input  wire [15:0] cd_hps_data,     // <- sd_buff_dout

    // ---- mounted-disc metadata (s573_cdtoc): Main disk_t (ioctl index 251) +
    //      the img_size/2352 single-track fallback. atapi.v serves READ TOC /
    //      READ CAPACITY content from this (the GX700 CD-boot path reads both).
    input  wire        cd_ti_write,     // <- ramdownload_wr && cdinfo_download
    input  wire [8:0]  cd_ti_addr,      // <- ramdownload_wraddr[10:2] (32-bit word index)
    input  wire [31:0] cd_ti_data,      // <- ramdownload_wrdata
    input  wire        cd_img_mounted,  // <- img_mounted[1] (pulse)
    input  wire [63:0] cd_img_size,     // <- img_size (bytes; raw 2352-byte sectors)

    // ---- PSX DMA channel 5 drain of the ATAPI data phase (psx_patches/0023) ----
    // The BIOS's only sector-read data path: the ISR arms ch5 and the DMA pulls the
    // 2048-byte sector as 16-bit halfwords straight from atapi.v's prefetch register.
    output wire        atapi_dma_req,   // -> psx atapi_dmaRequest (data-phase request)
    input  wire        atapi_dma_rd,    // <- psx DMA_ATA_readEna (halfword consume)
    output wire [15:0] atapi_dma_dout,  // -> psx DMA_ATA_read

    input  wire [7:0]  adc_ch0,
    input  wire [7:0]  adc_ch1,
    input  wire [7:0]  adc_ch2,
    input  wire [7:0]  adc_ch3,

    // Board control outputs
    output wire [1:0]  coin_counter,
    output wire        audio_amp_en,
    output wire        audio_mute,
    output wire        spu_dac_en,
    output wire        dio_dac_en,      // Digital I/O 0xf4 bit 15 (1 = DAC running)
    output wire [7:0]  dio_cfg_b8,      // k573dio cfg_b8 -> CMD_573_MP3CFG word 8 [15:8]
    output wire [15:0] dio_credit_epoch, // k573dio credit_epoch -> s573_mp3_credit rebaseline
    input  wire [9:0]  dio_trace_addr,  // DIO event recorder (CMD_573_DIOTRACE; S573_DIO_TRACE)
    output wire [15:0] dio_trace_data,
    output wire [15:0] dio_trace_count,
    output wire        wdog_reset,      // watchdog bite (board reset request)
    output wire        cdrom_irq,       // ATAPI INTRQ (IRQ10)
    output wire [31:0] lamp_out,        // BEMANI Digital I/O lamp lines
    output wire [47:0] stage_dbg,       // gn845pwbb observability (HPS STATUS words 3/4/5)
    output wire [63:0] sec_dbg,         // ZS01 engine observability (HPS STATUS words 6..9)
    output wire [47:0] sec_rd_dbg,      // what the CPU READ from the cassette SDA (HPS STATUS 11..13)
    output wire [31:0] sec_emit_dbg,    // what the ZS01 DROVE on its 32 RTR edges (HPS STATUS 14..15)
    output wire [15:0] sec_cnt_dbg,     // {0x1f400004 reads, latch writes} in the window (STATUS 16)
    input  wire [7:0]  sec_trace_addr,  // cassette stimulus recorder (CMD_573_SECTRACE)
    output wire [15:0] sec_trace_data,
    output wire [15:0] sec_trace_count,
    input  wire [6:0]  stage_trace_addr,
    output wire [15:0] stage_trace_data,
    output wire [7:0]  stage_trace_count,
    input  wire        dio_mp3_ready,   // MP3 sink back-pressure (P4b HPS FIFO not-full)
    output wire [7:0]  dio_mp3_byte,    // descrambled MP3 byte stream -> MAS3507D
    output wire        dio_mp3_valid,
    // MP3 decode-counter drivers (P4b HPS minimp3 + PCM-drain transport); emu.sv
    // ties them 0 until the HPS decode service is wired -> counters read 0.
    input  wire        dio_dec_frame_sync,   // 1-cyc: one MPEG frame decoded
    input  wire        dio_dec_frame_idle,   // 1-cyc: a decode produced no frame
    input  wire        dio_pcm_sample_tick,  // 1-cyc per PCM sample drained @44100Hz

    // P4b option (c): the descramble config exported to the SPI mailbox so the
    // HPS can reproduce the fabric's byte stream. Pure fan-out of k573dio
    // registers -- nothing here feeds back into the core.
    output wire [15:0] dio_key1,
    output wire [15:0] dio_key2,
    output wire [15:0] dio_key3,
    output wire [31:0] dio_mp3_start,
    output wire [31:0] dio_mp3_end,
    output wire [15:0] dio_fpga_ctrl,     // as the HPS mirrors it (k573dio hps_ctrl: B masks bit 14 when ended)
    output wire [15:0] dio_cfg_epoch,     // ++ per re-arm (HPS re-read trigger)
    output wire [19:0] dio_gain_ll,       // MAS3507D output gain matrix (0 = mute)
    output wire [19:0] dio_gain_rr,
    output wire        dio_gain_stb,
    output wire [24:0] dio_mp3_cur_pos,   // streamer position echo
    // Frame-time profile (s573_prof.v -> STATUS words 17..23). Free-running
    // cumulative counters; the HPS diffs them per poll.
    output wire [15:0] prof_flash_k,
    output wire [15:0] prof_dio_k,
    output wire [15:0] prof_cd_k,
    output wire [15:0] prof_sectors,
    output wire [15:0] prof_frames,
    output wire [15:0] prof_ide,
    output wire [15:0] prof_exp1,

    // ---- the White I/O memory card reader (s573_wio.v) ----
    input  wire        wio_osd_en,      // OSD "573 Card Reader" resolves to On
    input  wire        wio_snac_en,     // a card slot is on SNAC
    input  wire [1:0]  wio_card_btn,    // "Card In/Out" buttons {P2, P1}
    input  wire        wio_stb,         // CMD_573_WIO words (s573_hps_ext)
    input  wire [9:0]  wio_idx,
    input  wire [15:0] wio_din,
    output wire [15:0] wio_dout,
    output wire [6:0]  wio_user_out,    // SNAC pins (emu.sv USER_OUT / USER_IN)
    input  wire [6:0]  wio_user_in,
    input  wire        wio_pad_hold,    // s573_snac_pad (emu.sv) has / is taking the cable
    output wire        wio_port_quiet,  // the card port is idle with both /SEL high

    // e-Amusement network unit in PCMCIA slot 2 (s573_npu.v): its window, carried to
    // the HPS over CMD_573_NPU (0x65). npu_attached = the HPS has plugged it in.
    input  wire        npu_stb,
    input  wire [9:0]  npu_idx,
    input  wire [15:0] npu_din,
    output wire [15:0] npu_dout,
    output wire        npu_attached
);
    wire access = exp1_we | exp1_re;

    // --- address decode ---
    wire sel_flash, sel_asic, sel_ide0, sel_ide1, sel_bankctl, sel_jvsclr;
    wire sel_idereset, sel_wdog, sel_digout, sel_rtc, sel_digio;
    wire sel_jvsdata, sel_seclatch;
    wire [3:0]  asic_off;
    wire [13:0] rtc_off;

    s573_bus u_bus (
        .addr(exp1_addr), .access(access),
        .sel_flash(sel_flash), .sel_asic(sel_asic),
        .sel_ide0(sel_ide0), .sel_ide1(sel_ide1),
        .sel_bankctl(sel_bankctl), .sel_jvsclr(sel_jvsclr),
        .sel_idereset(sel_idereset), .sel_wdog(sel_wdog),
        .sel_digout(sel_digout), .sel_rtc(sel_rtc),
        .sel_digio(sel_digio), .sel_jvsdata(sel_jvsdata),
        .sel_seclatch(sel_seclatch),
        .asic_off(asic_off), .rtc_off(rtc_off)
    );

    // --- watchdog ---
    wire wdog_kick = sel_wdog & exp1_we;
    watchdog #(.TIMEOUT_CYCLES(WDOG_TIMEOUT)) u_wdog (
        .clk(clk), .rst(rst), .kick(wdog_kick), .reset_out(wdog_reset)
    );

    // --- ADC0834 (bit-banged from the ASIC control register) ---
    wire adc_di, adc_cs_n, adc_clk, adc_do, adc_sars;
    adc0834 u_adc (
        .clk(clk), .rst(rst),
        .cs_n(adc_cs_n), .adc_clk(adc_clk), .di(adc_di),
        .do_o(adc_do), .sars(adc_sars),
        .ch0(adc_ch0), .ch1(adc_ch1), .ch2(adc_ch2), .ch3(adc_ch3)
    );

    // --- bank-switched flash / PCMCIA window + control latch ---
    wire [15:0] flash_dout;
    wire [5:0]  flash_bank;
    wire        sec_io0_dir, flash_cpld;
    wire        flash_ready;
    // exp1_addr[21:1] = the full 21-bit (2 M-word = 4 MB) window offset. The old
    // [16:1] slice exposed only 128 KB of each 4 MB bank (a real bug).
    // The e-Amusement network unit answers banks 32-47 (PCMCIA slot 2, bank-control
    // bits [5:4] = 2) while the HPS has it plugged in; the flash never sees those
    // accesses then. Unplugged, slot 2 is exactly as before (empty or the card).
    wire        npu_sel = sel_flash & npu_attached & (flash_bank[5:4] == 2'b10);
    wire [15:0] npu_rdata;
    s573_npu u_npu (
        .clk(clk), .rst(rst),
        .sel(npu_sel), .we(exp1_we), .re(exp1_re), .off(exp1_addr[5:0]),
        .wdata(exp1_wdata), .rdata(npu_rdata),
        .stb(npu_stb), .idx(npu_idx), .din(npu_din), .dout(npu_dout),
        .attached(npu_attached)
    );

    s573_flash #(.SIM_BACKING(FLASH_SIM_BACKING)) u_flash (
        .clk(clk), .rst(rst),
        .ctl_we(sel_bankctl & exp1_we), .ctl_din(exp1_wdata),
        .bank(flash_bank), .sec_io0_dir(sec_io0_dir), .cpld_sig(flash_cpld),
        .win_sel(sel_flash & ~npu_sel), .win_addr(exp1_addr[21:1]),
        .win_we(sel_flash & exp1_we & ~npu_sel), .win_din(exp1_wdata), .win_dout(flash_dout),
        .flash_ready(flash_ready),
        .card_en(card_en), .card_slot1(card_slot1),
        .flash_mem_req(flash_mem_req), .flash_mem_addr(flash_mem_addr),
        .flash_mem_card(flash_mem_card),
        .flash_mem_q(flash_mem_q), .flash_mem_ready(flash_mem_ready),
        .flash_wr_req(flash_wr_req), .flash_wr_busy(flash_wr_busy),
        .flash_wr_addr(flash_wr_addr), .flash_wr_card(flash_wr_card),
        .flash_wr_data(flash_wr_data), .flash_wr_ack(flash_wr_ack),
        .dbg_flash(flash_dbg)
    );
    // The EXP1 wait is asserted ONLY while a flash access is not ready (a missed
    // array read filling its line). For every non-flash EXP1 select and for flash
    // ID reads / line-buffer HITs flash_ready=1, so flash_wait=0 -- a stuck-high
    // wait would hang the whole 573 bus.
    assign flash_wait = sel_flash & ~flash_ready;

    // --- security cartridge (EEPROM + board DS2401) via the D0-D7 latch ---
    wire        sec_io0, sec_drdy, sec_irdy;
    wire        sec_cs_n;          // live cassette CS (latch D2), for the read-back capture
    wire        sec_rst_line;      // live cassette RST (latch D3), same
    wire        sec_scl_line, sec_sda_line, sec_ds_line;   // live latch D1/D0/D4
    wire [2:0]  sec_zs01_state;                // ZS01 framing state
    wire [15:0] asic_dout;         // s573_io read data (declared here: the capture below uses it)
    wire [7:0]  sec_rtr_edges;     // RTR falling edges the ZS01 serviced
    wire        sec_in_rtr;        // ZS01 currently shifting its response-to-reset
    wire [31:0] sec_rtr_emit;      // the bits it drove
    wire [7:0]  sec_in;
    assign dio_dbg_cnt[47:41] = 7'd0;

    s573_seccart #(.DS_SERIAL(CART_SERIAL), .DS_CLK_HZ(CLK_FREQ_HZ), .X76_TWC_CLKS(CLK_FREQ_HZ / 200)) u_seccart (
        .clk(clk), .rst(rst),
        .cart_type(sec_cart_type),
        .latch_we(sel_seclatch & exp1_we), .d_latch(exp1_wdata[7:0]),
        .io0_dir(sec_io0_dir),
        .load_eep_we(sec_eep_we), .load_eep_addr(sec_eep_addr), .load_eep_data(sec_eep_din),
        .load_ser_we(sec_ser_we), .load_ser_addr(sec_ser_addr), .load_ser_data(sec_ser_din),
        .load_eep_zs01_only(sec_eep_zs01_only),
        .inst_sel(sec_inst_sel), .inst_type(sec_inst_type),
        .load_ieep_we(sec_ieep_we), .load_ieep_addr(sec_ieep_addr), .load_ieep_data(sec_ieep_din),
        .load_iser_we(sec_iser_we), .load_iser_addr(sec_iser_addr), .load_iser_data(sec_iser_din),
        .sec_dbg(sec_dbg), .sec_cs_n(sec_cs_n), .sec_rst_line(sec_rst_line), .sec_rtr_edges(sec_rtr_edges),
        .sec_scl_line(sec_scl_line), .sec_sda_line(sec_sda_line), .sec_ds_line(sec_ds_line),
        .sec_zs01_state(sec_zs01_state),
        .sec_in_rtr(sec_in_rtr), .sec_rtr_emit(sec_rtr_emit),
        .sec_io0(sec_io0), .sec_in(sec_in), .sec_drdy(sec_drdy), .sec_irdy(sec_irdy),
        .zs01_dump_addr(sec_dump_addr), .zs01_dump_data(sec_dump_data), .zs01_nv_wr(sec_nv_wr)
    );

    // ---- cassette stimulus recorder (ddrusa ERROR 121 (3), docs 2026-09-14) ----
    // The gate lives in s573_sectrace.v now, so sim/tb_sectrace_arm.v can prove the
    // window opens on the detector probe BEFORE a bitstream is spent on it -- which
    // is the part that failed three times, not the hypothesis. See that file.
    wire        misc_rd      = sel_asic & exp1_re & (asic_off == 4'h6);
    wire        io4_rd       = sel_asic & exp1_re & (asic_off == 4'h4);
    reg         latch_we_q   = 1'b0;
    always @(posedge clk) latch_we_q <= sel_seclatch & exp1_we;
    wire        latch_wr_evt = sel_seclatch & exp1_we & ~latch_we_q;

    wire [31:0] sec_cap_bits;
    wire [7:0]  sec_cap_cnt;
    s573_sectrace u_sectrace (
        .clk(clk), .rst(rst),
        .cs_n(sec_cs_n), .rst_line(sec_rst_line),
        .scl(sec_scl_line), .sda(sec_sda_line), .ds(sec_ds_line),
        .io0_dir(sec_io0_dir), .io0(sec_io0), .cpu_bit(asic_dout[2]),
        .zs01_state(sec_zs01_state),
        .latch_wr(latch_wr_evt), .misc_rd(misc_rd), .other_rd(io4_rd),
        .trace_addr(sec_trace_addr), .trace_data(sec_trace_data),
        .trace_count(sec_trace_count),
        .cap_bits(sec_cap_bits), .cap_cnt(sec_cap_cnt), .cnt_dbg(sec_cnt_dbg)
    );

    // unchanged 4023f19 layout, so the HPS service parses it the same way
    assign sec_rd_dbg   = {sec_rtr_edges, sec_cap_cnt, sec_cap_bits};
    assign sec_emit_dbg = sec_rtr_emit;

    // --- ATAPI CD-ROM (IDE bank 0 = command block, bank 1 = control block) ---
    wire [15:0] atapi_dout;
    wire        atapi_intrq;
    wire        atapi_sel = sel_ide0 | sel_ide1;
    wire [3:0]  atapi_addr = sel_ide1 ? 4'd8 : exp1_addr[3:1];
    // CD-image sector path (Feature B): atapi.v dispatches a READ -> sec_req/sec_lba;
    // s573_cdimg fetches the raw sector from the mounted image and presents its 2048
    // user-data bytes back as the sbuf buffer that atapi.v streams to the host.
    wire        atapi_sec_req;
    wire [31:0] atapi_sec_lba;
    wire [10:0] atapi_sbuf_addr;
    wire [15:0] atapi_sbuf_q;
    wire        atapi_sec_ready;
    wire        atapi_dma_req_int;
    // disc metadata (s573_cdtoc <-> atapi)
    wire [7:0]  atapi_toc_track_count;
    wire [31:0] atapi_toc_leadout;
    wire [6:0]  atapi_toc_qtrack;
    wire [31:0] atapi_toc_qstart;
    wire        atapi_toc_qaudio;
    // ide_rst polarity: 0x1f560000 bit0 is the drive's ACTIVE-LOW reset line
    // (psx-spx / MAME konami573: write 0 = assert reset, write 1 = release).
    // The old `sel_idereset & exp1_we` reset on ANY write -- including the
    // BIOS's release-write of 1, which re-reset the drive it had just reset.
    // ONE definition drives BOTH the drive (atapi) and its sector reader (cdimg)
    // so the game's drive-reset recovery ritual resets them in lockstep -- the
    // gate-5 CDROM-timeout fix (docs/2026-07-03-gate5-red-bench.md).
    wire ide_rst = sel_idereset & exp1_we & ~exp1_wdata[0];
    atapi u_atapi (
        .clk(clk), .rst(rst), .ide_rst(ide_rst),
        .sel(atapi_sel), .addr(atapi_addr),
        .we(atapi_sel & exp1_we), .re(atapi_sel & exp1_re),
        .din(exp1_wdata), .dout(atapi_dout), .intrq(atapi_intrq),
        .cd_attached(cd_image),
        .sec_req(atapi_sec_req), .sec_lba(atapi_sec_lba),
        .sbuf_addr(atapi_sbuf_addr), .sbuf_q(atapi_sbuf_q),
        .sec_ready(atapi_sec_ready),
        .toc_track_count(atapi_toc_track_count), .toc_leadout(atapi_toc_leadout),
        .toc_qtrack(atapi_toc_qtrack), .toc_qstart(atapi_toc_qstart),
        .toc_qaudio(atapi_toc_qaudio),
        .dma_req(atapi_dma_req_int), .dma_rd(atapi_dma_rd), .dma_dout(atapi_dma_dout)
    );

    // --- frame-time profile (Tier-3 #1-#3: where the loop's time goes) ---
    wire cd_sec_busy;                       // a CD sector fetch is outstanding
    reg  cd_sec_busy_q;
    always @(posedge clk) cd_sec_busy_q <= cd_sec_busy;
    wire cd_sec_done = cd_sec_busy_q & ~cd_sec_busy;   // fetch completed
    s573_prof u_prof (
        .clk(clk), .rst(rst),
        .flash_wait(flash_wait), .dio_wait(dio_wait), .cd_busy(cd_sec_busy),
        .sec_done(cd_sec_done), .wdog_kick(wdog_kick),
        .ide_acc(sel_ide0 | sel_ide1), .exp1_acc(access),
        .prof_flash_k(prof_flash_k), .prof_dio_k(prof_dio_k), .prof_cd_k(prof_cd_k),
        .prof_sectors(prof_sectors), .prof_frames(prof_frames),
        .prof_ide(prof_ide), .prof_exp1(prof_exp1)
    );

    // --- mounted-CD-image sector reader (Feature B) ---
    s573_cdimg u_cdimg (
        .clk(clk), .rst(rst), .ide_rst(ide_rst),
        .sec_req(atapi_sec_req), .sec_lba(atapi_sec_lba),
        .sbuf_addr(atapi_sbuf_addr), .sbuf_q(atapi_sbuf_q),
        .sec_ready(atapi_sec_ready), .sec_busy(cd_sec_busy),
        .cd_req(cd_hps_req), .cd_lba(cd_hps_lba),
        .cd_ack(cd_hps_ack), .cd_wr(cd_hps_write), .cd_data(cd_hps_data)
    );

    // --- mounted-disc metadata (TOC + capacity) for the drive's READ TOC /
    //     READ CAPACITY responses: Main disk_t (ioctl 251) or img_size fallback ---
    s573_cdtoc u_cdtoc (
        .clk(clk), .rst(rst),
        .ti_write(cd_ti_write), .ti_addr(cd_ti_addr), .ti_data(cd_ti_data),
        .img_mounted(cd_img_mounted), .img_size(cd_img_size),
        .toc_track_count(atapi_toc_track_count), .toc_leadout(atapi_toc_leadout),
        .toc_qtrack(atapi_toc_qtrack), .toc_qstart(atapi_toc_qstart),
        .toc_qaudio(atapi_toc_qaudio)
    );
    // ch5 request follows the same drive-present gate as INTRQ.
    assign atapi_dma_req = cd_present ? atapi_dma_req_int : 1'b0;
    // cd_present gates the IDE read mux + INTRQ. CORRECTION (HW-verified 2026-06-03):
    // a real 573 -- even for no_cdrom flash games (gchgchmp/hyperbbc) -- carries a CR-589
    // CD-ROM on the IDE bus, and the GX700 POST "DRIVE CHECK" probes it UNCONDITIONALLY
    // (it is NOT gated by the boot-device DIP). With cd_present=0 the bus floats to 0xFFFF,
    // so STATUS reads BSY-stuck (0xFF), the BIOS's BSY-clear wait times out, and CDR reads
    // BAD -> "HARDWARE ERROR... RESET". emu.sv therefore drives cd_present=1 to present an
    // empty drive; atapi.v answers the 0xEB14 signature + IDENTIFY PACKET DEVICE (0xA1) so
    // the UNMODIFIED Konami BIOS passes CDR. (The earlier "0xFFFF makes the BIOS skip CDR"
    // claim was wrong: the BIOS does not skip it -- it fails it.)
    assign cdrom_irq = cd_present ? atapi_intrq : 1'b0;

    // --- BEMANI Digital I/O board ---
    wire [15:0] digio_dout;
    // The board DAC enable (0xf4 bit 15) gates the MP3 into the mix; in the bemani
    // model (OSD 573 MP3 Board) the MAS3507D's own mute conditions do too (B12).
    wire        dio_dac_en_raw, dio_mp3_mute_b;
    // s573_dio_trace taps (declared ahead of u_digio, which drives them)
    wire [3:0]  dio_trc_state;
    wire        dio_trc_fsync;
    wire [15:0] dio_trc_frames, dio_trc_cnt;
    wire        dio_trc_aud;
    wire [15:0] dio_fpga_ctrl_raw;      // fpga_ctrl as the game wrote it (the trace's STRM data)
    assign      dio_dac_en = dio_dac_en_raw & ~dio_mp3_mute_b;
    k573dio #(.DS_SERIAL(CART_SERIAL + 48'd1), .DS_CLK_HZ(CLK_FREQ_HZ),
              .BACKING_EXTERNAL(DIO_SIM_BACKING ? 0 : 1)) u_digio (
        .clk(clk), .rst(rst),
        .sel(sel_digio), .off(exp1_addr[7:0]),
        .we(sel_digio & exp1_we), .re(sel_digio & exp1_re),
        .din(exp1_wdata), .dout(digio_dout), .lamp(lamp_out),
        .dio_wait(dio_wait), .dac_en(dio_dac_en_raw), .mp3_mute_b(dio_mp3_mute_b), .cfg_b8(dio_cfg_b8), .credit_epoch(dio_credit_epoch),
        .trc_state(dio_trc_state), .trc_fsync(dio_trc_fsync), .trc_frames(dio_trc_frames), .trc_cnt(dio_trc_cnt), .trc_aud(dio_trc_aud), .cfg_ddrsbm(cfg_ddrsbm), .chart_ofs_ms(chart_ofs_ms), .mp3_model_b(mp3_model_b),
        .mem_rd_req(dio_mem_rd_req), .mem_rd_addr(dio_mem_rd_addr),
        .mem_rd_q(dio_mem_rd_q), .mem_rd_ack(dio_mem_rd_ack),
        .mem_wr_req(dio_mem_wr_req), .mem_wr_addr(dio_mem_wr_addr),
        .mem_wr_data(dio_mem_wr_data), .mem_wr_ack(dio_mem_wr_ack),
        .dbg_wfifo_ovf(dio_dbg_ovf),
        .dbg_dio_hi_write(dio_dbg_hi_write),
        .dbg_wfifo_state(dio_dbg_cnt[15:0]), .dbg_ram_adr(dio_dbg_cnt[40:16]),
        // P4b option (c): the descramble config the HPS mirrors, plus its
        // epoch and the position echo. Previously all left open.
        .crypto_key1(dio_key1), .crypto_key2(dio_key2), .crypto_key3(dio_key3),
        .mp3_start(dio_mp3_start), .mp3_end(dio_mp3_end),
        .fpga_ctrl(dio_fpga_ctrl_raw), .network_id(), .hps_ctrl(dio_fpga_ctrl),
        .cfg_epoch(dio_cfg_epoch), .mp3_cur_pos(dio_mp3_cur_pos),
        .gain_ll(dio_gain_ll), .gain_rr(dio_gain_rr), .gain_stb(dio_gain_stb),
        .mp3_out_ready(dio_mp3_ready),
        .mp3_out_byte(dio_mp3_byte), .mp3_out_valid(dio_mp3_valid),
        .dec_frame_sync(dio_dec_frame_sync), .dec_frame_idle(dio_dec_frame_idle),
        .pcm_sample_tick(dio_pcm_sample_tick)
    );

    // --- DIO event recorder (debug probe, off unless S573_DIO_TRACE) ---
`ifdef S573_DIO_TRACE
    s573_dio_trace #(.CLK_HZ(CLK_FREQ_HZ)) u_dio_trace (
        .clk(clk), .rst(rst),
        .sel(sel_digio), .off(exp1_addr[7:0]), .we(sel_digio & exp1_we), .re(sel_digio & exp1_re),
        .din(exp1_wdata), .dout(digio_dout),
        .state(dio_trc_state), .fsync(dio_trc_fsync), .frames(dio_trc_frames), .cnt_lo(dio_trc_cnt), .aud(dio_trc_aud),
        .fpga_ctrl(dio_fpga_ctrl_raw),
        .rd_addr(dio_trace_addr), .rd_data(dio_trace_data), .count(dio_trace_count)
    );
`else
    assign dio_trace_data  = 16'd0;
    assign dio_trace_count = 16'd0;
`endif

    // --- M48T58 RTC + NVRAM ---
    wire [7:0] rtc_dout;
    m48t58 #(.CLK_FREQ_HZ(CLK_FREQ_HZ)) u_rtc (
        .clk(clk), .rst(rst),
        .addr(rtc_off[12:0]),
        .din(exp1_wdata[7:0]),
        .we(sel_rtc & exp1_we),
        .dout(rtc_dout),
        .nvram_we(nvram_we), .nvram_addr(nvram_addr), .nvram_din(nvram_din),
        .sav_addr(nvram_sav_addr), .sav_dout(nvram_sav_dout), .sav_rd_ok(nvram_sav_rd_ok),
        .set_valid(rtc_set_valid), .set_stb(rtc_set_stb), .set_data(rtc_set_data)
    );

    // Dirty strobe for the SD save-back: any game-side write into the timekeeper
    // (NVRAM array or clock registers -- both belong to the persisted 8 KB image).
    // The ioctl image LOAD (nvram_we) deliberately does NOT count: restoring the
    // .nvm at boot must not mark the content dirty.
    assign nvram_written = sel_rtc & exp1_we;

    // --- Konami ASIC I/O ---
    // GN845-PWB(B) DDR stage multiplexors (standard cabinets). The game programs
    // them over lamp lines 4/7 (stage 0) and 12/15 (stage 1) and reads the reply on
    // the JAMMA direction bits; until the boot handshake is answered a standard-cab
    // DDR stops at "STAGE PCB INITIALIZE ERROR". The mask is all-ones when idle or
    // on a Solo cab, so every other title sees its pads unchanged.
    wire [15:0] stage_mask;
    gn845pwbb u_stage (
        .clk(clk), .rst(rst), .en(stage_mux_en),
        .lamp(lamp_out), .stage_mask(stage_mask), .dbg(stage_dbg),
        .trace_addr(stage_trace_addr), .trace_data(stage_trace_data), .trace_count(stage_trace_count)
    );

    // --- JVS MCU + the card reader's card port (the reader's CPU runs on the HPS) ---
    wire        jvs_mcu_rst_n;
    wire [1:0]  jvs_status, jvs_error;
    wire        jvs_irdy, jvs_drdy, jvs_sense;
    wire [15:0] jvs_rdata;
    s573_wio #(.CLK_HZ(CLK_FREQ_HZ)) u_wio (
        .clk(clk), .rst(rst), .osd_en(wio_osd_en), .snac_en(wio_snac_en), .card_btn(wio_card_btn),
        .mcu_rst_n(jvs_mcu_rst_n),
        .jvs_wr(sel_jvsdata & exp1_we), .jvs_wdata(exp1_wdata),
        .jvs_clr(sel_jvsclr & exp1_we),
        .jvs_status(jvs_status), .jvs_error(jvs_error), .jvs_irdy(jvs_irdy),
        .jvs_drdy(jvs_drdy), .jvs_sense(jvs_sense), .jvs_rdata(jvs_rdata),
        .stb(wio_stb), .idx(wio_idx), .din(wio_din), .dout(wio_dout),
        .user_out(wio_user_out), .user_in(wio_user_in),
        .pad_hold(wio_pad_hold), .port_quiet(wio_port_quiet)
    );

    s573_io u_io (
        .clk(clk), .rst(rst),
        .sel(sel_asic), .off(asic_off),
        .we(sel_asic & exp1_we), .re(sel_asic & exp1_re),
        .din(exp1_wdata), .dout(asic_dout),
        .dip_sw(dip_sw), .p1_ctrl(p1_ctrl & stage_mask[15:8]), .p2_ctrl(p2_ctrl & stage_mask[7:0]),
        .coin_sw(coin_sw), .service_btn(service_btn), .test_btn(test_btn),
        .btn5_p1(btn5_p1), .btn5_p2(btn5_p2),
        .pcmcia_present(pcmcia_present),
        .sec_in(sec_in), .sec_io0(sec_io0),
        .sec_irdy(sec_irdy), .sec_drdy(sec_drdy),
        .adc_do(adc_do), .adc_sars(adc_sars),
        .jvs_status(jvs_status), .jvs_error(jvs_error), .jvs_irdy(jvs_irdy),
        .jvs_drdy(jvs_drdy), .jvs_sense(jvs_sense), .jvs_rdata(jvs_rdata),
        .adc_di(adc_di), .adc_cs_n(adc_cs_n), .adc_clk(adc_clk),
        .coin_counter(coin_counter),
        .audio_amp_en(audio_amp_en), .audio_mute(audio_mute),
        .spu_dac_en(spu_dac_en), .jvs_mcu_rst_n(jvs_mcu_rst_n)
    );

    // --- read data mux back to the CPU ---
    // Combinational select of the addressed peripheral's read word.
    reg [15:0] rdata_mux;
    always @(*) begin
        if (sel_asic)            rdata_mux = asic_dout;
        else if (sel_rtc)        rdata_mux = {8'h00, rtc_dout};
        else if (npu_sel)        rdata_mux = npu_rdata;
        else if (sel_flash)      rdata_mux = flash_dout;
        else if (sel_ide0 | sel_ide1) rdata_mux = cd_present ? atapi_dout : 16'hFFFF;
        else if (sel_digio)      rdata_mux = digio_dout;
        else                     rdata_mux = 16'h0000;
    end

    // EXP1 byte-lane alignment (psx_patches/0010 plumbs exp1_reqsize here).
    // This fabric is a 16-bit, HALFWORD-NATIVE slave: rdata_mux holds the halfword
    // for exp1_addr[N:1]. The PSX CPU's EXTERNAL byte/halfword load-align is an
    // UNCONDITIONAL [7:0]/[15:0] extraction (cpu.vhd ~2537/2549) -- unlike RAM it
    // does NOT re-rotate by addr[1:0], and memorymux hands the EXP1 read straight to
    // ext_data_new with no external rotate. So for a byte load (lb/lbu) the addressed
    // byte must already sit in [7:0]: select the high byte for an odd address and
    // replicate it into [7:0]. (The 700A BIOS reads the flash signature + CRC
    // BYTE-BY-BYTE; without this, odd-byte reads return the wrong byte -> sig/CRC
    // fail.) For lh/lhu/lw (reqsize != 00) pass the true halfword through unchanged so
    // ext_data_new[15:0] is correct and a word read's 2nd beat fills [31:16] normally.
    reg [15:0] exp1_rdata_aligned;
    always @(*) begin
        if (exp1_reqsize == 2'b00)                 // lb / lbu
            exp1_rdata_aligned = exp1_addr[0] ? {rdata_mux[15:8], rdata_mux[15:8]}
                                              : {rdata_mux[7:0],  rdata_mux[7:0]};
        else                                       // lh / lhu / lw
            exp1_rdata_aligned = rdata_mux;
    end

    // Registered EXP1 read data. The PlayStation memory controller's external-bus
    // FSM (PSX_MiSTer memorymux.vhd) asserts the read strobe during EXT_READ_NEXT
    // and samples the returned data one cycle later, in EXT_READ, *after* the
    // strobe has deasserted. It therefore expects a REGISTERED slave, exactly like
    // the PSX core's own EXP2/SPU/CD slaves -- a combinational read would collapse
    // to 0 the moment exp1_re drops and the FSM would capture garbage (POST hang).
    // We latch the (byte-aligned) mux while exp1_re is asserted and HOLD it
    // afterwards, rather than clearing to 0 like exp2.vhd: this fabric is driven
    // free-running on the PSX clk1x with no clock-enable, so a clear-default would
    // lose the value during the PSX core's ce gaps before the FSM's EXT_READ capture.
    always @(posedge clk) begin
        if (rst)          exp1_rdata <= 16'h0000;
        else if (exp1_re) exp1_rdata <= exp1_rdata_aligned;
    end
endmodule
