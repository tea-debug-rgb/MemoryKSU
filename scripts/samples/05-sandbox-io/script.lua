-- Approve logs and sandbox-io in the WebUI. No target package is needed.
-- Lua strings preserve embedded NUL bytes: https://www.lua.org/manual/5.4/manual.html#2.1
local payload = "MemoryKSU\0sandbox"
assert(io.writefile("example.bin", payload))
local restored = io.readfile("example.bin")
assert(restored == payload, "Sandbox binary round-trip failed")
log.i("sandbox-io", "Verified " .. #restored .. " bytes in this script's private example.bin")
