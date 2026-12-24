-- The emulator's half of the Saturn lockstep check (tools/lockstep_bizhawk.py writes the settings above this file and
-- starts BizHawk with it; base/lockstep_vb.c is the port's half). BizHawk boots the disc through the BIOS; recording
-- starts at the first frame after the CPU runs the game's entry (LS_ANCHOR). At every frame the watched state of the
-- spec is read; when the label (the spec's counter item, the game's own frame counter) has changed, the previous
-- frame's sample is the state the labelled frame left, written as one line: "label frame word.." (hex, "-" for a word
-- outside work RAM; frame: BizHawk's frame count from power-on). LS_INPUT: {frame from power-on, BizHawk button, length}.
-- After LS_FRAMES frames past the anchor it writes LS_DONE and exits BizHawk.
local HIGH, LOW = "Work Ram High", "Work Ram Low" -- Saturnus' domains: 1 MB at 0x06000000, 1 MB at 0x00200000

local function ram(a)
  local p = a & 0x1fffffff
  if a & 3 ~= 0 then return nil end
  if (p >> 24) == 6 or (p >> 24) == 7 then return HIGH, p & 0xfffff end
  if p >= 0x00200000 and p < 0x00300000 then return LOW, p - 0x00200000 end
  return nil
end

local function r32(a)
  local d, off = ram(a)
  if not d then return nil end
  return memory.read_u32_be(off, d)
end

-- LS_FIND (tools/lockstep_bizhawk.py find): no spec; Work RAM High and Low raw at each frame of LS_FIND (power-on
-- frame counts), one file per frame: LS_OUT .. "_<frame>.bin" (high then low, 2 MB), then LS_DONE and exit.
if LS_FIND then
  client.speedmode(6400)
  local want, last = {}, 0
  for _, fr in ipairs(LS_FIND) do want[fr] = true; if fr > last then last = fr end end
  while emu.framecount() < last do
    emu.frameadvance()
    local fc = emu.framecount()
    if want[fc] then
      local o = assert(io.open(string.format("%s_%d.bin", LS_OUT, fc), "wb"))
      o:write(memory.read_bytes_as_binary_string(0, 0x100000, HIGH))
      o:write(memory.read_bytes_as_binary_string(0, 0x100000, LOW))
      o:close()
    end
  end
  local d = assert(io.open(LS_DONE, "w")); d:write("dumped " .. #LS_FIND .. " frames"); d:close()
  client.exit()
  return
end

local function parse_address(text)
  local bar = text:find("|", 1, true)
  if bar then text = text:sub(1, bar - 1) end -- the emulator's address
  local base, rest = text:match("^(%x+)(.*)$")
  if not base then return nil end
  local addr = {base = tonumber(base, 16), steps = {}}
  while #rest > 0 do
    local c = rest:sub(1, 1)
    if c == "*" then
      addr.steps[#addr.steps + 1] = "*"; rest = rest:sub(2)
    else
      local sign, num, more = rest:match("^([%+%-])(%x+)(.*)$")
      if not sign then return nil end
      addr.steps[#addr.steps + 1] = (sign == "-" and -1 or 1) * tonumber(num, 16); rest = more
    end
  end
  return addr
end

local items, counter = {}, nil
for line in io.lines(LS_SPEC) do
  local f = {}
  for w in line:gmatch("%S+") do f[#f + 1] = w end
  if #f >= 3 and f[1]:sub(1, 1) ~= "#" then
    local item = {name = f[1], words = tonumber(f[2]), flags = {}}
    for i = 4, #f do
      local g, gw, gv = f[i]:match("^if=([^:%[]+)%[?(%d*)%]?:(%x+)$")
      if g then
        for _, e in ipairs(items) do if e.name == g then item.gate = e end end
        item.gate_word, item.gate_value = tonumber(gw ~= "" and gw or "0"), tonumber(gv, 16)
      else
        item.flags[f[i]] = true
      end
    end
    if f[3] ~= "@rand" then item.addr = parse_address(f[3]) end
    items[#items + 1] = item
    if item.flags.counter then counter = item end
  end
end
assert(counter, "the spec names no counter item")

local function item_at(item)
  local a = item.addr.base
  for _, s in ipairs(item.addr.steps) do
    if s == "*" then a = r32(a); if a == nil then return nil end else a = a + s end
  end
  return a
end

local function gate_open(item)
  local g = item.gate
  if not g then return true end
  local at = g.addr and gate_open(g) and item_at(g)
  local w = at and r32(at + 4 * item.gate_word)
  return w ~= nil and w == item.gate_value
end

local function sample()
  local out = {}
  for _, item in ipairs(items) do
    local at = item.addr and gate_open(item) and item_at(item)
    for j = 0, item.words - 1 do
      local w = at and r32(at + 4 * j)
      out[#out + 1] = w and string.format("%08x", w) or "-"
    end
  end
  return out
end

-- The anchor: no execute callback on Saturnus (event.onmemoryexecute never fires there), so the game has started at the
-- first frame where its entry (LS_ANCHOR) holds code and the counter word has moved since the frame before.
local anchor_frame, last_counter = nil, nil
local function started()
  local code = r32(LS_ANCHOR)
  local c = r32(counter.addr.base)
  local moved = last_counter ~= nil and c ~= last_counter
  last_counter = c
  return code ~= nil and code ~= 0 and moved
end

-- The SMPC's clock as the frame's sample saw it: the 7 bytes of BizHawk's "SMPC RTC" domain (BCD year hi, year lo,
-- day of week and month, day, hour, minute, second), one line per written frame in LS_OUT .. ".rtc".
local function rtc()
  local b = memory.read_bytes_as_array(0, 7, "SMPC RTC")
  local out = {}
  for i = 1, 7 do out[i] = string.format("%02x", b[i]) end
  return table.concat(out)
end

client.speedmode(6400)
local f = assert(io.open(LS_OUT, "w"))
f:setvbuf("full", 1048576)
local rf = assert(io.open(LS_OUT .. ".rtc", "w"))
local prev_label, prev_sample, prev_rtc, n = nil, nil, nil, 0
while true do
  local fc = emu.framecount()
  local pad = {}
  for _, s in ipairs(LS_INPUT) do
    if fc >= s[1] and fc < s[1] + s[3] then pad["P1 " .. s[2]] = true end
  end
  joypad.set(pad)
  emu.frameadvance()
  fc = emu.framecount()
  if not anchor_frame and started() then anchor_frame = fc end
  if anchor_frame then
    n = fc - anchor_frame
    local label = r32(counter.addr.base) or 0
    if prev_label ~= nil and label ~= prev_label then
      f:write(string.format("%08x %d %s\n", prev_label, fc - 1, table.concat(prev_sample, " ")))
      rf:write(prev_rtc, "\n")
    end
    prev_label, prev_sample, prev_rtc = label, sample(), rtc()
    if n >= LS_FRAMES then break end
  end
  if fc > LS_FRAMES + 36000 then break end -- never anchored: give up
end
f:close()
rf:close()
local d = assert(io.open(LS_DONE, "w"))
d:write(anchor_frame and string.format("anchor at frame %d, %d frames past it", anchor_frame, n) or "never anchored")
d:close()
client.exit()
