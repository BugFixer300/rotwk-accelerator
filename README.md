# RotWK Accelerator

An in-process performance accelerator for *The Lord of the Rings: The Battle for Middle-earth II — The Rise of the Witch-king* (RotWK) and **Age of the Ring (AOTR)** (EA SAGE engine, 32-bit DirectX 9).

- **Built for the community:** Anyone can freely use, modify, and share our additions — **no credit needed**.
- **Tested on multiple Windows 11 machines.**
- **Automatic DXVK selection:** The bundled `d3d9.dll` automatically checks your GPU and Vulkan driver at every startup and picks the best compatible DXVK version (`3.2.1` → `2.6.2` → `1.10.3` → native D3D9 fallback) with no manual setup required.
- **Drop-in, non-destructive:** Loads automatically as a 32-bit `tapi32.dll` next to `game.dat` (forwarding telephony calls to Windows' `tapi32.dll`). **`game.dat` on disk is never modified.**

## Credits & Upstream Attribution

This project is a fork/continuation of **[BFME2 Accelerator](https://github.com/OhadBaehr/bfme2-accelerator)** (v2.0) by **[Ohad Baehr](https://github.com/OhadBaehr)**, licensed under the [MIT License](LICENSE).

All core foundational architecture — including the dedicated Direct3D 9 render thread, hot engine routine replacements, texture/file caching, and 2.0 baseline — is the work of **Ohad Baehr**.

### Third-Party Libraries
- **[rpmalloc](https://github.com/mjansson/rpmalloc)** by **Mattias Jansson** (`vendor/rpmalloc/`) — Public Domain / MIT-licensed lock-free thread-caching memory allocator.
- **[DXVK](https://github.com/doitsujin/dxvk)** by **Philip Rebohle & contributors** (`vendor/dxvk/`, `packaging/dxvk.conf`) — zlib/libpng-licensed Vulkan-based Direct3D 9 translation layer (unmodified 32-bit `d3d9.dll` builds for `1.10.3`, `2.6.2`, and `3.2.1`).

## Improvements Over Original BFME2 Accelerator 2.0

Built on top of the original **BFME2 Accelerator 2.0 (build 73)** with a focus on **RotWK** and **Age of the Ring (AOTR)** large-army skirmishes, compatibility, and stability (all new engine features are toggleable under `[Engine]` in `accelerator\bfme2_accel.ini` and include built-in self-checks that automatically disable a hook if any mismatch is detected):

### Installation, DXVK & Usability
- **Single-file drop-in (no loader `.exe`):** Loads directly via `tapi32.dll` next to `game.dat`; works seamlessly with mod launchers (AOTR, T3A, shortcuts) and leaves launchers untouched.
- **Self-contained `accelerator\` folder:** Keeps `bfme2_accel.ini`, logs, decoded texture cache (`texcache`), and DXVK binaries/config/shader cache outside the mod folder so mod updaters never overwrite them.
- **Automatic DXVK probing & fallback (`d3d9.dll`):** Probes GPU/Vulkan support in a small test process on first launch and picks `DXVK 3.2.1` → `2.6.2` → `1.10.3` → native Windows D3D9 automatically (cached in `dxvk_trial.ini`; override with `DxvkVersion`).
- **Multi-monitor cursor lock (`LockCursor = 1`):** Keeps the cursor on the game monitor (works with `dxvk.allowFse = False` and Windows 11 HDR), unlocks on Alt+Tab.
- **Safe defaults:** Debug hotkeys (`TestKeys = 0`) disabled by default so push-to-talk keys (e.g. Scroll Lock) never toggle the render thread mid-match.

### Game Speed & Smoothness
- **Full game speed under load (`CatchUp = 2`, `CatchUpOnline = 1`):** Maintains ~99–100% normal game speed even when FPS drops to 20–30 FPS in massive battles (tested in 34-minute LAN matches with 0 out-of-syncs).
- **Skirmish Catch-Up Pacing (`CatchUpMaxLogicMs = 45`):** Caps logic catch-up per drawn frame after heavy spells in skirmish (LAN/online unchanged) — cut worst 3,800 CP spell-burst frame from **210 ms → 142 ms** at 99–100% game speed.
- **LogicSpread v28.1 (`LogicSpread = 1`):** Spreads heavy logic across all sub-frames (`2–12` at 60 fps) without animation gliding and prevents spell-burst pileups (144,000 steps offline verified, 0 out-of-sequence in game).
- **Consistent camera pan speed:** Edge/RMB scrolling maintains 60 FPS speed on the 60 FPS `game.dat` even when framerate dips.

### Big-Battle Rendering & Engine Optimizations
| Feature | INI Setting (`[Engine]`) | What It Improves |
|---|---|---|
| **Water Reflection Culling** (`aotr_reflect.inc`) | `ReflectionCull = 1`<br>`ReflectionMargin = 10` | Tightens the mirror camera frustum to on-screen water bounds on High/Ultra Water. **Measured in-game (3,800 CP clash):** saves ~2.0 ms/frame avg (up to 4.3 ms outside water rect; ~28–30 → 32 fps), 0 mismatches. |
| **Multithreaded & Merged Particles** (`aotr_ptthreads.inc`, `aotr_merge.inc`, `aotr_meshpart.inc`, `aotr_particlelod.inc`) | `ParticleThreads`, `ParticleMerge`, `ParticleShadowSkip`, `MeshParticleColourSkip = 2`, `ParticleLod` | Prepares particles on helper threads, batches identical effects, skips shadow-casting on non-shadow particles, avoids redundant per-frame mesh particle color work (Dark Sorcery on 2,500+ CP Orcs: ~19 → ~31 FPS), and adds Particle LOD scaling. |
| **Direct Particle Expiration & Trim** (`aotr_particleidx.inc`, `aotr_particles.inc`) | `ParticleIndex = 1`, `ParticleTrimFix` | O(1) removal of ending particle systems instead of linear `std::find` (eliminates Unrelenting Sun / mass effect expiration spikes). |
| **Half-Rate Dynamic Shadows** (`aotr_shadowrate.inc`) | `ShadowHalfRate = 1` | Below ~58 FPS, redraws the shadow map every second frame when lighting/camera allow (always every frame during building placement); saves ~1–1.5 ms/frame. |
| **Zero-Wait Dynamic Buffer Mirror** (`aotr_noovmir.inc`) | `NoOverwriteMirror = 1` | Serves `NOOVERWRITE` dynamic VB/IB locks from an accelerator CPU mirror and replays them in FIFO order on the render thread instead of stalling the game thread. **Measured in-game:** `0.00 ms` render-thread lock wait (**1.4–2.0 ms/frame saved** in big fights), `38,602` checks / `0` mismatches. |
| **Fast Unit Contact Testing** (`aotr_contact.inc`, `aotr_collide.inc`) | `CollideFast = 1`<br>`CollideIndex = 1`<br>`CollideNames = 1` | Accelerates contact pair evaluation (`0xB6D060`), indexes touching pairs beside the game's table, and eliminates per-test shape-name copies in `0xAD2CE0`. **Measured in-game:** `47,547` checks / `0` wrong, down to **5–8 ms/step** in 3,800 CP clashes. |
| **Target Search v2** (`aotr_target.inc`) | `TargetAskLast = 1` | Defers expensive `0x660CA4` ("can I attack it") check inside `0x7006D7` until a candidate can beat the current best target (400k searches verified, 0 diffs). |

### Stability, Memory & Hitch Fixes
- **Save & Asset Hitch Fixes (`FileWriteBuffer = 1`, `FileKeep = 12000`):** Coalesces tiny save-file writes into 64 KB blocks (eliminates ~15 s save-game freezes; byte-identical saves) and keeps model/texture/sound handles open to avoid antivirus re-scan hitches.
- **2 GB `d3dx9_27` memory guard & sorting-queue OOM leak fix:** Prevents missing-material crashes past 2 GB VA and fixes stock transparent/particle sorting-node leaks toward the 4 GB 32-bit limit.
- **AudioGuard & crash diagnostics:** Guards against recursive audio-channel stack overflows, logs stack-overflow callers, includes game-thread profiler (`tools/prof_report.py`), and supports patched `game.dat` builds (e.g. CapFight / OwnP3).

See [changelog_accelerator.txt](changelog_accelerator.txt), [README_SPREAD12.txt](README_SPREAD12.txt), and [README_HITCHFIX.txt](README_HITCHFIX.txt) for full technical notes and test logs.

## Building from Source

Requires **Windows** with **Visual Studio 2022** (C++ x86 32-bit toolset).

1. Open an **x86 Native Tools Command Prompt for VS 2022**.
2. From the repository root, run:
   - **Release build (for playing):**
     ```bat
     src\build_release.bat
     ```
   - **Diagnostic build (with profiler & 5-second self-check logs):**
     ```bat
     src\build_diag.bat
     ```
3. The build outputs `tapi32.dll`, `d3d9.dll`, and the `accelerator\` folder (including `dxvk.conf`, `bfme2_accel.default.ini`, and `vendor\dxvk\` binaries).

## Installation

1. **Back up** any existing `tapi32.dll` and `d3d9.dll` in your game folder (the folder containing `game.dat`, e.g. `...\rotwk\` or `...\bfme2\`).
2. Copy **`tapi32.dll`** and **`d3d9.dll`** into the folder containing `game.dat`.
   - `d3d9.dll` automatically picks the best DXVK version for your GPU/driver (`DXVK 3.2.1` → `2.6.2` → `1.10.3` → native D3D9 fallback). You can override this with `DxvkVersion = 3 | 2 | 1 | Native` in `bfme2_accel.ini`.
3. Copy the **`accelerator\`** folder:
   - **For Age of the Ring (or any `-mod` mod):** place `accelerator\` beside the mod folder (e.g. `...\AgeoftheRing\accelerator\`, next to `aotr\` and `rotwk\`) so the mod launcher/updater never touches it.
   - **For plain RotWK / BFME2:** place `accelerator\` next to `game.dat`.
4. Start the game normally via your shortcut or mod launcher (no separate loader `.exe` is needed).

### Configuration & Logs

- All runtime files stay inside `accelerator\`:
  - `bfme2_accel.ini` — user settings (never overwritten on updates). See [packaging/bfme2_accel.default.ini](packaging/bfme2_accel.default.ini) for all options.
  - `bfme2_accel.log` — startup info, GPU/DXVK choice, active hooks, and periodic self-check status.
- Confirm it loaded by checking `accelerator\bfme2_accel.log` for:
  ```text
  init: loaded by the game itself as tapi32.dll (no loader needed)
  ```
- **Multiplayer note:** For online/LAN play, all players must use the same accelerator version. `CatchUpMaxLogicMs` automatically disables itself in network games.

### Uninstall

Delete `tapi32.dll` from the game folder, delete the `accelerator\` folder, and restore your original `d3d9.dll` (or remove it for stock D3D9).

## License

Built for the BFME2 / RotWK / AOTR community — **anyone is free to use, modify, and redistribute our additions with no credit needed.**

Upstream base code from `bfme2-accelerator` remains under the MIT License — see [LICENSE](LICENSE) (Copyright (c) 2026 Ohad Baehr).
