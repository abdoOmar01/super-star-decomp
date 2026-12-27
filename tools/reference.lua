-- Runs in Mesen 2, started by tools/reference.py, which writes what stands before this:
-- OUT, REPLAY (list of {frames, buttons}), LAST, EVERY, FROM
local f = io.open(OUT, "wb")
local names = {B="b", Y="y", s="select", S="start", U="up", D="down", L="left", R="right", A="a", X="x", l="l", r="r"}
local frame, at, left = 0, 1, REPLAY[1] and REPLAY[1][1] or 0
local held = ""
local WORK, BATTERY = emu.memType.sa1InternalRam, emu.memType.snesSaveRam

local function memory(kind, size)
  local t = {}
  for i = 0, size - 1, 4 do t[#t + 1] = string.pack("<I4", emu.read32(i, kind, false) & 0xFFFFFFFF) end
  return table.concat(t)
end

emu.addEventCallback(function()
  local s = {b=false,y=false,select=false,start=false,up=false,down=false,left=false,right=false,a=false,x=false,l=false,r=false}
  for i = 1, #held do local n = names[held:sub(i, i)]; if n then s[n] = true end end
  emu.setInput(s, 0)
end, emu.eventType.inputPolled)

emu.addEventCallback(function()
  frame = frame + 1
  local picture = frame >= FROM and frame % EVERY == 0
  if picture then
    local size = emu.getScreenSize()
    f:write(string.pack("<I4I4I4I4", frame, 1, size.width, size.height))
    f:write(memory(WORK, 0x800), memory(BATTERY, 0x2000))
    local b, fmt = emu.getScreenBuffer(), "<" .. ("I4"):rep(128)
    for i = 1, size.width * size.height, 128 do
      local r = {table.unpack(b, i, i + 127)}
      for k = 1, 128 do r[k] = r[k] & 0xFFFFFFFF end
      f:write(string.pack(fmt, table.unpack(r)))
    end
  end
  -- the buttons for the next picture
  while left == 0 and at < #REPLAY do at = at + 1; left = REPLAY[at][1] end
  if left > 0 then held = REPLAY[at][2]; left = left - 1 else held = "" end
  if frame >= LAST then f:close(); emu.stop(0) end
end, emu.eventType.endFrame)
