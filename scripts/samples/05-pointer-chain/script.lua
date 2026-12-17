-- ONLY start tools/test_m7_fixture.cpp as adb Shell for this example.
-- Approve write only for this controlled fixture run; no live app writes.
local marker
for _, process in ipairs(proc.by_package("com.android.shell")) do
    mem.attach(process.pid)
    local hits, cut = mem.find("4D 37 50 54 52 43 48 4E", {prot="rw", backed="anon"})
    if not cut and #hits == 1 then marker = hits[1]; break end
end
assert(marker, "Start the disposable M7 fixture first")
local base = assert(math.tointeger(tonumber(marker)))
assert(base >= 0 and base <= math.maxinteger - 8)
local resolved = mem.deref(base + 8, {8, 16})
local integer = mem.read_u32(resolved)
local float_address = assert(math.tointeger(tonumber(resolved)))
assert(float_address >= 0 and float_address <= math.maxinteger - 4)
local number = mem.read_f32(float_address + 4)
log.i("chain", resolved .. ": " .. integer .. ", " .. number)
assert(mem.write_u32(resolved, integer))
assert(mem.write_f32(float_address + 4, number))
-- u64 is always returned as exact hex text, never a rounded Lua float.
log.i("pointer", mem.read_u64(base + 8))
