# REPO_LAYOUT.md — MemoryKSU Repository Structure

This is the canonical tree the agent must create and maintain (per `AGENTS.md` §6.1 —
any structural change updates this file in the same commit).

```
MemoryKSU/
├── README.md                  # GitHub landing page, setup, support and documentation links
├── LICENSE                    # MemoryKSU MIT license; packaged as licenses/MemoryKSU.txt
├── AGENTS.md                  # Binding ruleset (bootloader safety, permissions, standards)
├── PROJECT.md                 # This project's full description & spec
├── PROMPT_PHASE1.md            # Phase 1 kickoff prompt retained by the maintainer
├── REPO_LAYOUT.md             # This file — the map of the repo
├── .gitattributes            # LF everywhere in the working tree (KernelSU scripts must be LF-only)
├── .gitignore                # build/ and dist/ are never committed (sources only)
├── module.prop                # KernelSU module identity (id=memoryksu, name, version, author)
│
├── customize.sh               # Module installer: unpack, place binaries, check ABI, report
├── service.sh                 # Boot hook: start memk-sud daemon (NOT a zygote child)
├── post-fs-data.sh             # Early mount/sandbox prep inside the /data allowlist ONLY
├── uninstall.sh                # Clean removal — everything outside the sandbox must be untouched
├── action.sh                   # Optional: quick tile action from the manager
├── hotinstall.sh               # Hot-install hook: (re)starts the daemon so an install needs no reboot
│
├── build.sh                   # Single reproducible entry point → dist/memoryksu-<ver>.zip
├── verify.sh                  # Post-build sanity: zip layout, module.prop, no stray artifacts
│
├── jni/                        # ── C++ back-end (the whole native side) ──
│   ├── Android.mk             # ndk-build description (no CMakeLists.txt: the NDK's make is the only build tool)
│   ├── Application.mk          # arm64-v8a, libc++, release
│   ├── daemon/                 # memk-sud: entry, supervisor loop, zygote-reboot resilience
│   │   ├── main.cpp
│   │   ├── version.h            # MEMK_VERSION — must equal `version=` in module.prop
│   │   ├── commands.cpp/.h      # root shell commands: ps, maps, read, write, selftest (M1)
│   │   ├── supervisor.cpp/.h    # daemon lifecycle and module-flag watch
│   │   └── state.cpp/.h         # persist-to-sandbox, restore after soft reboot
│   ├── log/                   # File logger shared by every daemon component (M0)
│   │   └── log.cpp/.h
│   ├── util/                  # Small shared helpers
│   │   ├── format.cpp/.h       # printf-style formatting with compile-time checked format strings
│   │   ├── append_file.cpp/.h  # append-only files with rotation; whole-file reads
│   │   ├── files.cpp/.h        # no-follow regular-file reads, private dirs, atomic replacement
│   │   └── json.cpp/.h         # JSON string output
│   ├── mem/                    # Memory core (M1)
│   │   ├── memory.cpp/.h       # checked read/write entry points shared by both interfaces
│   │   ├── vmem.cpp/.h          # process_vm_readv / process_vm_writev
│   │   ├── procmem.cpp/.h       # /proc/<pid>/mem + raw /proc/<pid>/maps text
│   │   ├── regions.cpp/.h       # region enumeration, address→region lookup, range checks
│   │   ├── process.cpp/.h       # process identity: pid → name, uid, package, SELinux context
│   │   ├── wal.cpp/.h           # write-ahead log: every write recorded before it happens
│   │   └── selftest.cpp/.h      # on-device test of the core on a helper process
│   ├── perms/                  # Permission engine (M2) — fail-closed, root-owned store
│   │   ├── engine.cpp/.h
│   │   └── store.cpp/.h         # grants DB in /data/adb/memoryksu/ (§1.4 allowlist)
│   ├── script/                 # Lua host (M2)
│   │   ├── activity.cpp/.h      # bounded persistent lifecycle/permissions journal and WAL tail
│   │   ├── host.cpp/.h          # per-script sandboxed lua_State lifecycle
│   │   ├── lua_include.h       # Lua C++ linkage and header wrapper
│   │   ├── manifest.cpp/.h      # script manifest parse & validation
│   │   └── scheduler.cpp/.h     # script run/stop, error surfacing to console
│   ├── pattern/                # Shared permission-checked M7 memory operations
│   │   ├── memory_api.cpp/.h   # strict grammar, filtered scan, typed IO, chains and export
│   │   └── elf_offset.cpp/.h   # validated PT_LOAD/load-bias module-relative resolution
│   ├── watch/                  # Polling watches (M7.5) — no target pause
│   │   └── watch.h             # Lua-owned polling watch state
│   ├── bridge/                 # Lua C bindings (M2) — every call: args check → perm check → act
│   │   ├── bridge.cpp/.h        # binding registry, pinned private ScriptContext
│   │   ├── bridge_mem.cpp/.h    # mem.*, proc.*
│   │   ├── bridge_log.cpp/.h    # log.*
│   │   ├── bridge_ui.cpp/.h     # ui.*: permission-gated leased output to the companion
│   │   ├── bridge_io.cpp/.h     # io.* (script sandbox dir only)
│   │   └── bridge_script.cpp/.h # script.*
│   ├── ipc/                    # Unix domain socket server (single transport, all clients)
│   │   └── server.cpp/.h        # root-authenticated framed argv requests and JSON responses
│   └── lua54/                  # pristine official Lua 5.4.9 library .c/.h, built as C++
│       └── SHA256SUMS          # per-source checksums; no edits to vendored source
│
├── frontend/                   # M4 companion, com.memoryksu.companion; no injection
│   ├── AndroidManifest.xml     # public overlay/foreground notification declarations
│   ├── res/                   # source-only adaptive launcher icon; themed on Android 13+
│   │   ├── drawable/ic_launcher_foreground.xml  # memory chip with transparent M cutout
│   │   ├── mipmap-anydpi-v26/ic_launcher.xml   # system-masked foreground/background
│   │   ├── mipmap-anydpi-v33/ic_launcher.xml   # adds the monochrome themed layer
│   │   └── values/colors.xml                  # companion mint/dark icon palette
│   ├── src/com/memoryksu/companion/
│   │   ├── MainActivity.java   # explicit Android special-access and root setup
│   │   ├── CompanionStyle.java # shared dark/mint native palette and controls
│   │   ├── OverlayGeometry.java # RAM-only reversible bubble/panel fitting and docking
│   │   ├── OverlayLifecycle.java # one private user-enabled lifecycle boolean; fail-closed Stop
│   │   ├── RecoveryReceiver.java # protected boot/package-update recovery; never starts scripts
│   │   ├── OverlayService.java # user-started overlay, daemon lease and UI output
│   │   ├── MiniMenuView.java   # stable Scripts/Console/Reviews tabs, messages and resize controls
│   │   └── RootClient.java     # bounded shell-quoted administration through approved su
│   ├── build.sh                # SDK-only one-dex APK build called by root build.sh
│   └── README.md               # setup and platform references
│
├── webroot/                    # ── KernelSU WebUI (M3) ──
│   ├── index.html              # dark modern shell, bottom icon tab bar
│   ├── assets/                 # zero third-party dependencies, no external resources
│   │   ├── api.js              # verified KernelSU exec bridge, quoting, bounded file upload
│   │   ├── ui.js               # safe DOM, notifications and script-list state
│   │   ├── app.js              # accessible bottom tabs and visible-only refresh lifecycle
│   │   └── style.css           # mobile-first dark theme, dialogs, console and history
│   └── tabs/                   # home.js, scripts.js, console.js, history.js
│
├── licenses/
│   └── Lua.txt                # redistributed Lua MIT license, included in module zip
│
├── docs/
│   ├── Lua-API.md              # the categorized, per-function, exampled API reference (M6)
│   ├── Permissions.md          # manifest format, grant model, examples
│   ├── Safety.md               # bootloader policy in user-facing form + rollback/uninstall
│   ├── Build.md                # prerequisites, build.sh usage, testing
│   └── Architecture.md         # IPC protocol, daemon lifecycle and M4 host decision
│
├── scripts/samples/            # Runnable reference scripts (AGENTS §6.4 — stay in sync)
│   ├── 01-hello/               # script.lua + manifest.conf (logs only)
│   ├── 02-regions/             # read: list regions of a granted package
│   ├── 03-watch-value/         # read-only scan/watch example; no write request
│   ├── 04-overlay/             # granted toast/notification and live console example
│   └── 05-sandbox-io/          # binary file round-trip in the script's private sandbox
│
└── tools/                      # dev helpers (adb smoke tests, zygote soft-reboot test script)
    ├── module_zip.py           # deterministic zip packer + post-build checks (build.sh / verify.sh)
    ├── test_module_zip.py      # self-test: the post-build checks must reject broken modules
    ├── CompanionGeometryTest.java # host assertions on actual overlay geometry outputs
    ├── test_m2.py              # device-scoped Lua/permissions/IO/lifecycle regression checks
    ├── m2_fixture.cpp          # non-root controlled memory target for M2 device tests
    ├── test_m3.py              # imports, stale approvals, console cursors and durable history
    ├── test_m4.py              # leased UI output, revocation, bounds, UTF-8 and expiry
    ├── test_m5.py              # read-only checkpoints around a user-initiated zygote restart
    ├── test_webui.mjs          # root bridge quoting, upload boundaries and failure checks
    └── webui_test_server.mjs   # host-only browser → actual device transport; never shipped
    ├── test_m7.py              # collision-checked M7 device regression tests
    ├── test_m7_fixture.cpp     # controlled non-root memory/chain/watch target
    ├── test_m7_runtime.cpp     # exact monotonic runtime boundary checks
    ├── test_m7_export.cpp      # ELF segment overlap, unrelated mappings and load instances
    ├── test_m8.py              # collision-checked reviewed MCP lifecycle/permission edges
    ├── test_m8_manifest.cpp    # runtime manifest and fail-closed capability edge checks
    ├── test_m8_admission.cpp   # real scheduler canceled-generation admission regression
    ├── test_mcp_transport.cpp  # revoked-generation dispatch and bounded durable JSON checks
    └── mcp_probe               # bounded MCP HTTP/current and legacy protocol checks
```

