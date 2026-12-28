# BFME2 Accelerator – graphical corruption: root causes, audit and redesign (builds 90–106)

Status: build 106. **Compiled by the user on Windows; not compiled or game-tested by the author of this report.**
Nothing below is claimed fixed unless a game test or the in-game draw check showed it.

---

## 1. The one pattern behind the pillars

Every confirmed cause of the white/black pillars, exploded or black models and wrong textures was in the same place:
**the render thread's emulation of Direct3D 9 / D3DX behaviour**.

The render thread does not hand the engine's calls straight to the graphics driver. It queues them and replays them on a
second thread, and to avoid waiting it **answers some calls itself**:

- what a locked buffer contains;
- which handle a parameter block gets;
- what an effect reports back.

Each such answer is a small model of Direct3D. Wherever the model differed from what the 2006 engine actually relies
on, data went wrong. The corruption was never random. It is deterministic and is reproduced every time the same engine
path runs.

**Why only after 10–15 minutes, and only on new or changed objects.** The faulty paths only run when the engine:
- rebuilds a material (new buildings, level-ups, resurrections);
- refills a dynamic buffer it also reads back from (streaks, beams);
- updates a buffer it created earlier, as opposed to filling a new one.

Early in a match, almost everything is drawn from data created once at load. Later, more and more data passes through
the faulty paths, so the damage accumulates.

**Why turning the render thread off (Scroll Lock) repaired it within moments.** The engine rebuilds most of this data
continuously, about 140 material blocks a second. With the render thread off, the rebuilt data is correct.

**Why serial mode (Shift+Ctrl+F2) did not help.** It is not a timing race. It is a wrong translation.

---

## 2. Confirmed causes and their fixes

| # | Build | What went wrong | Evidence | Fix |
|---|-------|-----------------|----------|-----|
| 1 | v90 | A `NOOVERWRITE` buffer lock without a mirror handed the engine leftover staging bytes. Every byte of the range it did not write was uploaded as garbage. | Bisect + log line on first occurrence | The buffer is read once and the lock starts from its real bytes |
| 2 | v101 | Material **parameter blocks** recorded through the queue came out with another material's values (`NumTextures`, `BlendMode`, `TexCoordMapper`…), so `BeginPass` picked the wrong shaders and the second texture was missing. | Draw check: same effect and pass, int parameters differ; `ParamBlockProxies=0` still wrong → the recording itself, not the handles | Blocks are recorded on the game thread while the render thread waits |
| 3 | v103 | `DISCARD` locks were never pre-filled. The engine writes only the positions (12 of 44 bytes) and relies on DXVK keeping the rest. | Draw check: positions equal, every byte from +12 different | `DISCARD` locks start from the buffer's own bytes as well |
| 4 | v105 | The engine **reads outside the range it locked**. The streak code takes last frame's points from elsewhere in the buffer to aim each segment. DXVK ships `d3d9.cachedWriteOnlyBuffers` for this game because it reads back. The staging copy covered only the locked range. | Draw check: render thread off, both vertices of a segment point the same way; on, directions random | Small dynamic buffers (≤ 64 KB) are staged whole and filled from their mirror; every changed byte is uploaded |

Causes 3 and 4 were present since buffer staging was introduced. That fits pillars being reported from the very first
long tests.

---

## 3. Ruled out (measured, after the v90 fix)

| Suspect | How it was ruled out |
|---------|----------------------|
| Stale mirrors | v92 check on every pre-filled lock: 0 in whole games |
| Writes past a lock | v93 canary after every staged range: 0 |
| Lost staged writes / `DONOTWAIT` | v94: 0 failures, the flag is never used |
| `rtengine`, `drawgen` | `Off = rtengine, drawgen` – pillars stayed |
| EffectDedupe / EffectBatching / VertexInputDedupe | All 0 from the start – pillars stayed |
| MergeDraws | Ctrl+F11 live – no change. Draw check runs with merge off – faults stayed |
| Cached effect answers | Ctrl+F1 live – no change |
| Timing race | Shift+Ctrl+F2 serial mode – no change |
| Parameter-block handle reuse | v100 FIFO numbering – no change. `ParamBlockProxies=0` – no change |
| CloneEffect address reuse | The game clones 0 effects |
| Buffer and index contents in general | Draw check compared vertex and index bytes of every draw: identical except causes 3 and 4 |
| Textures and shaders bound per draw | Identical in every draw-check run, except where cause 2 changed the material |

