-- Start tools/test_m7_fixture.cpp as adb Shell; see docs/Signature-Syntax.md.
local found
for _, process in ipairs(proc.by_package("com.android.shell")) do
    mem.attach(process.pid)
    local hits, cut = mem.find("DE AD BE ? ? ? ? E0 00 00", {prot="rw", backed="anon"})
    if not cut and #hits == 1 then found = hits[1]; break end
end
assert(found, "Start the disposable M7 fixture first")
local signature = mem.export_signature(found, 10)
local hits, cut = mem.find(signature, {prot="rw", backed="anon"})
assert(not cut)
local roundtrip = false
for _, address in ipairs(hits) do if address == found then roundtrip = true end end
assert(roundtrip)
log.i("signature", signature .. " at " .. found)
log.i("mask", mem.export_signature(found, 10, {true,true,true,false,false,false,false,true,true,true}))
-- Module export is also read-only; a mapping path is the module selector.
for _, region in ipairs(mem.regions({backed="file", prot="r"})) do
    if region.path:sub(1,1) == "/" then
        log.i("offset", region.path .. " + " .. mem.export_offset(region.start, region.path))
        break
    end
end
