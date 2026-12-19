<div align="center">

# MemoryKSU

**Real-time Android memory inspection. Lua scripts. Explicit permissions.**

A native KernelSU module with a WebUI and optional floating controls — no target-process injection, no debugger attach, no boot-chain writes.

[Download](https://github.com/tea-debug-rgb/MemoryKSU/releases) · [Getting started](docs/Build.md#installing-on-a-device) · [Lua API](docs/Lua-API.md) · [Permissions](docs/Permissions.md) · [Safety](docs/Safety.md)

**Tea-rgb & OMP Codex** · MIT · v0.9.0

</div>

---

## What it does

- **Inspect and edit RAM without pausing the target.** A C++ daemon uses `process_vm_readv` / `process_vm_writev` or `/proc/<pid>/mem`; no `ptrace` attach.
- **Run sandboxed Lua 5.4 scripts.** Typed memory, wildcard signature scans/exports, checked pointer chains, filtered regions and polling watches; per-script runtime budgets with explicit unlimited grants.
- **Approve exactly what each script needs.** Per-package read/write grants, plus separate logging, overlay and sandbox-file capabilities. The daemon checks every protected call; no grant means no access.
- **Manage everything in KernelSU.** Home, Scripts, Console, History and Settings cover installation, explicit review, execution, audit and optional MCP pairing.
- **Connect an AI agent on trusted Wi-Fi.** Native authenticated MCP, OFF by default, with mandatory user review for every submitted script/update and separate `mcp-run` permission. Memory tools use the same permission engine.
- **Keep controls on screen.** An optional, separately installed companion provides resizable Scripts / Console / Reviews tabs, a dockable floating button, explicit Logs actions and fixed review decisions. Local Enable/Run opens that script's live console; external starts leave your selection alone. It never accesses target memory itself.
- **Recover opted-in floating controls after framework restarts.** Android lifecycle recovery depends on permissions and OEM policy. Explicit Stop disables recovery; scripts are never automatically replayed.

## Requirements and status

| Requirement | Scope |
|---|---|
| Root manager | KernelSU with working module support; hot-install contract checked against v3.3.2 |
| Device | Android 12+ / API 31+, arm64-v8a |
| Android user | Primary user 0; work profiles and secondary users are unsupported |
| Floating controls | Companion overlay special access and separately approved KernelSU root |
| Tested device | Android 16, Amethyst; other OEM/device combinations are not established |

**Early release.** Supported build targets are not a universal compatibility claim. SELinux may deny target access; MemoryKSU reports the failure rather than weakening enforcement. The same module is intended for unlocked-root and locked-bootloader temporary-root environments. It does not install root or make temporary root persistent.

## Get started

1. Download `memoryksu-0.9.0.zip` from [Releases](https://github.com/tea-debug-rgb/MemoryKSU/releases) and check the published SHA-256 digest. GitHub's generated **Source code** archives are not installable modules.
2. Install the module ZIP through **KernelSU Manager → Modules**. MemoryKSU does not initiate a reboot. If KernelSU stages the update instead of hot-installing it, follow the manager's status; see [installation details](docs/Build.md#install-the-module-then-explicitly-install-the-companion).
3. Open the module's **WebUI**. Check daemon health on Home, then install the bundled **Hello** sample under Scripts.
4. Review its source and requested permissions, approve **logs**, enable the script, and press **Run**. View the result in Console. Installing or enabling a script alone does not execute it.
5. Optional: on Home, tap **Install / update companion**, then **Open companion**. Grant Android overlay access and approve the companion's own KernelSU root request; press **Start floating button**. Module installation alone never installs the companion.

Learn to author a manifest and script in [Your first script](docs/Permissions.md#your-first-script-no-target-memory-access). Bundled examples cover logging, read-only mappings, read-only scan/watch, overlay messages and binary sandbox files. Memory-write examples belong on a controlled disposable target, not production apps.

## Safety boundaries

**No partition or AVB writes. No mounts. No global SELinux changes. No device/framework restart commands. No cross-process code injection.**

Scripts and audit records stay in `/data/adb/memoryksu/`. The installed module and explicitly installed companion use only the narrowly approved locations in [the binding policy](AGENTS.md). The root daemon is the sole memory-access and scripting runtime. Every script memory write is logged before it happens.

Permissioned does not mean harmless: an approved write can corrupt the target process, and captured data can be sensitive. Review scripts before granting access. See [Safety and removal](docs/Safety.md) for storage, lifecycle limitations and uninstall failure handling. Module uninstall stops the daemon, removes its sandbox and requests removal of the companion through Android Package Manager.

## Documentation

| Guide | Contents |
|---|---|
| [Lua API](docs/Lua-API.md) | Categorized signatures, return values, examples, limits and permissions |
| [Permissions](docs/Permissions.md) | Manifests, first script, approvals, revocation and least privilege |
| [Signature syntax](docs/Signature-Syntax.md) | Hex values, byte wildcards, scan limits and offset/signature exports |
| [MCP](docs/MCP.md) | Wi-Fi pairing, agent tools, explicit review and protocol compatibility |
| [Build and install](docs/Build.md) | Toolchain, retained signing identity, installation and focused checks |
| [Architecture](docs/Architecture.md) | Daemon, IPC, companion design and platform references |
| [Safety](docs/Safety.md) | Storage allowlist, boot-chain policy, recovery and uninstall |
| [Repository layout](REPO_LAYOUT.md) | Source tree, package contents and runtime storage |

## Build from source

The single entry point is `bash build.sh`. It requires Android SDK platform 36, Build Tools 36.0.0, NDK r30+, JDK 17+, Node.js 22+, Python 3.8+, Bash 4+, and your own retained companion signing identity. Configure paths and private signing files as described in [Build](docs/Build.md); no private key or signed artifact is stored in Git.

The default build compiles the daemon and companion, signs the APK, packages the module ZIP, and runs package/safety gates and focused host regressions. Output: `dist/memoryksu-0.9.0.zip`. Build from committed sources for a clean build ID; `-dirty` deliberately identifies uncommitted tracked changes.

## Contributing and reporting issues

Read [AGENTS.md](AGENTS.md) before changing code. Keep permission decisions and memory access in the daemon, use documented public Android APIs, and include matching API documentation and layout updates. Test memory writes only on disposable fixtures. Commit messages must end with a `Safety:` impact line.

[Open an issue](https://github.com/tea-debug-rgb/MemoryKSU/issues) with the module version/build ID, Android version/device, KernelSU version, exact steps and relevant redacted errors. Remove target-memory contents, package inventories and identifying information from logs before sharing. Never attach signing keys, password files or grant databases.

## License and credits

MemoryKSU is [MIT-licensed](LICENSE), by **Tea-rgb & OMP Codex**. Embedded official Lua 5.4.9 retains its [separate MIT notice](licenses/Lua.txt). Both notices ship in module release ZIPs.