Test results from **before** v90 (memory off, `Off=draw`, `BufferStaging=0`, etc.) are not reliable. Cause 1 was producing
pillars in all of them, so a "clean" or "broken" game said little about the other parts.

---

## 4. Audit of every subsystem

Legend:
- **Keep**: verified correct, or no evidence against it.
- **Default off**: diagnostic or risky.
- **Changed**: rewritten in builds 90–106.

| Subsystem | What it does | Correctness evidence | Risk | Decision |
|-----------|--------------|----------------------|------|----------|
| Render thread queue (core) | D3D/D3DX calls replayed on a 2nd core | Draw check: device state per draw identical rt on/off once causes 1–4 are excluded; serial mode shows no race | The emulated answers (see 1) | **Changed** – causes 1–4 fixed |
| Buffer staging + mirrors | Buffer writes without waiting for the queue | Now matches what the engine relies on: whole small dynamic buffers, `DISCARD`/`NOOVERWRITE`/plain pre-filled; v92 stale check stays (report only) | Large dynamic buffers (>64 KB) still staged by range – reads outside their range would still see leftovers. No evidence that the engine does this. | **Changed** |
| Parameter blocks | Material state blocks | Direct recording on the game thread | Performance: up to 15,000 blocks / 5 s in battles → 200–950 ms waiting per 5 s (stutters) | **Changed**; cost still open (see 7) |
| New-buffer shortcut | First fill of a new buffer without the queue | Nothing queued can name a new buffer; never implicated | Low | Keep |
| MergeDraws | Several unit meshes per draw | Self-proof: 3,000 draws matched, 0 wrong, every session; Ctrl+F11 no change | Low | Keep |
| PreshaderCache | Reuses D3DX preshader results | Re-verifies 1 in 32 hits, any mismatch switches it off; PS/VS constants equal in the draw check | Cache keyed by program address – an address reused by a new effect could match old inputs. Not observed. | Keep (`PreshaderCache = 0` if in doubt) |
| PoseThreads / SmoothAnimation | Skeletons on workers; animation between logic frames | Bone constants equal in the draw check; independent of the render thread | Low | Keep |
| InBetweenFrames / PanPictures | Extra frames / camera warp | Not part of this hunt (`InBetweenFrames = 0`) | Untested in long matches | Keep off by default |
| TextureThreads / TextureCache | Mip generation on workers / on disk | Byte-for-byte checked on all 11,911 texture files; textures per draw identical in the draw check | Disk cache must stay valid across mod updates (it is keyed by content) | Keep |
| TerrainThreads | Ground patch textures on several cores | Self-check every session: first 24 patches byte-identical to the engine's own | Low | Keep |
| FileReadAhead / FileWarm | Read-ahead buffer / opens files early | Same bytes as the C runtime (checked); FileWarm only opens for reading | Low | Keep |
| HeapSwap (rpmalloc) | Faster malloc | No visual link after cause 1 | Address space: fixed ~15 MB | Keep |
| FastCrt | Fast memcpy / strcmp / floor … | Verify mode: 0 mismatches over billions of calls | Low | Keep; **verify mode now off by default** (it ran every call twice) |
| BadValueReport + auto-compare | NaN / Inf diagnostics; render thread off for 12 s every 2 min | – | **The auto-compare made the game rebuild its material blocks every 2 minutes (a stutter)** | **Default off** |
| ParticleReport / MemoryOwners | Diagnostics | – | Small overhead | **Default off** (MemoryReport stays on) |
| Device reset (Alt-Tab) | Releases mirrors and proxies before Reset | Fixed in v70; not re-tested in this hunt | Medium | Test (see 6) |
| Address space (4 GB) | – | Typical use 2.4–2.6 GB; DXVK (d3d9.dll) is the largest holder; the accelerator ~250–350 MB, fixed | Out-of-memory crashes in extreme battles are separate from the pillars | Keep `MemoryReport` on |

