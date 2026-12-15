-- Start the companion floating button, then approve logs and overlay in the WebUI.
-- No memory targets, reads or writes. UI acceptance is not a display receipt.
ui.toast("MemoryKSU overlay ready")
ui.notify("Overlay demo", "The companion is receiving permission-gated Lua output.")
for tick = 1, 10 do
    log.i("overlay-demo", "Live console tick " .. tick)
    script.sleep(1000)
end
log.i("overlay-demo", "Finished. Toggle on to run again.")
