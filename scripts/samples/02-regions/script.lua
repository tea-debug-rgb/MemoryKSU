local processes = proc.by_package("com.android.systemui")
assert(processes[1], "System UI is not running")
mem.attach(processes[1].pid)
local regions = mem.regions()
log.i("regions", "Mappings: " .. #regions)
for i = 1, math.min(8, #regions) do
    local region = regions[i]
    log.i("regions", region.start .. "-" .. region["end"] .. " " .. region.perms .. " " .. region.path)
end