---

## 5. Changelog (builds 90–106)

- **v90** – `NOOVERWRITE` lock without a mirror reads the buffer once (cause 1).
- **v91** – Locks with `DISCARD`/`NOOVERWRITE` on non-dynamic buffers are staged as plain locks (Direct3D semantics; the
  game never does this – harmless). The stale-mirror check is added.
- **v92** – The stale check becomes report-only. v91's repair restored undefined bytes on ring buffers (green ground).
- **v93** – Writes past a locked range are detected and uploaded (never observed).
- **v94** – Staged writes never use `DONOTWAIT` on the render thread; a lost write is logged (never observed).
- **v95–v99** – **Draw check** (Shift+Ctrl+F3): compares a paused frame drawn with the render thread on and off. It
  covers every draw's shaders, constants, textures, buffers, vertex and index bytes, effect, technique, pass, int/bool
  parameters, and who set the shaders.
- **v100** – Parameter-block stand-in numbers come back FIFO; `ParamBlockProxies` switch.
- **v101** – Parameter blocks are recorded on the game thread (cause 2); `ParamBlockDirect` switch.
- **v102** – `blocks:` log line with the cost of the recording.
- **v103** – `DISCARD` locks pre-filled from the buffer's own bytes (cause 3).
- **v104** – `CloneEffect` results are treated as new effects (unused by the game). The draw check lists real
  differences first.
- **v105** – Small dynamic buffers are staged whole (cause 4).
- **v106** – Safe defaults:
  - `FastCrtVerify = 0`;
  - `BadValueReport = 0` and `BadValueCompare = 0` (no more automatic render-thread switching every 2 minutes);
  - `ParticleReport = 0`;
  - `MemoryOwners = 0`.

---

- **v107** – **Architecture change:** `NOOVERWRITE` locks on dynamic buffers get the **real buffer pointer** again, as
  without the accelerator. There is no staging copy and no prefill, so there is nothing to go out of date.
  - **Evidence:** build 106 still logged 97 stale-mirror locks on 2 MB ring buffers, up to 205,000 bytes per lock
    written over with outdated bytes, alongside missing buildings and a black pillar.
  - **How it waits:** the render thread pauses between two records, and only a still-queued write of the same buffer
    runs first. No full queue drain is needed, because with `NOOVERWRITE` the engine promises not to touch what earlier
    draws still use.
  - **Switch:** `BufferDirectNoOverwrite = 0` restores the old path.

## 6. Test plan

Use normal settings: the shipped `bfme2_accel.default.ini` from build 106, with DXVK on. Keep the log of every game.

| # | Scenario | What to look at | Log |
|---|----------|-----------------|-----|
| 1 | Load a map, main menu, loading screen | UI and ground correct (no green/black patches) | No `STALE MIRROR`, no `WRITE LOST` |
| 2 | Build and destroy 10+ buildings of several factions | Build plots, scaffolding, finished buildings | `blocks:` counts |
| 3 | Level-ups (heroes and battalions) | Level-up beam effect: correct colour, no black/white column | – |
| 4 | Unit production, many unit types | Animations, no exploded/low-poly units | `merge:` proof 3000 matched, 0 wrong |
| 5 | Resurrection, summons, particle-heavy powers | Streaks and beams coloured, no pillars | `small dynamic buffers staged whole … written outside the locked range N` |
| 6 | Spells (spellbook powers) | Effects as without the accelerator | – |
| 7 | Zoom fully in and out on buildings and units | No white models when zoomed in | – |
| 8 | 7 Brutal AI, ultra settings | 60 fps, no stutters | `frames:` lines (frames over 50 ms), `blocks:` waiting ms |
| 9 | 30–60 min match | Everything above stays correct after 15, 30, 45 min | `memory:` lines: address space stays flat |
| 10 | Three matches in a row without restarting the game | No progressive corruption; memory returns between matches | `memory:` at each match start |

**If anything looks wrong:**
1. Pause with **Esc**.
2. Keep the broken object on screen and press **Shift+Ctrl+F3** 3–5 times.
3. Send the log.

The `drawcheck:` lines name exactly what the render thread changes for that draw.

