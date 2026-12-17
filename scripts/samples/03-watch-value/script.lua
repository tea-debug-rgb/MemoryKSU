-- Start tools/test_m7_fixture.cpp as adb Shell; see docs/Signature-Syntax.md.
-- This sample never writes memory. Type c in the fixture terminal to change it.
local selected
for _, process in ipairs(proc.by_package("com.android.shell")) do
    mem.attach(process.pid)
    local hits, cut = mem.find("4D 37 57 41 54 43 48 21", {prot="rw", backed="anon"})
    if not cut and #hits == 1 then selected = hits[1]; break end
end
assert(selected, "Start the disposable M7 fixture first")
local marker = assert(math.tointeger(tonumber(selected)))
assert(marker >= 0 and marker <= math.maxinteger - 8)
local count = 0
watch.add(marker + 8, "u32", 100, function(value, previous, id)
    log.i("watch", tostring(previous) .. " -> " .. tostring(value))
    count = count + 1
    if count == 5 then assert(watch.remove(id)) end
end)
-- Returning services the watch on this same Lua worker until five observed
-- changes, Stop, permission revocation, target exit or the runtime deadline.
