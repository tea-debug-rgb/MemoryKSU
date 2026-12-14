-- Read-only by default. To use the write-gated variant on an app you control:
-- change the manifest target, package below, address and replacement; then approve write.
local package_name = "com.android.systemui"
local write_address = nil
local replacement = "\0\0\0\0"
local processes = proc.by_package(package_name)
assert(processes[1], "Target is not running")
mem.attach(processes[1].pid)
local chosen
for _, region in ipairs(mem.regions()) do
    if region.perms:sub(1,1) == "r" and tonumber(region["end"]) - tonumber(region.start) >= 64 then
        chosen = region.start
        break
    end
end
assert(chosen, "No readable 64-byte range")
local pattern = mem.read(chosen, 4)
local hits, truncated = mem.scan(pattern, chosen, 64)
assert(not truncated)
log.i("watch", "Matches in selected 64-byte range: " .. #hits)
for i = 1, 5 do
    local bytes = mem.read(chosen, 4)
    log.i("watch", (bytes:gsub(".", function(c) return string.format("%02x", c:byte()) end)))
    script.sleep(100)
end
if write_address then
    -- Never reached without editing this sample; requires a separate approved write grant.
    mem.write(write_address, replacement)
end