**A/B check for any fault:** press **Scroll Lock**, which turns the render thread off.
- **The object turns correct:** the cause is in the render thread. Use the draw check.
- **It stays wrong:** the cause is elsewhere, or in the game itself.

---

## 7. Known limitations and open work

1. **Block recording cost.** In battles the game makes 2,000–15,000 material blocks per 5 s. Recording them on the game
   thread with the render thread waiting costs 200–950 ms per 5 s, which is felt as stutters. Options, in order:
   - **(a)** Once v105/106 is confirmed clean, test `ParamBlockDirect = 0`. Some pillars blamed on blocks may have been
     the streak fault (cause 4), so this alone may be enough.
   - **(b)** If blocks must stay direct: record them without emptying the whole queue (only the effect's own pending
     calls need to run first).
   - **(c)** Find out exactly what the queued recording gets wrong. The draw check on a v100 build with
     `ParamBlockDirect = 0` would show which recorded values differ.
2. **Large dynamic buffers** (>64 KB) are still staged by range. If the engine ever reads outside the locked range of
   one, the same fault as cause 4 would appear. The draw check would show `VERTEX BYTES` differences on that buffer.
3. **Not a from-scratch rewrite.** The accelerator is about 40,000 lines. Every part except the render thread's
   emulation layer is either verified byte-for-byte or self-checking at runtime. Rewriting verified code without a
   compiler or the game to test on would replace known-good code with untested code. The redesign is therefore
   targeted: the emulation layer, where all four confirmed causes were.
4. **Not compiled or tested by the author.** Every build from v90 on was built and tested by the user. Build 106
   (defaults only) and the v105 streak fix have not been tested in a game yet.
5. **Out-of-memory crashes** in extreme battles are a separate issue: the 4 GB address space of a 32-bit game, with DXVK
   the largest holder. `AlwaysRenderMax` and DXVK's `d3d9.maxAvailableMemory` are the levers.
6. **Base BFME2 (not RotWK).** The launcher looks for both `bfme2\lotrbfme2.exe` and `rotwk\lotrbfme2ep1.exe`.
   Engine-specific speed-ups need a known `game.dat`. An unknown one runs with only the code-independent parts, and the
   log says so.

## Update 2026-11-25: group bisect, build 109

Bisected with `[Engine] Off =` on the user's fast-reproduce save (pillars within ~20 s on build 108):

| Off | Result |
|---|---|
| draw, logic | pillars |
| draw, logic, memory, timers | clean |
| devlock, mutexcs | pillars |
| memory | pillars (render thread live) |
| stages | pillars (render thread never starts: it waits for the game-thread id that stages/rt learn) |
| draw, memory | clean (8 min) |
| draw, heap | clean (several games and saves) |

Conclusions:
- **Cause A: the rpmalloc heap swap.** With it off (render thread off), no pillars. rpmalloc gives a freed block to the
  next allocation of its size at once; the C runtime's heap does not. The game reads some memory after freeing it.
- **Cause B: something in the draw group** (pillars with memory off and the render thread on). Not yet narrowed.
  Every earlier draw-group test ran with the heap swap on, so the earlier "ruled out" list is not reliable.

Build 109: freed blocks go through a quarantine (`HeapQuarantineMB`, default 64 MB, at most 262,144 blocks) before
rpmalloc may reuse them. The bytes stay untouched meanwhile. Second frees of a quarantined block are counted and ignored.
The log gets an `alloc: quarantine ...` line every 30 s.

### Build 109 results (2026-11-25)

| Test (build 109) | Result |
|---|---|
| `Off = draw` (rpmalloc + quarantine on), 2 games | Clean except one white effect |
| `Off = heap` (render thread live, all draw parts on), 2 games | Clean |

- The quarantine stopped the pillars from cause A. It held about 20 MB in 262,144 blocks (the block cap is reached before 64 MB), or roughly 2.5 minutes of frees. It saw no second frees.
- Cause B did not show with the render thread and every draw part on. The earlier `Off = memory` result may have been a one-off. The next test is everything on.
- The `crash: C0000005 at IsBadStringPtrW` line in the heap_2 log is a first-chance exception that the vectored logger saw. `IsBadStringPtrW` catches it itself, and the game kept running.

