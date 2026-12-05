-- DrumMania 10th Mix reference run: the 573's SIO1 bridged to msu_bridge (our unit
-- server), and the game's multisession-client state logged as it changes.
-- Env: UP, DOWN (bridge files), OUT (log), SNAPS (seconds between snapshots, 0 = none),
--      TESTAT (seconds; press TEST then, 0 = never).
local m = manager.machine
local cpu = m.devices[":maincpu"]
local sp = cpu.spaces["program"]
local out = assert(io.open(os.getenv("OUT") or "/root/m573/dm10.log", "w"))
local UP, DOWN = os.getenv("UP"), os.getenv("DOWN")
local upf = assert(io.open(UP, "ab"))
local doff = 0
local txbuf = {}
local subs = {}
local function ms() return math.floor(m.time:as_double() * 1000) end
local function P(a) return a & 0x1fffffff end
local function r8(a) return sp:read_u8(P(a)) end
local function r32(a) return sp:read_u32(P(a)) end
local function log(fmt, ...) out:write(string.format("%9.3f ", m.time:as_double()) .. string.format(fmt, ...) .. "\n"); out:flush() end

-- 573 -> unit: every byte the CPU writes to SIO1 DATA (all three mirrors; counters prove the taps work)
local ntx, nacc = 0, {}
local function txcb(offset, data, mask)
  local o = offset & 0x1fffffff
  nacc[o] = (nacc[o] or 0) + 1
  if o == 0x1f801050 and (mask & 0xff) ~= 0 then txbuf[#txbuf + 1] = string.char(data & 0xff); ntx = ntx + 1 end
  if o == 0x1f801058 or o == 0x1f80105c then if (nacc[o] or 0) < 30 then log("SIO1 write %08x = %08x mask %08x", offset, data, mask) end end
end
local nrd, nis = 0, 0
local taps = {}
local function install_taps()
  for _, t in ipairs(taps) do pcall(function() t:remove() end) end
  taps = {
    sp:install_write_tap(0x1f801040, 0x1f80105f, "sio1w", txcb),
    sp:install_write_tap(0x9f801040, 0x9f80105f, "sio1w9", txcb),
    sp:install_write_tap(0xbf801040, 0xbf80105f, "sio1wb", txcb),
    sp:install_read_tap(0x1f801040, 0x1f80105f, "sio1r", function(offset, data, mask) nrd = nrd + 1 end),
    sp:install_write_tap(0x1f801070, 0x1f801077, "istat", function(offset, data, mask) nis = nis + 1 end),
  }
end
install_taps()
-- MAME drops taps when the driver re-maps the space (seen: every count froze at ~10 s),
-- so they are re-installed every 0.5 s (removed first: no byte counted twice)
-- the driver's receive ring: ctx with [0] = 0x1f801050, [0xc] = 0x3ff, [0x10] = ctx + 0x424
local ctx = nil
local function find_ctx()
  for a = 0x80100000, 0x801ffffc, 4 do
    if r32(a) == 0x1f801050 and r32(a + 0xc) == 0x3ff and r32(a + 0x10) == ((a + 0x424) & 0xffffffff) then return a end
  end
  return nil
end
local ninj, pending = 0, ""
local function inject(s)
  if not ctx then ctx = find_ctx(); if ctx then log("SIO1 driver context at %08x", ctx) else pending = pending .. s; return end end
  s = pending .. s; pending = ""
  local wr, mask, buf = r32(ctx + 4), r32(ctx + 0xc), r32(ctx + 0x10)
  for i = 1, #s do
    sp:write_u8(P(buf + wr), s:byte(i)); wr = (wr + 1) & mask
  end
  sp:write_u32(P(ctx + 4), wr); ninj = ninj + #s
end

-- the multisession client (0x801b5858) and its users, logged on change
local C = 0x801b5858
local watch = {
  {"ready 5d7", function() return r8(C + 0x5d7) end},
  {"5d6", function() return r8(C + 0x5d6) end},
  {"5d8", function() return r8(C + 0x5d8) end},
  {"5d9", function() return r8(C + 0x5d9) end},
  {"ae9", function() return r8(C + 0xae9) end},
  {"af8..afb", function() return r32(C + 0xaf8) end},
  {"9cc/9cd", function() return r8(C + 0x9cc) * 256 + r8(C + 0x9cd) end},
  {"entries [b] 0..4", function() local s = "" for i = 0, 4 do s = s .. string.format("%02x ", r8(C + 0x589 + 15 * i + 0xb)) end return s end},
  {"entries [c,d,e] 0..4", function() local s = "" for i = 0, 4 do local b = C + 0x589 + 15 * i; s = s .. string.format("%02x%02x%02x ", r8(b + 0xc), r8(b + 0xd), r8(b + 0xe)) end return s end},
  {"5d4,5d5", function() return r8(C + 0x5d4) * 256 + r8(C + 0x5d5) end},
  {"bgm loader st/cnt", function() return r32(0x803358a0) * 65536 + (r32(0x803358ac) & 0xffff) end},
  {"load worker st,done,enq,298", function() return string.format("%d %d %d %d", r32(0x802e3b68), r32(0x802e3b6c), r32(0x802e3b70), r32(0x802e3e00)) end},
  {"test fw st", function() return r32(0x80329b88) end},
  {"mode idx", function() return r32(0x80329b94) end},
}
local prev = {}
local t_snap, t_test, snaps, testat = 0, nil, tonumber(os.getenv("SNAPS") or "30"), tonumber(os.getenv("TESTAT") or "0")
local t_stat = 0
t_tap = 0
subs.p = emu.register_periodic(function()
  local now = ms()
  -- MAME's SIO1 does not transmit here (no CTS), so the driver's transmit ring
  -- (ctx+0x14 write, +0x18 read, +0x1c mask, +0x20 buffer) is drained directly
  if not ctx and (nacc[0x1f801058] or 0) > 0 then ctx = find_ctx(); if ctx then log("SIO1 driver context at %08x", ctx) end end
  if ctx then
    local wr, rd, mk, b = r32(ctx + 0x14), r32(ctx + 0x18), r32(ctx + 0x1c), r32(ctx + 0x20)
    while rd ~= wr do txbuf[#txbuf + 1] = string.char(r8(b + rd)); rd = (rd + 1) & mk; ntx = ntx + 1 end
    sp:write_u32(P(ctx + 0x18), rd)
  end
  -- up: what the 573 sent since last time (a time record even when nothing)
  local s = table.concat(txbuf); txbuf = {}
  upf:write(string.pack("<I4I2", now, #s) .. s); upf:flush()
  -- down: what the unit sent
  local f = io.open(DOWN, "rb")
  if f then
    f:seek("set", doff)
    while true do
      local h = f:read(6); if not h or #h < 6 then break end
      local t, n = string.unpack("<I4I2", h)
      local d = f:read(n); if not d or #d < n then break end
      doff = doff + 6 + n
      inject(d)
    end
    f:close()
  end
  for _, w in ipairs(watch) do
    local ok, v = pcall(w[2])
    if ok and prev[w[1]] ~= v then prev[w[1]] = v; log("%-28s = %s", w[1], type(v) == "number" and string.format("%x", v) or tostring(v)) end
  end
  local t = m.time:as_double()
  if t - (t_tap or 0) >= 0.5 then t_tap = t; install_taps() end
  if snaps > 0 and t - t_snap >= snaps then t_snap = t; m.video:snapshot() end
  if t - t_stat >= 10 then t_stat = t; local k = "" for a, n in pairs(nacc) do k = k .. string.format(" %x:%d", a, n) end log("stat: tx %d bytes, injected %d, sio reads %d, istat writes %d, writes%s", ntx, ninj, nrd, nis, k) end
  local svc = m.ioport.ports[":IN3"].fields["Service Mode"]
  if testat > 0 then svc:set_value((t > testat and t < testat + 0.3) and 1 or 0) end
end)
log("dm10.lua armed")