## Data flow at runtime

```
KernelSU service hook ─▶ memk-sud daemon ◀── CLI ◀── KernelSU Manager WebUI
                                       ◀── CLI ◀── companion (user-approved su)
```

## Build flow

`./build.sh` → NDK builds `memk-sud` (arm64) → public SDK builds/signs companion (one dex)
→ stage the daemon, APK, WebUI, samples, license and module scripts → `dist/memoryksu-<ver>.zip`
→ `./verify.sh` checks zip layout, `module.prop` fields, and that no artifact references
anything outside the `AGENTS.md` §1.4 allowlist.

## Module zip layout (`dist/memoryksu-<ver>.zip`)

```
module.prop  customize.sh  post-fs-data.sh  service.sh  hotinstall.sh  action.sh  uninstall.sh
bin/memk-sud             arm64-v8a executable, the whole native back-end
companion/companion.apk  signed source-built APK; installed only by explicit WebUI action
licenses/Lua.txt        Lua redistribution notice
licenses/MemoryKSU.txt  project MIT license copied from LICENSE at build time
docs/                   read-only Markdown references served by MCP docs tools
samples/                runnable manifest.conf + script.lua pairs (not auto-enabled)
webroot/                 added in M3
```

No `system/` directory: the module overlays and mounts nothing. `tools/module_zip.py`
rejects every other file, so no stray artifact can ship.