### Build 109, second round (2026-11-25)

| Test | Result |
|---|---|
| `Off =` (everything on) | Black pillars |
| `Off = draw` (heap with quarantine on) | Clean so far |
| `Off = heap` | Black pillars on loading the save (once) |

Cause B is real. It sits in the draw group and shows up whether the heap is on or off. It is intermittent, so a test can be clean by luck. In the `Off = heap` run these draw parts were active:
- rt
- preshader
- merge: proving at load, then on
- posewarm: pose-warm2 skeleton updates on 6 worker threads
- rlsort
- tearfree

tween, shadowscale, smoothshadows and drawgen were not installed. The first suspects are posewarm and merge. Next test: `Off = heap, posewarm, merge`.

`Off = heap, posewarm, merge` still gave pillars on loading the save, so posewarm and merge are cleared. Still in the running: the render thread itself (rt/rtengine: buffer shortcuts, staging, mirrors) and preshader, rlsort, tearfree. Next test: `Off = heap, preshader, rlsort, tearfree`.

`Off = heap, preshader, rlsort, tearfree` still gave pillars. Cause B is the render thread itself: rt, rtengine, or texjobs, which only works while the render thread is live. The pillars appear on save load, when thousands of buffers are made, so the buffer path comes first. Next test: `Off = heap` with `NewBufferShortcut = 0` and `BufferStaging = 0`.

`Off = heap` with `NewBufferShortcut = 0` and `BufferStaging = 0` (both confirmed in the log) still gave pillars, so the buffer shortcuts and staging are cleared. Next test: `Off = heap, rtengine, texjobs` with `EffectDedupe`, `EffectBatching`, `VertexInputDedupe` and `ParamBlockProxies` set to 0. Also ask for a Shift+Ctrl+F3 draw check while the pillars are on screen.

`Off = heap, rtengine, texjobs` with `EffectDedupe`, `EffectBatching` and `VertexInputDedupe` set to 0 (all confirmed in the log) still gave pillars. Every optional render-thread part is now cleared. What's left is the render thread's core queue and the parameter-block handling. Next step: a Shift+Ctrl+F3 draw check while the pillars are on screen.

## Render-thread (second thread) investigation, build 110 (2026-11-25)

**What the second thread is.** `rt` creates a single worker thread, logged as "worker thread N" in "RENDER THREAD LIVE". The game thread records every Direct3D 9 and D3DX effect call into a queue (`rtAlloc`/`rtCommit`), and the worker replays the calls in order under `g_rtExecCs`. Calls that must answer at once (`RT_SYNC`) first drain the queue, then run directly on the game thread, also under `g_rtExecCs`.

**Audited for cross-thread faults:**

| Path | Status |
|---|---|
| Object lifetime: Release of every class (texture, surface, VB, IB, cube, volume, state block, query, swap chain, shaders, declaration) on the game thread | Takes a temporary reference and queues the two Releases, so a queued draw never meets a freed object. Shader and declaration classes are hooked as well (log: "per-call object refs off"). |
| Release from a third thread | Runs at once under the render lock. Correct for the device, but it bypasses queue order. A third thread releasing an object that queued draws still use would be a use-after-free. In the clean runs the only third threads are our own `texjobs` workers, and `texjobs` off still gave pillars. |
| Effect pointer arguments: SetValue, Set*Array, Set(Transpose)MatrixPointerArray | Copied into the record (`rtPtrArray`); the worker never reads game memory later. |
| Parameter blocks (v101 direct recording, proxies with FIFO number reuse) | Begin drains the queue and runs under the lock; Delete and Apply are queued in order. No aliasing found. |
| Floating-point modes | The worker copies the game thread's x87/MXCSR on every change (log lines "floating-point modes ... the render thread follows"). |
| Buffers and textures | All optional paths are ruled out by test: NewBufferShortcut, BufferStaging, texjobs, texcache, rtengine, and the effect dedupe/batching/vertex-input shortcuts. |

**Not established yet:** the exact faulty call. Code reading found no wrong path in the remaining core. A "fix" picked by guessing would only hide the symptom, so build 110 adds a measurement instead.

**Build 110:** `[Engine] RenderSerial = 1` turns on serial mode (Shift+Ctrl+F2) from game start. The game thread waits until the worker has run every queued call, so the calls, their order and their translation stay the same but the two threads never overlap. The earlier serial test had the heap on, so it is not reliable.
- **Pillars gone:** a timing race between the two threads, which points to third-thread access or reads after the call returns.
- **Pillars stay:** the worker changes a call. Then a Shift+Ctrl+F3 draw check names the draw and the state that differs.

The first build 110 log had everything on: no `Off =` parts and no `RenderSerial` line, so serial mode was not tested. At the user's request, build 110 now also has `[Engine] SingleCore = 1`, which holds the whole process to one CPU core (`SetProcessAffinityMask`). The render thread still exists as a thread, but it never runs at the same moment as the game thread. `RenderSerial = 1` is the stricter test, because the threads also take turns in call order.

**0 fps with the build 110 test switches.**
- `SingleCore = 1`: the waits between threads spin first (`_mm_pause` loops of 4,000 to 65,536 rounds in rtDrainTo, the worker's idle loop, the lock hand-over, pose-warm2, terrain and tween). On one core the spinning thread keeps the thread it waits for from running, so every hand-over costs a whole scheduler time slice. With `g_rtOneCore` set, those waits now give the core away straight away (no spin, or SwitchToThread). Nothing changes with SingleCore = 0.
- `RenderSerial = 1`: this mode hands every one of the ~135k calls of a battle frame to the other thread and back, so it is a few frames a second at best. The ini comment now says so.

## Build 111: the likely real cause - D3DX effect objects above 2 GB (2026-11-25)

- **Mechanism.** d3dx9_27.dll (Microsoft's, timestamp 42E18E12) hands out effect parameters, techniques and the
  per-material records as D3DXHANDLEs. A handle is only taken as an object pointer when bits `0x80000003` are clear.
  The game is large-address aware and is at ~2.4 GB of address space once a save is loaded (our `memory:` lines). New
  D3DX objects then land above 0x80000000, D3DX refuses its own object, the lookup returns NULL and the material is not
  applied: the mesh is drawn with whatever was bound before.
- **Why it fits every test.** rpmalloc (heap) and the render thread's buffers (32 MB ring, queue, mirrors) take low
  address space early, so both groups looked guilty one at a time; DXVK takes a lot too (needs both). Intermittent,
  at save load (when most materials are made), and invisible to the draw check (same NULL material with rt on or off).
- **Fix (`aotr_lowfx.inc`, part `lowfx`, group `fix`).** At start-up, before rpmalloc and the render thread, a fixed
  heap of `LowEffectMB` (32, halving down to 1) is reserved wholly below 2 GB. d3dx9_27's msvcrt import slots for
  operator new / delete, free and realloc are pointed at us; operator new from the 13 effect allocation sites (return
  addresses +F4100 ... +108A07, each verified as `E8` into the new stub at +20501C) is served from the reserve; all
  else passes to msvcrt. delete/free/realloc check the reserve range first. Counters in the 30 s memory line:
  served, given back, in use / peak, reserve full, and objects still placed above 2 GB (should stay 0).
- **Not compiled or tested here** (no compiler on this machine).
- The build 110 test switch `SingleCore` is removed again in build 111 (code, ini key and the one-core wait paths);
  the spin waits are back to exactly what they were before build 110.

### Build 111 results (2026-11-25)
- First run, everything on (ParamBlockDirect 1, quarantine 64): no pillars; 78k effect objects in the reserve, 0 above
  2 GB, while ~1M other D3DX blocks landed above 2 GB.
- ParamBlockDirect = 0 and HeapQuarantineMB = 0, short run, then a 3v3 and a 4v4 (72 min, up to 2849 MB of address
  space): no visual issues. 2.4 million effect objects served from the reserve (peak 945 KB of 32 MB), reserve never
  full, 0 placed above 2 GB in all 142 reports.
- So both earlier fixes were working around the 2 GB cause. Defaults are now ParamBlockDirect = 0 (removes up to
  ~0.3 s of waiting per 5 s of battle) and HeapQuarantineMB = 0. Both stay available as switches.