## Sandbox layout (`/data/adb/memoryksu/`, AGENTS.md §1.4 allowlist)

```
run/memk-sud.pid         daemon pid + single-instance lock
logs/daemon.log          daemon log (rotates to daemon.log.1 at 1 MiB)
scripts/<id>/bundle      atomically installed manifest + source
scripts/<id>/data/       files writable by that script only
state/grants.conf        root-owned approvals, atomic replacement, 0600
state/reviews.json       bounded pending agent submissions; fresh explicit root-only review
state/activity.log       bounded lifecycle/approval journal, root-only, rotates to .1
run/control.sock         root-only daemon IPC
state/writes.log         write-ahead log of every memory write (M1)
state/                   grants and persisted run state (M2)
```

The companion's only application-written private persistence is
`/data/user/0/com.memoryksu.companion/shared_prefs/overlay_lifecycle.xml`: one `enabled`
boolean recording the user's overlay lifecycle intent. Android owns the package's other
lifecycle artifacts. No scripts, Lua grants, target memory, console contents or history
are stored in the companion package.

## Phase 2 integration entries

The following source files extend the tree above:

- `jni/pattern/memory_api.cpp/.h` — permission-checked scan/export session shared by Lua and MCP.
- `jni/mcp/` — native LAN MCP server: `auth`, `http`, `json`, `jsonrpc`, and `tools` source/header pairs.
- `webroot/assets/reviews.js` — revision-pinned explicit user review dialogs.
- `frontend/src/com/memoryksu/companion/McpDiscovery.java` — public Wi-Fi NSD registration.

Release source snapshots retain `PROMPT.md` as the original kickoff prompt. Phase 2
references include `docs/Signature-Syntax.md` and `docs/MCP.md`.

Packaged `docs/` contains the repository's Markdown references for the read-only MCP
documentation tools. It is not a writable script directory.

## Conventions

- Sources only in git — no binaries, no zips, no vendored blobs except pristine Lua 5.4.
- Every Lua C binding mirrors its `docs/Lua-API.md` entry (same change, `AGENTS.md` §6.3).
- Any new top-level file or directory must be added here first. `verify.sh` enforces it:
  the build fails when something exists that this file does not list.
- `build/` and `dist/` are generated by `build.sh` and never committed; `build/generated/`
  holds the build-id header written by the build.
