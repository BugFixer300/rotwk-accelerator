# Performance analysis: multi-core use (2026-11-26, build 111)

Basis: the source of build 111; the user's 72-minute 3v3 + 4v4 log (`778c42e9`, 648 five-second in-game windows,
250,000 frames). Nothing was benchmarked on this machine; every number below comes from the game's own log.

## 1. Current architecture: how the accelerator uses the CPU

It is not a one- or two-core design. Threads in a match on the user's 16-logical-processor CPU:

| Thread(s) | Count | Work | Load in a battle |
|---|---|---|---|
| Game thread (engine) | 1 | logic, client update, culling, render passes, every D3D/D3DX call it makes | **the critical path**: 19.7 ms/frame avg, 29 ms worst |
| Render thread (`rt`) | 1 | replays the queued D3D9 + D3DX effect calls into DXVK | 11.0 ms/frame avg, 17.4 worst |
| DXVK's own CS/submit threads | 1-2 | Vulkan command recording and submission | not measured by us |
| Pose workers (`posewarm2`) | 6 | skeleton tree updates of the objects each pass draws | short bursts inside the passes |
| Texture workers (`texjobs`) | 6 | D3DX texture decode / mip / compress | busy at load, ~idle in battle (0-50 ms per 5 s) |
| Ground helpers (`terrain`) | 6 | ground patch textures | ~1-4 ms per 5 s in battle |
| File warmers (`filewarm`) | 8 (3 while drawing) | opening files ahead of the game | start-up only |
| Low-priority writers / reporters | few | texture cache writes, log lines | negligible |

Worker counts are already dynamic: `logical processors / 2 - 2` (6 here), clamped, so they scale with the CPU.
The render thread runs at ABOVE_NORMAL priority; helpers at BELOW_NORMAL. **No core placement is active**:
`rtPlaceWorker` (keep the render thread off the game thread's physical core) exists but is compiled only with
`AOTR_V4_IDEAL`, which `build_release.bat` does not define. There is no L3-cache / CCD awareness.

## 2. Measured bottlenecks (4v4 log)

Averages per frame, by battle size (frame cap 60):

| Windows | fps | game thread | logic | client | shadow pass | views | mesh flush | rt busy | **game thread waited on rt** |
|---|---|---|---|---|---|---|---|---|---|
| >= 10k meshes (69) | 49.0 | 19.7 ms | 3.2 | 2.8 | 4.9 | 7.9 | 6.3 | 11.0 | **4.2 ms (21 %)** |
| 5-10k meshes (216) | 56.8 | 14.2 | 2.6 | 2.0 | 3.2 | 5.6 | 4.0 | 7.6 | 2.9 (20 %) |
| 1-5k meshes (330) | 59.7 | 8.4 | 1.9 | 1.3 | 1.5 | 3.1 | 1.7 | 3.9 | 1.5 |
| worst window (22:16:51) | 34.2 | 29.0 | 4.0 | 4.4 | 8.2 | 11.5 | 13.0 | 17.4 | **9.5 ms (33 %)** |

Whole session: 236,090 frames under 20 ms, 14,416 at 20-33 ms, 587 slower than 33 ms.

What this says:

1. **The game thread is the critical path, and the logic is not the problem** (3-4 ms). Most of its time is
   the render passes: walking ~12,000 meshes and issuing their effect/state/draw calls (shadow + views = 12.8 ms
   average, 19.7 worst).
2. **The biggest single waste is the game thread waiting for the render thread: 4.2 ms average, 9.5 ms worst**,
   although the render thread is busy only 11 of the ~20 ms. The two threads are not short of capacity; they are
   serialised by **synchronisation points**: whenever the game thread needs an answer from Direct3D (a lock, a
   getter, a create) it must wait until the render thread has replayed *everything queued before* that call.
   In the worst window 1,567 ms per 5 s were spent that way: 1,372 ms in "D3DX calls and locks" (the drains that
   are not attributed to a named call - lock paths and per-object waits; 523-756 per 5 s were single-object waits)
   and 195 ms in vertex-buffer locks. The production log cannot yet say which locks they are (see 6, step 1).
3. **More helper threads would not help.** In battles the pose, texture and ground workers together use a few
   milliseconds per five seconds, and the per-frame critical path (game thread) does not contain work that is
   waiting for them. Adding threads adds wake-ups and cache traffic, not frames.
4. The render thread at 11-17 ms is the next limit once the waits are gone: it caps a 60 fps target only in the
   very worst windows.
5. Unknown: GPU load. If the GPU is at 100 % in those windows, CPU work cannot raise the frame rate there.

## 3. Optimisation opportunities and expected impact

| # | Change | Expected gain (battle frames) | Risk | Certainty |
|---|---|---|---|---|
| A | **Remove the dominant sync waits** (after measuring which locks/calls they are): answer them from mirrors/staging without draining, or wait only for the one object (`rtDrainTo`) instead of the whole queue | up to 4 ms avg / 9 ms worst of 20-29 ms: **+15-35 % fps in big battles** | medium: each sync point removed must stay exact (draw check, self-checks) | high that the time is there; which calls - to be measured |
| B | **Core placement**: ideal-processor hint for the render thread (existing code), L3-group awareness, nothing on hybrid CPUs; `[Engine] CorePlacement` switch for A/B | 0-5 % on single-CCD CPUs; 5-15 % on dual-CCD CPUs | low (soft hints; pinning only on equal multi-CCD parts, switchable) | depends on the CPU |
| C | **MergeDraws budget**: the log says many models are "left alone: memory budget"; `MergeBudgetMB = 48` merges 1.7-2k of 12.5k meshes. Try 96-128 | 1-2 ms fewer draw calls on both threads | low (ini only; costs address space, 2.7 GB of 4 used now) | medium |
| D | **InBetweenFrames on** (exists) | displayed fps up to ~2x where the game makes 30-45; +1 frame of latency | already built; was tuned earlier | high for displayed fps, none for game speed |
| E | More / different worker threads | ~0 | adds overhead | high that it does not help |
| F | Parallel render-list walking (split the passes across threads) | potentially large | **high**: D3DX effect state and the engine's lists are single-threaded by design; not recommended | low |
| G | Logic (3-4 ms) - already spread by logicspread | small | - | - |

Already efficient (no work recommended): the heap (rpmalloc), fast CRT, texture decoding, file read-ahead, ground
patches, pose updates - each is either off the critical path in battles or measured at < 1 ms/frame there.

## 5. Multi-core strategy

The game's frame is one serial chain (logic -> client -> passes -> present) on one thread, and Direct3D 9 / D3DX
effects must run in order on one thread. That allows exactly one big parallel split, which we already have
(game thread || render thread || DXVK), plus helper work that can run beside it (we have it). So "4+ cores" is
reached by **keeping those 3-4 busy threads fed and not waiting on each other**, and keeping them on good cores:

1. game thread and render thread on different physical cores of the same L3 group;
2. DXVK's threads in that group too (process affinity to the group, only on equal multi-L3 CPUs);
3. helpers on the remaining cores at below-normal priority (as now);
4. fewer sync points so the game thread stops idling while the render thread catches up.

Core counts: 4 cores = game + render + DXVK + shared helpers (works now); 6-8 = helpers get their own cores
(now: 6 workers); 12-16+ = no further gain for this game - helper work is not the limit. Dynamic detection is
already there for worker counts; it is missing only for placement (B).

## 6. Implementation plan (incremental, each step measurable on its own)

1. **Measurement build (no behaviour change)**: a `machine:` line (CPU name, cores, logical processors, L3
   groups, hybrid or not); the "D3DX calls and locks" wait split by its real cause (resource type and lock
   flags / call) and by object, every 5 s in the battle log. Baseline = the user's 4v4 numbers above.
2. **Remove the top sync waits** found in step 1, one kind at a time, each behind its own ini switch, checked
   with the draw check and the existing self-checks. Benchmark: "game thread waited on it" and battle fps.
3. **CorePlacement** (B) behind `[Engine] CorePlacement = 1`, A/B in the same save.
4. **MergeBudgetMB** test (ini only) and **InBetweenFrames** test - for the comparison with the other tool.

Benchmarks: the same save / replay, 5 minutes of the same battle, compare the `budget:` and `frames:` lines
(fps, game thread ms, waited ms, frame-length histogram) before and after each step.

## 7. More ideas (2026-11-26, after the user asked for everything possible)

The user's machines: Ryzen 5 9600X (6 cores / 12 threads) and Ryzen 7 9800X3D (8 / 16, 96 MB L3; the logs come
from this one). Both are one CCD, no P/E cores - so the L3-group part of B gains nothing there; only keeping the game
thread and the render thread on different physical cores is left (0-3 %).

Already in place, not repeated here: effect dedupe / batching / preshader cache, vertex-input dedupe, draw merging,
pose threads, render-list sort, drawgen, devpass (in-between pictures), radar and terrain-atlas mirrors (rtmirror),
pick memo, audio request index, mutex -> critical section, template / filter memos, logic spreading, file / texture /
ground work on helpers.

Ranked by expected gain in big battles (game thread 19.7 ms avg, render thread 11-17 ms):

| # | Idea | Where the time is | Expected gain | Risk |
|---|---|---|---|---|
| H | **BattleProfile**: sample the game thread (like PanProfile) in windows with >= 10k meshes; log the top engine functions every 30 s | finds the next pick / audiolimit-sized items in the user's real 4v4s on Zen 5 | none by itself - it is how the next items are found | none (measurement) |
| A | **Sync waits** split by cause, then removed one kind at a time (rtmirror-style mirrors, rtDrainTo for one object) | 4.2 ms avg / 9.5 ms worst | +15-35 % fps in the biggest battles | medium |
| I | **Shadow pass at half rate**: redraw the sun's depth picture every second frame (or only when the camera / units moved enough); reuse it on the others | 4.9 ms game thread + its share of the render thread | ~2-2.5 ms game thread, ~1.5 ms render thread on the skipped frames | medium: shadows of fast units lag one frame (16 ms) - switchable, compare by eye |
| J | **Merge in the shadow pass / larger MergeBudgetMB** - check whether merged runs also apply to the shadow draws; budget 48 -> 96-128 | shadow + views draw calls | 1-2 ms on both threads | low |
| K | **DevicePass for the game's own frame**: replay recorded device calls for materials whose D3DX effect state did not change, instead of D3DX applying it again (devpass already does this for in-between pictures, with self-checks) | most of the render thread's D3DX time | render thread -20 % (≈2-3 ms) - matters once A has removed the waits | medium-high: needs the same register-by-register self-check |
| L | **Pose / client LOD**: skeletons of units that are off screen or tiny on screen updated less often (the shadow pass still needs them if they cast into view) | client 2.8 ms + pose work in the passes | 0.5-1.5 ms | medium: visible pops if wrong |
| B | **CorePlacement** (CPU sets + ideal processor; hard pin as a test mode); DXVK's threads included | hand-offs between the two threads | 0-3 % on these CPUs | low |
| D | **InBetweenFrames on** (exists) | displayed frames | up to 2x displayed where the game makes 30-45 | already built |
| M | **GPU-bound check**: `dxvk.hud = fps,frametimes,gpuload` once in a battle | tells whether the worst windows are CPU or GPU limited | decides whether I / K or graphics settings matter more | none |
| N | Windows side (no code): Game Mode on, Balanced/High performance plan, the Zen 5 branch-prediction update (Windows 11 24H2 / KB5041587 on 23H2), HAGS on | whole machine | a few % on Zen 5 if the update is missing | none |
| O | Our own code built with `/arch:AVX2` and `/GL` + `/LTCG` (merge, drawgen, posewarm copies, culling helpers) | our code only - small share | < 0.5 ms | low; AVX2 needs a check at start (both CPUs have it) |

Not recommended: more worker threads (E); splitting the engine's render-list walk across threads (F); anything
that changes the logic's results (multiplayer sync).

Suggested order: one measurement build (H + the wait split of A + machine line + M), then A, I, J, K by their
measured share, B and D as A/B tests.

## 8. Build 112: the measurement build (step 1)

No behaviour change; only log lines (and an optional DXVK overlay).

- `machine:` once at start: processor name, physical cores, logical processors, L3 groups, P/E cores or not,
  Windows build, memory.
- `waits:` every 30 s of play: the game thread's waits for the render thread split by cause. Each wait carries the
  source line of the hook that asked for it (`rtDrain` / `rtDrainTo` are now macros passing `__FILE__` / `__LINE__`),
  whether it waited for the whole queue or one object, the game.dat return address that made the call (first one
  found on the stack, with its function start), and the d3dx9_27 return address when D3DX made it. The 16 biggest
  causes in ms a frame. Waits from threads other than the game thread are only totalled.
- `cores:` every 30 s: at each frame start, whether the render thread (when busy) was on the game thread's logical
  processor, its hyperthread sibling, or another core; and how often the game thread changed processor.
- `[Engine] BattleProfile = 1`: whole-frame sampling of the game thread (~250/s) while a frame has more than
  `BattleProfileMeshes` (8000) meshes; a `battle:` report per two minutes of sampled battle (all frames, slow frames).
- `[Engine] GpuHud = 1`: sets DXVK_HUD = fps,frametimes,gpuload,drawcalls,submissions in this process only.

Files: `src/aotr_waits.inc` (new), `aotr_rt.inc` (drain macros), `aotr_loadprof.inc` (battle profile),
`aotr_merge.inc` (30 s reports), `aotr_accel.cpp` (frame hook, parts, build 112).

## 9. First measurement (build 112, Ryzen 5 9600X, 2026-11-26) and build 113

68 battle windows with 4,000-6,200 meshes: 56.4 fps, game thread 14.2 ms, render thread 8.0 ms, game thread waited
2.7 ms a frame. Every 30 s report gave the same picture:

| Cause | ms/frame | share | what it is |
|---|---|---|---|
| `aotr_rt.inc` Effect::Begin, from game.dat 0x551896 (function 0x5517E6) | 1.0-2.1 | ~60 % | **our own** technique-mirror self-check: one Begin in 1024 drained the whole queue to ask GetCurrentTechnique. 67 logged sessions: 0 wrong |
| vb.Lock NOOVERWRITE direct lock (v107 path), from 0x539090 and 0x4D1ACD | 0.6-1.2 | ~35-40 % | the lock waits until the newest queued record naming the buffer has ran (`rtDrainTo`), sometimes then the whole queue |
| everything else | < 0.1 | ~2 % | |

`cores:` the render thread was on another physical core than the game thread at 99-100 % of frame starts (never
on the same core or its hyperthread sibling): **CorePlacement (B) would gain nothing here - dropped.**
`machine:` reports Windows 5.1 build 2600: the game exe runs in Windows XP compatibility mode.
Exit: exit() -> ExitProcess +172 ms -> our DLL unloaded +234 ms; anything after that is DXVK / driver / Windows.

Build 113:
- the technique check runs on the render thread at its place in the queue (one Begin in 64), nothing waits; a
  difference switches back to the build-112 check on every Begin. Expected: -1.5 to -2 ms of game-thread waiting a
  frame (about 60 % of it).
- the vb.Lock waits now log which queued call they waited for (`waited for a queued ...`), to decide whether they can
  be shortened safely (a draw or stream binding does not need to have run for a NOOVERWRITE write; a staged write or
  DISCARD does).
- BattleProfileMeshes default 8000 -> 4000 (the 9600X battle peaked at 6,200).

## 10. Build 113 result (Ryzen 5 9600X, 2026-11-26)

Same kind of battle (31 windows >= 4,000 meshes). Game thread waited on the render thread, by battle size:
3-4k meshes 2.14 -> 1.48 ms, 4-5k 2.81 -> 1.56 ms (about -45 %). The render-thread technique check ran 463,601
times with 0 wrong. GPU load in the heaviest fighting (DXVK overlay): ~35 % - the GPU is not the limit.

What is left of the waiting is all one kind: a NOOVERWRITE direct vb.Lock (v107 path) waiting for a queued
**vb.Unlock of the same buffer** (a staged write of that buffer still in the queue), from game.dat 0x53A4E0,
0x4D1ACD and 0x539090. Shortening it means the new lock must not overtake that staged write (a DISCARD staged ahead
of it renames the buffer) - the area of the build 90-107 corruption bugs; not to be changed without a draw-check plan.

Battle profile (2,608 frames at 4-5k meshes): ~20 % of the game thread's time is the engine's frame-cap sleep
(game.dat 0x639F9F) - at this battle size the 9600X is at the 60 fps cap; 9.7 % waiting for the render queue;
14 % in the accelerator (queuing the D3D calls). The profile of an uncapped battle (10k+ meshes) is what shows
where more speed has to come from.

## 11. Build 114: NOOVERWRITE locks no longer wait for a queued write of their buffer

The ordering itself is required by Direct3D, not by the old pillar bug: a DISCARD staged ahead in the queue renames
the buffer when the render thread runs it, so a direct write made before that would be lost. Build 114 keeps the
order but removes the wait: such a lock is staged behind the queued write (as DISCARD locks are), filled from the
buffer's mirror. Buffers up to 64 KB: whole-buffer staging (v105). Larger: only when the mirror has no undefined part
(`pad == 0`) and the lock is <= 2 MB, so the render thread's v91 byte check compares every byte the game did not write
with the real buffer before the upload. The first STALE MIRROR switches it off for the session. `[Engine]
NoOverwriteNoWait = 1` (0 = build 113 behaviour). The `waits:` lines count queued vs still-waiting locks and the checks.

## 12. Build 114 result and build 115 (big battle on the 9600X, 2026-11-26)

- NoOverwriteNoWait (build 114): after 122 queued locks the render thread's byte check found a stale mirror (a
  buffer locked in 192-byte pieces, 24-48 bytes the game did not write differed) and switched it off by itself.
  No visual fault was seen. The mirror is not reliable for these buffers -> default 0 from build 115.
- The big battle (up to 18-19k meshes): 15-28 fps, game thread 40-67 ms, of which **client 35-47 ms** (logic 1 ms,
  shadow 5, views 12-13); waiting on the render thread only 0-0.7 ms; GPU 35 %. So in the biggest battles the waits
  are not the limit at all.
- Battle profile, slow frames: **32 % in game.dat 0x5F3F18** = ParticleSystemManager::removeOldestParticles, called
  by particle creation (0x5FC44B) with (particles alive - MaxParticleCount, the new particle's priority). When nothing
  below that priority may be removed, every pass deletes nothing, yet it runs one pass per particle over the limit -
  for every particle creation attempt.
- Build 115 replaces it with the same loop that stops at the first pass that deletes nothing (every later pass would
  be identical: 0x5FC2FE returns a fixed default system, 0x44C358 only reads the system's type). Same deletions,
  same return value (checked against a model of the original on 200,000 random cases). Same address in all nine
  known game.dats; the 123 bytes are compared before patching. `[Engine] ParticleTrimFix = 1`.

## 13. Build 115 result (9600X, 2026-11-26)

`particles:` line, one 30 s window of the big fight: 861,175 particle creations over the limit called the removal
loop; 850,733 stopped at the first empty pass, skipping ~7.8 billion empty passes; 1,808 particles removed (same
deletions as the engine would make). Heaviest fighting at ~18,300 meshes, same kind of battle:

| | build 114 | build 115 |
|---|---|---|
| worst 5 s windows | 14.8-18.4 fps, game thread 55-67 ms, client 35-47 ms | 29.4-37 fps, game thread 27-34 ms, client 9-13 ms |

The battle profile is now flat: the biggest single function is 3-4 % of the game thread (0x5F449F particle code,
0x53F3B0, 0x54B500 MeshClass::Render, 0x59C080), render-queue waiting 2.4 %. No single hotspot left of the
removeOldestParticles kind; further gains would be many small ones (or InBetweenFrames for the displayed rate).

## 14. Build 116 (OFFLINE ONLY): CatchUp

Below the logic rate the game slows with the frame rate (one logic pass per drawn frame). `[Engine] CatchUp = 1`
runs one more pass of the scheduler's own logic path (back to 0x6325F8 from the draw call at 0x6326F6, edi restored
as the path pushes it again) when the simulation is a whole logic interval behind its clock; input, network and the
client update stay once per frame. Off in LAN / online games (GameLogic+0x110 = 1 or 5, the engine's own
isInMultiplayerGame 0x441B7C, checked every pass). Debt over three intervals is forgiven (no bursts), the clock never
runs more than two intervals ahead. Bytes checked: the draw tail at 0x6326F6, the logic path start, the single
`push edi` at 0x632638 and the game-mode check - identical in all nine known game.dats. `catchup:` line every 30 s.
The build is labelled "2.0 OFFLINE ONLY" (init line, ProductVersion, default ini header) at the user's request.

## 15. Build 116 result and build 117 (OFFLINE ONLY): InBetweenFrames on 60 fps game.dats

CatchUp = 1 (9600X, ~18,000 meshes): 30 s windows held 92-98 % game speed at 39-41 fps (without it 65-68 %); in the
heaviest 15 s (25.6-29 fps) about 87-97 % instead of 43-48 %. The extra pass costs ~2.5-4 ms in those frames.

InBetweenFrames was off on 60-step game.dats because it holds the game to 30 frames (one logic step each = half
speed). Build 117 allows it when CatchUp is live: each of the 30 game frames runs a second logic step (a third with
CatchUp = 2 when a game frame takes over 33 ms), so 60 steps a second with 60 pictures. In a LAN / online game the
catch-up hook sees the game mode and switches the in-between frames off for the session (`twNetOff`).

## 16. Build 117 result and build 118 (OFFLINE ONLY)

Build 117 log: CatchUp held 93-100 % game speed through the fight, but the in-between frames never ran: every 5 s
"0 in-between", "frames are cancelled by direct calls of: vb.Lock". An in-between frame is made by running the frame's
recorded calls again; the v107 direct NOOVERWRITE lock writes beside the queue, and a DISCARD run again renames the
buffer, so such a frame cannot be repeated and twOnDirectWrite cancels it - on every frame.
Build 118: while a stretch is open (in-between frames on and the frame still repeatable), NOOVERWRITE locks of dynamic
buffers are staged into it as before build 107 (whole buffer up to 64 KB, otherwise prefilled from the mirror with the
v91 STALE MIRROR check where the mirror is whole). Counted in the `waits:` lines. The loader window now says
"OFFLINE ONLY - not for LAN or online games" in its corner, ProductVersion "2.0 OFFLINE ONLY (build 118)".

## 17. Build 118 result and build 119 (OFFLINE ONLY)

Build 118: the in-between frames ran (30 game frames + 30 in-between = 60 shown, steady 16.67 ms beat), but "a frame's
own picture is on screen 116 ms after the game thread finished that frame" (80-99 ms in the fight) - the user found it
really laggy. The game thread, capped at 60, ran ahead of pictures shown at 30 game frames a second, and finished
frames queued up. Build 119: the patched frame cap reads its milliseconds from `g_capMsLive`; while the in-between
frames are on (offline, 60-step game.dat with CatchUp) it is twice the ini's (33 ms = 30 game frames), back to the
ini's value when they are switched off (Ctrl+F10) or in a network game. Logged as `fpscap: in-between frames on/off`.

## 18. Build 120 (OFFLINE ONLY): in-between frames out again, CatchUp limited to one extra step

The user: in-between frames on the 60 fps game.dat felt really delayed - remove them; CatchUp only down to 30 fps.
Build 120 undoes builds 117-119 (in-between frames off on 60-step game.dats as before, no frame cap halving, no
staging of NOOVERWRITE locks inside a stretch) and clamps CatchUp to 1: at most one extra logic step a frame, so the
game keeps full speed down to 30 frames a second and slows below that as it ships. Default ini: CatchUp = 1,
InBetweenFrames = 0.

## 19. Build 121 (TEST): CatchUpOnline

Online log (build 120): CatchUp switched itself off in the network game ("network game: off" in every line) and the
game held 99-100 % speed at ~60 fps there anyway. The user asked for CatchUp online. Read from game.dat: the logic
call the scheduler makes each pass (GameEngine vtable +0x98 = 0x6329B0) begins every logic step (sub-frame 1) with the
network object [0xDE4468]: vtable +0x54 (frame data ready) and, only if ready, its update and GameLogic::update; not
ready -> running flag cleared (0x632AF7) and the scheduler restores its sub-frame counter (0x6326DF). CatchUp's extra
pass enters at 0x6325F8 and goes through this, so it can only run steps whose commands every player has sent; when
they are not in yet it is a retry. `[Engine] CatchUpOnline = 1` (default 0) lifts the network block. Not yet tried in a
match; build labelled "2.0 TEST".

## 20. CatchUpOnline result (build 121, 2026-11-26)

A 34-minute network match (the game reported it as a LAN game, mode 1), both players on build 121 with
CatchUp = 1 and CatchUpOnline = 1: **no desync**. 62 log lines confirm the extra passes ran in the network game. Most of
the match ran at ~60 fps with 0-70 extra passes per 30 s; in the closing big fight (21:39-21:42) 1,043-1,470 frames per
30 s (35-49 fps) with 188-749 extra passes, and the game held 98-100 % of its logic rate throughout.

## 21. DXVK 3.2 (build 122)

The user's DXVK 3.2 log (RTX 4090, driver 621.35): descriptor heap binding model active (the AMD-only disable does
not apply), present timing disabled on Windows ("Absolute timing not supported"). Their first conf had vsync on
(FIFO) at 144 Hz plus `dxvk.maxFrameRate = 60` on top of the accelerator's own cap - recommended instead:
`d3d9.presentInterval = 0` + `dxvk.tearFree = True`, no DXVK limiter, `d3d9.cachedWriteOnlyBuffers = True` kept.
With that conf and build 121 the game ran at a steady 60 (300 frames per 5 s, all under 20 ms). DXVK 3.x writes
"Present mode:    VK_PRESENT_MODE_..." with padding; build 122 reads both forms (only used by the pan pictures).

## 22. Build 123: CatchUp online by default

After the 34-minute network match without desync the user asked to drop the "offline only" wording. Build 123:
`CatchUpOnline` defaults to 1 (ini and code), the "OFFLINE ONLY" / "TEST" labels are gone (release "2.0", loader
corner text removed, ProductVersion "2.0"), the ini text says it was tried in a network match with both players on
the accelerator. `CatchUpOnline = 0` still turns it off for network games.

## 23. Build 123 log (2026-11-26, RTX 4090, DXVK 3.2 mailbox) and build 124

15-minute skirmish: 53,827 logic steps in 915 s = 58.8 a second = 98 % of full speed over the whole session, including
the loading and two long stalls (2.5 s and 1.8 s) that CatchUp forgives by design. In play 99-100 % in nearly every
window, also at 41 fps in the fight at 22:19. The catch-up report divided by 30 s even when menus/loading had made the
interval longer (95 s, 40 s), so it showed 310 % and 119 %; build 124 divides by the real time since the last line.

## 24. Particles on helper threads - step 1, measurement (build 125)

The engine's particle code, read from game.dat: ParticleSystem update 0x5F5123 (vtable slots 0xBDAC38, 0xBF7A28),
particle draw 0x44C84A (slot 0xBDAC50, thiscall, ret 4) and the AotR / 2.02 particle draw 0x961DFC (slots 0xC326C8,
0xC335C8, ret 0xC). The per-particle work inside the draw is a chain of small virtual getters (0x5F449F visibility,
0x96A26A alpha/size test, 0x5F439F / 0x5F448D / 0x5F446B / 0x5F4436 value lookups) - the other tool's "particules
prep" computes exactly these values on helper threads (once for the shadow pass and the views) and the draw reads them
back. Battle profiles put the particle draw at ~5.7 % of all and ~9 % of slow frames (game.dat+44C84A / +561DFC).
Build 125 only times the three functions per stage (`particles: ms a frame` every 30 s) to size the prize before the
helper-thread version is written.

Build 125 log (9850X3D, 2026-11-26): one 30 s line before the fight - particle draw 1.1 ms a frame, all in the views
(none in the shadow pass), update 0.2 ms, the AotR draw 0x961DFC not called; the 18k-mesh fight came after the last
30 s line. Build 126 adds the particle ms to every 5 s `budget:` line ("particles X") so short fights are measured.

MergeBudgetMB default 48 -> 128 (build 126, code and default ini): the 48 MB were full in a long match (540 models left alone, ~10 % of draws shared); in short matches only ~25 MB are used, so the larger limit costs nothing there.

## 25. Particles on helper threads - step 2 (build 127, TEST, `[Engine] ParticleThreads`)

Build 126 in the 18k-mesh fight: particles 5-9 ms of a frame (peak 8.9 ms at 41.8 fps), the draw 4.0 ms in the views,
update 0.8 ms. Inside the AotR draw 0x961DFC the loop 0x961ED3-0x961FFA walks each system's particle list
([[renderer+4]+0xA4]+0x14, next [p+0x64]) and per particle calls five getters: hidden 0x5F449F (the template type at
[[p+0x3C]+8] picks the module at p+0x94 or p+0x98, vtable slot +0x10), size 0x5F439F ([p+0x9C] slot +0x10), colour
0x5F448D ([p+0x94] slot +0x14, a pointer into the module), alpha 0x5F446B ([p+0x98] slot +0x14), angle 0x5F4436
([p+0x9C] slot +0x20, times 255/2pi at 0xC829A4, _ftol2 0xA3CFA4). It culls with the camera box (copied from the
draw pass's local at 0x44C84A ebp-0x84 into ebp-0x1C...-0x34) and writes at most 512 particles into four global
arrays ([0xDEC0C8/CC/D0/D4]+0xC).

Build 127: at the first system of a pass (0x961ED3 patched, 6 bytes) the game thread lists the pass's systems from
[0xDE3744]+0x4C and wakes helper threads, which run that loop for every system into a buffer. For each system the game
thread copies the buffer into the arrays and jumps to 0x962000 - or does the system itself if no helper took it yet.
All helpers are out before 0x44C84A returns. The getters are called off the game thread only if they are in a table
made by a static check of the code (scratchpad pure.py): no memory write outside the function's own stack frame
(ebp only when it is set up as the frame), no indirect call or jump, only callees that pass the same check. The 626
functions in slots +0x10/+0x14/+0x20 of the particle module vtables 0xC31000-0xC34000 give 119 read-only ones, the
same in all 10 game.dat builds; their first 16 bytes are compared at install. Helpers load the game thread's x87
control word and MXCSR. Self-check: the first 48 systems and one in 64 after that take the engine's own loop, and
0x962000 (patched, 5 bytes) compares count, positions, sizes, colours, alpha and angle byte for byte; any difference,
or a fault on a helper, turns it off for the session. Off by default (0); -1 = helpers to suit the CPU (cores/2-2,
2-6), 1-8 = that many. The MoteurFPS dats hook 0x44C84A themselves, so it stays off there.

## 26. Build 127 result and build 128: particle systems merged into one draw (`[Engine] ParticleMerge`)

Build 127 log (9850X3D, 2026-11-27): ParticleThreads ran with 6 helpers, 94,492 systems checked against the engine,
0 different, the game thread never waited; but the fight still showed particles 9.1 ms at 40 fps. The fight had
~4,000 particle systems a frame with only ~3.6 particles each: the cost is per system (texture lookup, point
renderer setup, one draw call each in 0x962000-0x9621DD), not per particle.
Where the systems come from (user: the Eye of Sauron): AotR's EyeOfSauronNew object has an
AttributeModifierAuraUpdate with Range 999999 and RefreshDelay 1000 on every enemy infantry / cavalry / monster;
its modifier EyeOfSauronFearFar plays FX_EyeofSauronMapwide = particle system EyeofSauronMapwideFX attached to the
unit: ALWAYS_RENDER, ground aligned (exeyedebuff.tga, the "decal"), SystemLifetime 70, one particle a burst living 4.
Refreshed every second with a 70-frame life, each unit carries 2-3 such systems.
Build 128: in the prep (needs ParticleThreads) a system's call to the point renderer takes along the following
systems of the same look - texture name [[rs+0x10]+8], blend [rs+8], type [rs+0xC], flag [rs+0x80], texture
rectangle rs+0x88 (4 floats, read by 0x57D010) - up to 512 particles, in order; those systems then return 0
particles (the engine's particle count is unchanged). Not merged: across anything 0x44C84A draws another way
(0x44C813 path, SMUD, other renderers - marked while listing), and streaks (type 4, 0x57EFB0). If a merged system's
own draw never comes in that pass, merging turns itself off.

## 27. Build 129: why build 128 did nothing, and additive systems merged out of order

Build 128 log (2026-11-27): "merging ON", but not one `particle threads:` report line in the whole session - no pass
was ever listed (no fault, no self-check failure), so nothing was merged and particles stayed 8-9 ms at 44-48 fps.
Build 129 counts where each pass stops (hook reached / feature off / outside the pass, passes with nothing listed, and
every reason a system was left out of the list) in a line every 30 s.
Gothmog's Into the Fray (level 10, user: even heavier than the Eye): SpecialPowerModule, AttributeModifier
GothmogIntoTheFray on every allied infantry / cavalry / monster / horde within 350 for 30 s, FX_GothmogIntoTheFray =
GothmogIntoTheFrayBurstFX (EXBarb.tga, VERY_LOW, 1-5 particles a frame living 15, SystemLifetime 900) and
GothmogIntoTheFrayPulsingFX (FXMouthAmb.tga, ground aligned, ALWAYS_RENDER) attached to each unit: two systems a
unit, alternating in the list, so build 128's merge of neighbours could not join them.
Particle shaders (W3D ShaderClass bits at 0xD9B300-0xD9B33C, picked from [rs+8] at 0x962062): 2 / 6 / default =
src ONE, dst ONE, no depth write (additive); 3 / 7 alpha; 4 alpha test with depth write; 5 multiply. An additive draw
adds to the 8-bit target and the sum is the same in any order, so within a run of additive systems a system takes
along every later one of its look, skipping other additive ones (up to 2048 systems ahead, 512 particles). Any
non-additive system or a barrier ends the run; 0xDD3461 set (shader changed further) counts as non-additive.

## 28. Build 129 log and build 130: the deferred particle list

Build 129 log (2026-11-27): the hook was reached 7.6 million times in 30 s, never off or outside the pass, but no pass
listed a system: 10.6 million were left out as "0x44C813 path". 0x44C813 does not draw: it pushes the system (a
12-byte smart pointer entry) onto the vector at mgr+0xB8. With [0xDD1E19] set, every system with [sys+0x24] == 1 -
nearly all of them - is deferred like that; after the loop 0x44CBED draws the vector at +0xB8 and then the one at
+0xAC, each from its last entry to its first, through the same renderer call (0x44CC8C), and empties them (0x44C64A),
with 0xD9B035 cleared meanwhile. So the draw order is the list order reversed; build 127 found its jobs by renderer
and did not care, merging does. Build 130 lists the jobs in that order (the loop's own systems, then the deferred
ones backwards, then +0xAC backwards, a barrier between the phases) and checks that what the loop has already pushed
when the list is made matches the predicted start of the vector ("deferred list not as predicted" otherwise; those
systems then go to the engine's own loop).

## 29. Build 130 log and build 131

Build 130 (2026-11-27): before the fight 1,421 passes listed ~920 systems a frame and merging saved 480 draw calls a
frame (4 draws took 480 systems along), 9,665 systems checked against the engine, 0 different. In the fight every
pass refused the deferred list ("not as predicted" 2,996 times): the fight had ~7,000 systems a pass and the list of
deferred systems was capped at 4,096 (PJ_MAXJOBS), so what the loop had pushed was longer than the prediction.
Build 131: PJ_MAXJOBS 32,768, records 512 K, hash 65,536; the listing walks every node (only jobs are capped), and a
capped deferred list is refused rather than used short.

## 30. Build 131 result and build 132 defaults

Build 131 (2026-11-27, short fight of ~12,000 meshes): every pass listed in the real order (0 "not as predicted"),
19,547 systems checked, 0 different, 300 draw calls a frame saved; 56-59 fps with particles 4.6 ms a frame (earlier
fights 7-9 ms at 40-48 fps, but those were ~18,000 meshes). The user reports a much higher frame rate. Build 132 makes
ParticleThreads = -1 the default (code and ini); ParticleMerge stays 1.

## 31. Shadows (build 133, `[Engine] ShadowHalfRate`, on by default since build 135)

Build 131 log: the shadow pass is 2.6-3.2 ms of the game thread's frame in fights (1.2-1.6 ms calm), second only to
the views. UpdateShadowMap 0x47D5C9 (thiscall on the manager [0xDC7A38], one argument, called at 0x449DF5): if
shadows are on ([[0xDE4364]+0x62]) it recreates the map when the wanted size 0xD9952C differs, then renders the scene
from the sun camera [mgr+0] into the map [mgr+0x14] (0x542A40 render info, 0x53285C target, 0x517C60 scene, with
0xDD1E44 = 1 so particles skip), and when 0xDC7A3C is set a second target [mgr+0x18] with 0x47B62D / 0x47B422
(a full-screen quad, the blur copy). The views use it through 0x47BA74 (at 0x449FD7 and 0x91A3D9), which builds the
texture matrix from the same sun camera (0x534540) and hands it to the effects (0x54F0D4). The sun camera is
recomputed only by 0x47C276, called from the light-direction setter 0x47D397 (0x49A05C) and the framing setter
0x47D37D (0x48BA87, 0x48BD90).
Build 133 leaves the redraw out of a frame when the one before ran, the previous frame took over 17 ms, and the
manager (0x2C bytes), its sun camera (0x180 bytes from +8) and the wanted size are byte for byte as after the last
redraw; the views' binding counts "late changes" (sun camera changed after a left-out frame - should be 0). What is
stale on such a frame: the units' own movement of one frame. Expected: about half the shadow pass, 1.3-1.6 ms of the
game thread in fights plus the render thread's and GPU's share. The MoteurFPS dats patch 0x449DF5: off there.

Build 134 test (Phase 4 game.dat, ShadowHalfRate = 1): 236-722 shadow-map redraws left out per 30 s, late changes 0 in
every report, shadow pass 1.6-2.3 ms a frame in fights (2.6-3.2 before). Build 135 makes it the default (missing key = 1).

## 32. No particle pass in the shadow pass (build 136, `[Engine] ParticleShadowSkip`, default on)

Build 135 log, Mouth of Sauron's Dark Sorcery on ~2,500 command points of orcs: 6,778 particle systems a frame,
16-18 fps; particle draw 6.2 ms a frame in the shadow pass and 11.4 ms in the views (30 s average), shadow pass
11-18 ms a frame against 2 ms before. UpdateShadowMap sets [0xDD1E44] while it draws, and every particle drawer
(renderer table slot +0x10: 0x961DFC, 0x9624B9, 0x962A31, 0x963481, 0x963DA0) and the end-of-pass call 0x494117
return at once when it is set - nothing reaches the shadow map - but 0x44C84A still walked, queued and called every
system. Build 136 leaves that call out while [0xDD1E44] is set, after a walk of the system list finds only those
drawers (otherwise it runs, counted); [this+0xA8] is cleared as the call clears it. The log line
"particles: shadow pass - N particle passes left out" counts it.

Build 136 test: the skip ran once in 906 shadow passes - Dark Sorcery's systems use a sixth drawer, 0x9658BA
(tables 0xC3290C / 0xC336FC, slot 0 0x7AC4C8), which returns 0 in the shadow pass as well (0x9658C7 -> 0x965BB2,
xor eax,eax). Build 137 adds it, logs any drawer still not in the list by address, and splits the budget line's
particle time into update / shadow-pass draw / views draw. 0x9658BA is the GPU particle drawer (identity world
matrix at 0xDD4204, an effect pass per system through 0x5427C0, device calls [dev+0x15C] / [+0x170] / [+0x1AC]):
ParticleThreads and ParticleMerge only cover 0x961DFC, so these systems are still drawn one effect pass each.

Build 137 test: 990 of 1,073 shadow-pass particle passes left out before the fight, but in it only 174 of 487 - the
rest had a system with drawer 0x964C00 (tables 0xC32844 / 0xC336A4): the mesh-particle drawer, which has no
[0xDD1E44] check and puts each particle's model into the render list (0x50E040 / 0x50E244 / 0x50E413), so mesh
particles do cast shadows and that pass must run. Budget split in the fight: particles 28-33 ms a frame = update 0.6,
shadow-pass draw 9-12, views draw 19-20. Build 138: when the pass has to run, every system whose drawer is one of the
six that return at once is hidden from that one call ([sys+0xC] set to 6, which 0x44C964 passes over, and put back
when it returns); the mesh-particle systems are drawn as before.

Build 138 test: the fight lasted about 10 s before the game was closed, so neither the 30 s shadow-pass report nor
the battle profile (2 min, or 3,000 samples) came out; the one fight window still showed shadow-pass particle draw
10.8 ms, views 22.0 ms. Build 139 reports the battle profile after 30 s of battle or 3 s after a fight of at least
500 samples (2 s), and puts the shadow-pass counts (left out / drawn for mesh particles / systems passed over) into
the 5 s budget line.

Build 139 test (Gothmog in one game, Dark Sorcery in a second): in the Dark Sorcery fight the shadow pass ran only
for mesh particles (658-1,246 systems a pass passed over) and still cost 9.7 ms a frame - about 20 ms per shadow pass
that runs - while views particles cost 20 ms. The mesh-particle drawer 0x964C00 poses each particle's own render
object ([particle+0x8C], Set_Transform at vtable +0x54, scale 0x50E040) and puts it in the pass's render list, in both
passes. Build 140: the mesh and GPU drawers are timed on their own (budget line "of the draw: mesh particles S / V,
GPU particles S / V"); [Engine] MeshParticleShadows = 0 (opt-in) leaves the particle pass out of the shadow pass
altogether, so effect models cast no shadow. Also fixed: the timing wrapper of 0x961DFC (since build 125) dropped
the drawer's return value (the particles drawn, added to [mgr+0x5C] and handed to the particle manager); it is now
passed back.

Build 140 test, MeshParticleShadows = 1, Dark Sorcery fight, 19 fps steady: game thread 52.5 ms a frame; particles
31 ms = mesh particles 9.2 (shadow pass) + 19.5 (views), GPU particles 0.0 / 0.7, update 0.6. The mesh-particle
drawer is the whole cost. Its frame (lea ebp,[esp-0x6C]) defeats the battle profiler's stack walk, which is why
profile #2 showed only scattered leaves (string compares, the game's pool free 0x42FED0 -> 0x432270, which takes
every allocator's critical section and walks its raw-block list per free). Build 141 counts the particles each
drawer returns (0x964C00 returns [ebp+0x58], the particles it drew) per frame, to get the cost per mesh particle.

Build 140 test, MeshParticleShadows = 0: the same fight 19.0 -> 23.2 fps (game thread 52.5 -> 43.1 ms), shadow pass
11.2 -> 3.1 ms; mesh particles on screen still 19 ms. Per particle and frame 0x964C00 sets the model's colour with
0x50E040 / 0x50E244 / 0x50E413 (cdecl, by colour mode at 0x965231), which look the material parameter up by name and
build, apply and free a parameter object each time - strings and pool frees with critical sections. Build 142
(aotr_meshpart.inc) retargets the three calls (0x965277, 0x96528B, 0x9652CB) through timers that also count how often
a model gets exactly the colour of the frame before; [Engine] MeshParticleColourSkip = 1 (test) leaves those out
(same particle model, same material [[m+0xC4]+0x94], called in the frame before, same values).

Build 142 test (MeshParticleShadows = 1, Dark Sorcery): ~1,440 mesh particles on screen; 2,100-2,500 colour calls a
frame taking 27-33 ms a frame (~13 us each) - the whole mesh-particle cost - and 66-94 % of them repeat the colour
the model got in this frame or the one before. Build 143: [Engine] MeshParticleColourSkip = 1 (default) leaves out a
call that repeats in the same frame what the model just got (shadow pass then views: no particle is made or removed
and nothing else sets these colours in between); 2 (test) also a repeat of the frame before. The budget line splits
the repeats into same-frame and frame-before shares.

Build 143 tests: MeshParticleColourSkip = 2 looked normal to the user (29 fps against 23-25 with 1) - build 144 makes
2 the default. A 3,000 command point orc battle without Dark Sorcery (build 143): 13-20 fps; worst 5 s window game
thread 76.6 ms = logic 22.7 (1.8 logic steps a frame through CatchUp) + client 27.2 (particle update 9.8-11.5) +
shadow pass 6.2 + views 19.9 (particle draw 12.3: 10,706 systems and 44,000 particles a frame, 7,750 draw calls a
frame saved by merging) + mesh flush 6.3 (31,000 meshes). 1.69 million new particles a 30 s were refused at
MaxParticleCount (cheap since build 115).

Build 144 test, Dark Sorcery on ~3,000 CP of orcs, BattleProfile on: 28.6 fps steady (game thread 35 ms = logic 1.6
+ client 8.0 + shadow 3.7 + views 20.4; mesh particles 0.3 / 10.0 ms for 1,450 models; 750 colour calls a frame still
made at ~13 us). What is left:
  * each colour call that goes through re-records the model's whole D3DX parameter block (0x551F8F: [effect+0x130]
    drops the old block, the parameter list is rebuilt with string compares, Begin/EndParameterBlock and a
    GetParameterByName + SetValue per parameter) - 106,000 blocks recorded through the queue per 5 s; that, and the
    game pool's critical sections on every free (0x42FED0 -> 0x432270, contended: RtlNumberOfSetBits in the profile),
    is the remaining ~10 ms;
  * the game thread waits ~5 ms a frame for the render thread, nearly all on index-buffer locks (657 ms per 5 s,
    ~225 NOOVERWRITE locks of dynamic buffers that still have a queued write) - the wait NoOverwriteNoWait removed in
    build 114 and that was switched off again because its mirror went stale.
Both are deeper changes than the earlier ones.

## 33. Colour changes without copying the parameter list (build 145, `[Engine] MeshParticleFastColour`, default on)

0x50E040 / 0x50E244 / 0x50E413 copy the material's parameter list (0x50DF9F), set the new value into the copy by name
(0x48287A) and call 0x551F8F(container, copy), which drops the old D3DX parameter block, assigns the effect's defaults
(0x551215 -> 0x551C00) to the list, sets every entry of the copy into it by name and records a new block. Result:
defaults (+) current (+) new = current (+) new whenever the current list begins with the defaults' names in order.
Build 145: the copy (0x50E10F, 0x50E313, 0x50E4E2) is replaced by an empty vector when that holds (names compared
byte for byte), and inside the apply that follows (0x50E157, 0x50E347, 0x50E52A) the defaults call at 0x551FF2 answers
with the material's own list, which 0x551C00 assigns to itself (its first test: source == destination, nothing done).
The block is still recorded (that cost stays); the 2 x n entry copies, n x n name compares and their pool frees go.
After each fast apply the list must have the same length or one more, otherwise the path switches itself off.

Build 145 test (Dark Sorcery, ~3,000 CP): fast colour used for every change that went through (715-726 a frame, the
game's own way 0, never switched off); the colour calls 9.8 -> 1.9 ms a frame, mesh particles on screen 10.0 -> 2.0 ms;
31.4 fps (28.6 with build 144). The game thread is now held by the render thread: render thread busy 25.4 ms a frame,
the game thread waits 11 ms a frame for it (buffer locks: vb 965 + ib 780 ms per 5 s), and ~750 parameter blocks a
frame (118,000 per 5 s) are still recorded through the queue - the next cost to cut is on the render thread.

## 34. Song to Elbereth runs the 4 GB out (diagnosis, build 146)

Noldor Exiles / Sentinels of Woody End: SongToElberethBuff on every allied infantry and cavalry within 200 with
FX_HymnofElbereth (two ALWAYS_RENDER systems of 900 frames, a flare, and the Multisound GildorExileElberethSong).
Build 145 logs: AlwaysRenderMax = 15000 held the particles at 15,000 in ~2,000 systems and 60 fps, yet the address
space grew ~140 MB/s until it ran out (crash writing through a null pointer). MemoryOwners: game.dat 265 -> 1,972 MB
in 12 s; DXVK, the driver, sound and this DLL flat; rpmalloc (the C runtime's malloc) 1 MB - so the game's own arena
allocator (VirtualAlloc at 0x432499/0x4324D0 in 0x432450) keeps growing. Build 146 credits every reservation the game
makes to the first four game.dat return addresses outside the allocator (0x42F000-0x433600) and logs the six largest
chains after each memory line ("memory: game.dat took, by the code that asked").

Build 146 log: the reservations came from three chains - 1,051 MB once at the start (0x708E59 < 0x709442, not
growing), 912 MB in 16 MB pieces from 0x52F894 < 0x52F937 (sorting nodes of 0x2A8 bytes made new by 0x52F850 because
its free list [0xD9B2C8] was empty, for the sorted triangle insert 0x52F8D0) and 856 MB in growing pieces from
0x539195 < 0x53A463 (the sorting renderer's shared vertex buffer remade at "queued + needed" vertices, 0x53A3C0, the
old one kept while queued nodes hold it). So sorted (see-through) draws are queued and not handed back. Ruled out:
ParticleMerge (a system merged into another draws nothing - 0x962002 skips a count of 0). Build 147 counts the
nodes, the new nodes and the flushes (0x52EC60, seven call sites) by pass, every 5 s ("sorting:" lines).

## 35. The sorting renderer loses its over-limit records (build 148, `[Engine] SortQueueLeakFix`, default on)

Build 147 log, Song to Elbereth: flushes 8 a frame, yet 2,145 records queued a frame of which 1,464 made new. In the
flush 0x52EC60, a record of type 1 or 3 goes to the depth buckets at 0x52F4AF; if the polygons so far plus its own
reach [0xD9B2B0] it jumps straight to the next record (0x52F4C2 jae 0x52EF12), and past 4,096 records it only releases
its references (0x52F4D4: 0x52CEA0) - in both cases the record is never put back on the free list, and in the first
its hold on the shared sorting vertex buffer stays, so 0x53A3C0 keeps making bigger buffers. A game bug that only
shows with very many see-through particles. Build 148 points both cases at the flush's own hand-back 0x52F44E
(push the record; 0x52CEA0; onto [0xD9B2C8]; next) through two counting stubs; the records stay undrawn as before.

Build 148 test: no crash. New sorting records 1,464 -> 0 a frame, memory steady at ~2.13 GB through the song;
~444,000 records per 5 s over the polygon limit handed back (none over the 4,096-record limit).

Build 149: ShadowHalfRate leaves no redraw out while a building is being placed - the see-through building that
follows the cursor moves every frame and its shadow from the frame before trailed behind it (user's screenshot).
InGameUI (TheInGameUI [0xDE4830]) keeps the template being placed at +0x53C (placeBuildAvailable 0x69C630:
lea edi,[esi+0x53C], checked at install; the same offset as BFME2 1.06, whose rebuild names it m_pendingPlaceType).

## 36. CatchUp down to 20 fps (build 150, `CatchUp = 2`, the new default)

At the user's request the build-120 clamp is lifted: CatchUp = 2 allows two extra logic passes a frame (three steps a
picture), holding full speed on a 60-step game.dat down to 20 fps. A guard against the spiral (each pass makes the
next frame later): the second extra pass of a frame runs only when the first took under 3/4 of a logic interval
(12.5 ms at 60 steps, measured between the two calls of cuWantExtra). Counted in a second "catchup:" line.
Network games: unchanged - every extra pass still waits for all players' commands (0x6329B0).

Build 150 test (3,000 CP orcs): 30 s windows held 82 / 85 / 91 % game speed; the heaviest stretch ran at 20-23 fps
with 1,537 passes on 656 frames (881 extra, 279 of them second ones; the guard stopped a second one only 1-4 times
per 30 s) - 85 %. "Some stalls were forgiven" in every line: the debt was dropped whenever it passed 3 intervals,
and at 20-23 fps a frame alone is ~3 intervals. Build 151 forgives only past CatchUp + 3 intervals (5 = 83 ms).

Build 151 test: the 20-24 fps stretch held 99 % game speed (1,799 passes in 30 s on 802 frames, 996 extra, 384 of
them second ones, the guard never needed); the window with the fight's start 90 %.

## 37. LogicSpread off by default (build 152)

User, 2026-11-27: in big battles units and heroes glide with the accelerator, not without - also in builds before
CatchUp, and still with PoseThreads = 0. Pressing Pause/Break (logicspread off, log 17:07:34 / 17:08:01) stopped it,
on again brought it back. logicspread draws pictures between the logical calls of a step, so a picture can show the
units moved by one call before the call that updates their animation state has run. The frame rate in that test was
in the same range either way (44-49 fps off, 46-57 on in the same stretch). `[Engine] LogicSpread` now decides at
start, default 0; Pause/Break still switches it live; AOTR_LOGICSPREAD still overrides.

## 38. Camera drag at one speed on the 60 fps game.dat (build 153, `SteadyScrollSpeed`)

Reported: dragging the camera with the right mouse button slows down in big battles.

The engine moves the camera a fixed distance per drawn frame. The 60 fps patch makes up for its doubled frame rate only in
its caves for the arrow keys (006A2291) and the rotate/zoom/pitch steps (00839471, 00839533, 00839649), each multiplied by
00E09F18 = 0.5. The look-at translator's steps - the right-button drag (0x0083B7BE..0x0083B84C) and the screen edge
(0x0083B515..) - are untouched. So a drag at 60 fps runs twice the stock speed, and at 25 fps in a 4v4 it runs at
25/60 = 42 % of that: the slowdown the player feels.

`SteadyScrollSpeed` (aotr_scroll.inc) already scales every W3DView::scrollBy step by the usual frame time, but was switched
off on 60 fps dats (on the belief that the patch scaled the camera itself). It is now on there too, held to the step at
`30 * logicMul` = 60 fps instead of 30: nothing changes at 60 fps; at 40 fps the step is 1.5x, at 25 fps 2.4x, at 20 fps
3x, down to 10 fps (6x, the most). Arrow keys keep the patch's speed at 60 fps; drag and edge keep the speed they had at
60 fps. `ScrollSpeed` multiplies that. Self-test: `AotrScrollTest` bits 0x800000/0x1000000/0x2000000.

## 39. Recognising the game.dat and the mod without a list (build 157)
Until build 156 the engine parts went on only for a game.dat whose whole-.text hash was in `kBuilds`, so every new
mod release (palantir fix, ParQueue, AIInn_Ring, Trees) ran without CatchUp and the other hooks until it was added -
the "slow motion" on the laptop. Two separate questions were mixed up in that list:

* **Which engine parts are safe** - now answered by the code itself. `gen_footprint.py` collects every address constant
  the DLL's code names (comments and strings stripped), takes the bytes [a-32, a+64) around each (the import slots 00BD0000-00BD0BFC cut out: Windows fills them at load) in the 14 verified
  game.dats and writes their hashes to `aotr_footprint.inc` (461 windows, 51 KB), grouped by source file. A part
  needs the windows of its own file, of the helper files it uses and of `aotr_accel.cpp` ("core"). On a game.dat not in
  `kBuilds` (and whose code in memory is the file on disk) every window is hashed at start-up; a part goes on when all
  of its windows match one of the verified hashes. A changed window turns off only the parts that use it, and the log
  names the address. The logic rate comes from the game.dat itself (`[0x00D9F60C]` = 30 or 60) instead of the list.
  Leave-one-out check: with only the game.dats up to Phase 2 as reference, Phase 3, Phase 4, palantir, ParQueue,
  AIInn_Ring and Trees are all accepted with only LogicSpread off (Phase 3 changed the code at 0062E95E next to its
  hook - a correct catch); BFME2 1.06, MoteurFPS and the chat-mute build are refused. Since build 158 `kBuilds` is switched off (its entries kept only as a record,
  `/DAOTR_KNOWN_BUILDS` brings them back): every game.dat goes through this check. Confirmed in game on builds 159-160 with
  the Trees game.dat (461 of 461, everything installed, 98-100 % game speed over a 12-minute match). Build 159 removed the
  import slots 00BD0000-00BD0BFC from the windows - in memory Windows has filled them, so terrain was wrongly off on 158.
  Regenerate after adding a hook or verifying a new game.dat:
  `python3 -I src/gen_footprint.py src src/aotr_footprint.inc <verified game.dat> ...`
* **Which mod is running** - answered by a file only that mod ships (`#aotr_patch202.big` for Age of the Ring), looked
  for in the loader's folder, the game.dat folder and the `-mod` folder. The list is `[Mods]` in bfme2_accel.ini
  (`Name = pattern|pattern`), so a new mod needs no new build; without a match the `-mod` folder's name is used.

## 40. Mouse kept inside the game window (build 161, `LockCursor`)
With DXVK the game is not in exclusive full screen when `dxvk.allowFse = False` (the setting HDR on Windows 11 needs),
so nothing confines the cursor and on two monitors it slides onto the other screen. `aotr_cursor.inc` runs a thread
that every 100 ms checks the foreground window: when it is a visible, not minimised window of the game process, the
cursor is clipped (`ClipCursor`) to its client area, re-applied when the window moves or another program changes the
clip; when another program is in front, or the game is minimised or closed, the clip is released - only if it is
still exactly the rectangle we set, so another program's clip is never removed. No game code is touched, so it
works on any game.dat. `[Engine] LockCursor = 0` turns it off.
Build 163: the clip is the monitor the game window is on (`MonitorFromWindow`), not the window's client area. On a
4K desktop with DXVK the client area stayed the 800 x 600 start-up window (1520,748) while the picture filled the
monitor, so build 161/162 held the mouse in a box in the middle of the screen. `LockCursor = 2` keeps the window clip.
Each change of window or monitor is logged (class, sizes, positions, monitor count) for multi-monitor tests.

## 41. One file, no loader (build 164, `aotr_proxy.inc`)
**How the loader worked:** `bfme2_accel_loader.exe` started the game, waited for `game.dat`, slept 800 ms ("let the game
finish its own initial module loading") and called `LoadLibraryA` in it with `CreateRemoteThread`. The DLL's `DllMain`
only set its folder, created its critical sections and started `initThread`, which did the whole start-up. So the
loader's only job was to get the DLL into `game.dat` about a second after it started.

**Now:** the same source is also built as `tapi32.dll` (`/DAOTR_PROXY`, build_release.bat). `game.dat` imports 9
functions from `tapi32.dll` (all 18 game.dats checked, BFME2 1.06 too: lineAnswer, lineClose, lineGetDevCaps,
lineGetID, lineInitialize, lineMakeCall, lineNegotiateAPIVersion, lineOpen, lineShutdown); it is not a known DLL, so
Windows loads the copy in the game folder. Each export loads `%SystemRoot%\System32\tapi32.dll` on first use and calls
the real function (the ANSI name where there is one; LINEERR_OPERATIONFAILED if it cannot). Other candidates rejected:
`dinput8.dll` is already in the players' installs (a Direct3D hook: the device vtable was in dinput8.dll in both PCs'
logs), `d3d9.dll` is DXVK, `winmm`/`wsock32`/`netapi32` are imported by other DLLs too (a stand-in would need all of
their exports), the rest are known DLLs or the game's own files.

**Start-up unchanged:** `DllMain` (proxy build) returns at once unless the host is `game.dat`; then a per-process mutex
(`Local\bfme2_accel_<pid>`, both builds) lets only the first copy run, so loader + proxy together is harmless. The start
thread waits until the process is 1 s old (the loader's timing), then runs `initThreadBody` - the former `initThread`,
unchanged - inside `__try`: an exception is logged and the game goes on. When there is no `bfme2_accel.ini` beside the
DLL, the default one (built in as RCDATA 300 from packaging/bfme2_accel.default.ini) is written there, or to
`%LOCALAPPDATA%\BFME2 Accelerator\` when the folder is read-only (`aotrPath` then returns that path for the ini).
Without this, a one-file install would run with the code defaults (CatchUp off and others). Backup of build 163:
`bfme2-accelerator-build163-backup.zip`.
Build 165: confirmed in game on build 164 (two sessions, everything installed; the AotR launcher left alone), so
the loader was removed - `launcher.cpp`, `launcher.rc`, `launcher.manifest`, `build_launcher.bat`, `build_launcher_dist.bat`,
`build_preview.bat`, `build_detect_test.bat`, `prepare_art.bat` and `src/art/`. `build_release.bat` now builds only
`tapi32.dll` into `dist\` with the ini, README.txt and INSTALL.txt. The one-copy mutex stays (an old loader still
in use does no harm). The developer tools `inject.exe` / `testload.exe` (build.bat) are unchanged. Build 163 with the
loader is in `bfme2-accelerator-build163-backup.zip`.

## 42. DXVK chosen for the graphics card (build 166, `d3d9_select.cpp`)
**The two DXVK files examined:** `d3d9_old.dll` is DXVK **2.6.2** (built 2025-06-10), `d3d9.dll` is DXVK **3.2** (built
2026-11-26); both 32-bit, both export the same 17 functions, neither imports Vulkan (each loads vulkan-1.dll itself).
Both need **Vulkan 1.3**: 2.6.2 says so in its error text ("A Vulkan 1.3 capable driver is required"), and 3.2 checks
0x00403000 (Vulkan 1.3) once in code (`mov edx, 00403000`) and in addition a list of device features
("Device does not support required feature '...'": maintenance5/6, dynamicRenderingLocalRead and more appear only in
3.2). So 2.6.2 is not a fallback for cards *without* Vulkan 1.3 - it is the fallback for Vulkan 1.3 cards that DXVK 3.2
refuses. Cards with Vulkan 1.1 / 1.2 need DXVK 1.10.3 (not supplied; dxvk\\d3d9_dxvk1.dll is used when present);
without Vulkan only Windows' own Direct3D 9 works.

**How it is chosen:** `d3d9.dll` in the game folder is now a small selector. D3DX loads it at start (it imports
d3d9.dll); on the first Direct3D 9 call it asks vulkan-1.dll for every card's apiVersion / driverVersion / name (logged),
then tries `dxvk\\d3d9_dxvk3.dll` (only with Vulkan 1.3), `d3d9_dxvk2.dll`, `d3d9_dxvk1.dll`, `System32\\d3d9.dll` in turn:
each must load, create IDirect3D9 and report at least one adapter, else the next is taken (an exception is caught and
counts as a failure). The 17 exports are naked thunks that jump to the chosen DLL's function. `[Engine] DxvkVersion =
Auto | 3 | 2 | 1 | Native`. Simulated on 7 cases (Vulkan 1.3 OK / refused by 3.2 / Vulkan 1.2 with and without 1.10.3 /
no Vulkan / forced 2 / forced Native): each chose as intended. Not yet run on Windows.

**The accelerator:** it found DXVK as "the module named d3d9.dll" (render thread range and DXVK check in aotr_rt.inc,
the device-hook range in aotr_accel.cpp). Both now use `aotrRealD3d9()`: the selector's `BFME2_D3D9Backend()` export
when the selector is there, else d3d9.dll as before. The log adds "rt: the DXVK selector chose ...".

**dxvk.conf, checked against the option names each DLL carries:** the four active lines -
`d3d9.maxAvailableMemory`, `d3d9.presentInterval`, `dxvk.tearFree` are known to both; `d3d9.cachedWriteOnlyBuffers` only
to 3.2 (2.6.2 has `d3d9.cachedDynamicBuffers`, which the package's dxvk.conf now also sets; an unknown name is ignored
by DXVK). Both DLLs carry a built-in profile for BFME2/RotWK, but its path pattern needs game.dat in a folder named "The
Battle for Middle-earth II" or "The Lord of the Rings, The Rise of the Witch-king", so it never applies to an AotR
install (...\\AgeoftheRing\\rotwk). Commented-out options in the file: known to 3.2 only - dxvk.enableDescriptorHeap,
enableDescriptorBuffer, enableUnifiedImageLayouts, enableImplicitResolves, enableNvRawAccessChains,
enableNvCudaInterop, enablePresentTiming, enableNvLowLatency2, lowerSinCos, maxFrameRate, maxMemoryBudget,
d3d9.forceRefreshRate, modeCountCompatibility, adapterGroups, supportCubeDepthFormats, useFP16,
ignoreDefaultBufferLockRange, d3d8.forceLegacyBuffers; known to 2.6.2 only - dxgi.syncInterval, d3d8.batching,
d3d8.placeP8InScratch, d3d11.relaxedBarriers, d3d11.maxFeatureLevel, d3d11.disableDirectImageMapping (dxgi./d3d11./d3d8.
options do nothing for this game, which uses only d3d9). dxgi.enableHDR is in neither d3d9.dll (HDR is a dxgi option).
Added afterwards: DXVK **1.10.3** (32-bit, 15 exports - no Direct3DCreate9On12/On12Ex, which the selector answers with
"not available"; needs Vulkan 1.1, skips 1.0 adapters) as `dxvk\\d3d9_dxvk1.dll`. Of the active dxvk.conf lines it knows
d3d9.maxAvailableMemory and d3d9.presentInterval; its tear-free setting is `d3d9.tearFree` (not dxvk.tearFree), so the
package conf sets both; it has neither buffer setting, no d3d9.textureMemory and no dxvk.allowFse.

**Build 167 - start-up crash with the selector:** on the player's PC build 166 stopped with "unable to start correctly
(0xc0000005)" before the accelerator's log was written (it starts 1 s in), i.e. while Windows was still loading the game.
The players' installs load a dinput8.dll that hooks Direct3D; such an overlay can call into d3d9.dll from its own start-up
code before Windows has run d3d9.dll's DllMain - and the selector had its lock (a CRITICAL_SECTION) and the C runtime's
start-up there. Not proven (no crash details yet), but the selector now has no such dependency: an interlocked flag as
the lock (a thread already inside the choice gets "not available" instead of waiting on itself), its folder found on
first use, no C runtime start-up (`/ENTRY:SelEntry /GS-`, text formatted by wsprintf), DXVK's ordinals (20, 21, 24-38),
and every export begins with `mov edi,edi / push ebp / mov ebp,esp` so an overlay can hook it like the real d3d9.dll.

## 43. One folder for everything else (build 168)
The game folder now gets only `tapi32.dll` (accelerator) and `d3d9.dll` (DXVK selector) - the two names Windows loads
by - plus one folder, `BFME2 Accelerator`. The accelerator's `g_dir` (ini, log, texcache, filewarm.lst, marker files,
captures) is that folder (`aotrSetDir` creates it; if it cannot, the DLL's own folder as before); `g_dllDir` is the
game folder, still searched for the mod's marker file. At the first start `pxMoveOld()` moves an earlier build's
bfme2_accel.ini, texcache, filewarm.lst and logs from the game folder into it (a log already started there by d3d9.dll
moves the old one in as bfme2_accel.before-build-168.log). The selector takes DXVK from `BFME2 Accelerator\\dxvk\\`
(falling back to the game folder's `dxvk\\`), reads the ini there (or the game folder's until it is moved), logs there,
and sets - for this process only, and only when the player has not - `DXVK_CONFIG_FILE` to the folder's dxvk.conf and
`DXVK_LOG_PATH`, `DXVK_STATE_CACHE_PATH` (1.10.3, 2.6.2) and `DXVK_SHADER_CACHE_PATH` (3.2) to the folder: all three
DXVK versions read these (names checked in the DLLs). aotr_screen.inc already reads DXVK's log from DXVK_LOG_PATH.
A dxvk.conf the AotR launcher restores in the game folder is then simply not read. Chosen over merging tapi32.dll into
d3d9.dll (the accelerator would vanish whenever the launcher repairs d3d9.dll) and over packing DXVK inside the DLL
(what malware looks like to a scanner).
Build 169: the folder is named `accelerator` (`<game folder>\\accelerator`). Both DLLs rename build 168's
`BFME2 Accelerator` folder to it at start when there is no `accelerator` folder yet; build_release.bat does the same in dist\\.
Build 170: the `accelerator` folder is in the mod's folder - the argument after `-mod` on the command line (resolved
with GetFullPathNameW; a .big there means its folder), e.g. `...\\AgeoftheRing\\aotr\\accelerator` - and beside the DLL
only without `-mod`. Both DLLs use the same rule (fwModArg / selModArg) and move an earlier `accelerator` or
`BFME2 Accelerator` folder from beside the DLL once; the selector also still looks for DXVK and the ini in
`<game folder>\\accelerator` and `<game folder>` in case that move failed (another drive). FileWarm walks the mod folder
as before, which now includes the accelerator folder - the texture cache there is meant to be opened ahead anyway.

## 44. Start-up progress window (build 171, `aotr_progress.inc`)
On a cold start the menu takes longer: the virus scanner's first look at ~63,000 files (25-40 s of its work, done by
FileWarm's threads ahead of the game). A thread waits for FileWarm's walk, then 1.5 s; if more than a quarter of the
files is still to be handed out (`g_fwNext` against `g_fwWorkN`) it shows a 430 x 84 popup in the bottom-right of the
work area (WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, SW_SHOWNOACTIVATE, MA_NOACTIVATE on clicks) with a bar
and "x of y files", repainted every 100 ms. It closes when every file has been handed out (the log's "every file is
opened" test), after 3 s of flowing frames (`g_fwFlowing`: the menu is up) or after 2 minutes, and logs why. A warm
start (all files in ~0.3 s) never shows it. The exit timeline's search for the game window skips its class.
`[Engine] StartupProgress = 0` turned it off.
**Removed in build 172** at the player's request (it did not work well); the file aotr_progress.inc, its ini key and
the exit timeline's exception for its window class are gone.

## 45. Where a long AI match loses its time (analysis, 2026-11-29)
From the laptop's 16-minute big game (i5-1235U, build 160, 7 AI-side game): in the final battle (20-24 fps) the game
thread took 41-47 ms a frame = logic 12-15 + views 12-15 + shadow pass 7-9 + client 6 + ui 1 (mesh flush up to 7 ms for
3,400-4,900 meshes; render thread busy 13-16 ms, the game thread waited on it under 1 ms a frame).
- **The AI grows through the match.** modtime's sub-frame-5 subsystems, ms per logic step, from the start to the end:
  SkirmishAI 0.4 -> 6.1, sub4358 0.4 -> 2.1, AI 0.9 -> 1.6, sub3BE8 0.1 -> 1.3 (unit modules 5.1 ms a frame on top).
  SkirmishAI::update (0x6A96A0) is a thin loop: after frame 10, `0x8E3CF3` for every AI player in the list at +0xA3C, then
  `0x8EDDF6` for every entry of the vector at +0xA48. The cost is inside those. Any change there must keep every AI
  decision identical (multiplayer and replays), so the next step is the game-thread sampler (marker file DIAG_ON; its
  focus list already includes SkirmishAI 0x6A96A0, sub4358 0xB51970 and sub3BE8 0x60D77F) on a long match against
  several AI players.
- **Hitches of 150-400 ms in play** coincide with the game thread waiting 150-190 ms (per 5 s) on vb.Lock behind the
  render queue - dynamic buffers locked by BB00B4, 53A4E0, 510BD1 (and ib 538780). NoOverwriteNoWait (build 114) removed
  that wait but produced a stale mirror within 22 s; it stays off.
- **Shadow pass 7-9 ms** in huge battles: ShadowHalfRate left out only ~250 of ~760 shadow maps, because the sun camera
  follows the view while it moves (252-428 of the redraws were "sun camera changed"). Skipping those would misplace
  shadows; not changed.

**Build 173 - the profiler could not run in the release build.** A 30-minute 3 v 3 with DIAG_ON on the Ryzen 7 9850X3D
gave no `gs:` lines at all: the sampler thread is started by the RT report thread, which AOTR_PROD leaves out, and
its "heavy frame" test (30-250 ms) never held there anyway (the game thread needed at most ~16 ms a frame in play;
SkirmishAI 0.37 ms per logic step in that game, against 6.1 on the laptop). Now `startGameSampler` starts gsThread
itself in the release build, and `[Engine] SamplerMinMs` (default 30) sets the lower bound of a heavy frame - 10 on a fast PC.
Build 174: started at load time, gsThread found no game thread (g_rtMainTid is set when the render thread goes live)
and stopped ("cannot open the game thread"); it now waits for g_rtMainTid (up to 10 minutes).

## 46. NoOverwriteNoWait = 2 - the wait at vb.Lock without the stale mirror (build 175, test)
The DIAG_ON 3 v 3 profile (9850X3D, build 174) put 14.8% of the game thread's samples in `ZwWaitForSingleObject <
0x539090 < 0x50C23A`: the NOOVERWRITE vb.Lock at 0x53911B waiting for a write of the same buffer still in the render
queue (up to 3.2 ms a frame; the same wait is behind the laptop's 150-400 ms hitches). Mode 1 (build 114) queued such a
lock behind that write, staged from the mirror, and uploaded the whole range - where the mirror was out of date, outdated
bytes went over real vertex data, so it switched itself off at the first STALE MIRROR.
Mode 2 queues the lock the same way, but the record carries the mirror's bytes too and the render thread, with the buffer
mapped, writes only the bytes the game changed (staged byte != mirror byte); every other byte keeps what the buffer
holds (`rtQ2Merge`). Blocks where the buffer still equals the mirror are copied whole (no byte loop). A stale mirror is
counted, logged (first 20) and dropped (the next lock reads the buffer afresh) - mode 2 does not switch off.
Only for mirrors with no undefined part (no partial DISCARD since read), so the bytes kept are real buffer data, never
DISCARD leftovers (the v91 green ground). Left over: a byte the game wrote with exactly the stale mirror's value stays as
the buffer had it. Off by default; `[Engine] NoOverwriteNoWait = 2` to test. Watch the `waits:` lines (queued vs waited,
stale count, bytes kept) and the picture (streaks, ground, unit models).

**Build 175 test (9850X3D, short skirmish):** mode 2 ran and the merge did its job - a 176-byte-lock buffer (flags 1800)
had a stale mirror 9 times; 651 bytes (from +12 of each lock on: the game wrote only the positions) were kept as the
buffer held them, where mode 1 would have written outdated bytes over them. But only 42 locks were queued, against
18,942 that still waited (the game thread still waited 1.6-2.1 ms a frame, 53911B and 4D1C4C on top). **Build 176**
logs why each lock was refused (no mirror / dead / size / partial DISCARD / over 2 MB / staging full) and the first
buffers of each kind, so the next step can be aimed at the buffers that actually wait.

**Build 176 test (9850X3D, ~2 min skirmish, mode 2):** why the locks still waited - over 64 KB with a partial DISCARD
since (ring buffers: e.g. 220,000 bytes locked from 53A5B3) 14,896; partial DISCARD on small buffers (5,600 bytes from
53911B) 807; no mirror 188. Queued and merged: 722 - of them 349 with a stale mirror (21,588 bytes kept), up to 116 of
192 bytes per lock on a 640,000-byte buffer locked from 510C92. The game thread still waited 1.4-1.6 ms a frame
(build 174: 1.5-2.4). **Conclusion:** the waiting locks are ring buffers whose mirrors have undefined parts, and where
mirrors are complete they are often out of date - half the merged locks had to guess which bytes the game wrote. The
mirror cannot make these locks safe to queue, and the wait is mostly the render thread setting the pace (removing it
would not make frames faster while that thread is busy). Mode 2 stays as an opt-in; the default stays 0.

**Build 177 - the accelerator folder moves beside the mod folder.** At the user's request it is now
`<parent of the -mod folder>\accelerator` (for Age of the Ring `...\AgeoftheRing\accelerator`, beside `aotr` and
`rotwk`), out of reach of the mod's launcher and updater. Both DLLs (aotrSetDir, d3d9_select) compute it the same way
and move build 170-176's `aotr\accelerator` there once (then 169's / 168's places as before). A mod folder at a drive's
root keeps the folder inside it; without -mod it stays beside the DLL.

## 47. The diagnostic build (build 178, `aotr_perfdiag.inc`, `build_diag.bat`)
Goal: find what keeps the laptop (i7-8850H + Quadro P2000) from a steady 60 fps in a 4 v 4 against 7 AI, and what
grows over a long match. `build_diag.bat` builds the release accelerator with `/DAOTR_DIAGBUILD` into `dist_diag\`
(tapi32.dll + the same d3d9.dll). It is still a production build (AOTR_PROD: no hot-path counters, no per-call timers),
so the numbers are the release's; the release build contains none of this.
- **Frame records** (game thread, at each Present after the back-pressure wait - `rtPresentBackpressure` calls
  `g_dqFrameEnd`): frame length; logic, client update, shadow / views / interface passes; lock waits (`g_rtDrainTicks`)
  and Present back-pressure (`g_rtPresentWaitTicks`); logic-limiter pacing (`g_lrHeldTicks`); SkirmishAI and AI
  (`g_subT`); logic passes (`g_cuPasses`); meshes flushed; render-thread busy and time inside the device's Present
  (`g_dqRtPresTicks`, timed in `rtExec` for Present records). Ring of 8192.
- **Split of a frame**: client update outside the passes minus the Present wait = "client update"; lock waits are taken
  out of views, then shadow, then client, then logic (where they happen); "outside the game's work" = frame minus logic,
  client and pacing (engine frame limiter, message pump, Windows). A frame of 20 ms or more is put down to the largest part.
- **Every 5 s**: p50/p95/p99/longest, 1% low (mean of the slowest 1%), missed-60 count by cause with the average split,
  up to 3 SPIKE lines (>= 50 ms), thread CPU time (GetThreadTimes of game / render thread, process, other programs via
  GetSystemTimes), Windows counters through pdh.dll (loaded by name): `% Processor Performance`, `Processor Frequency`,
  `% Performance Limit`, `% Processor Utility`, thermal zones (K -> C) and `% Passive Limit`, `GPU Engine` 3D utilization
  of this process by adapter, `GPU Process Memory`, `GPU Adapter Memory`; power source, plan and power mode (powrprof).
- **Every minute** a trend line; the match's table at the next match (logicspread's new-match detection calls
  `g_dqNewMatch`) and at `exit()` (`ex_exit` calls `g_dqExit`).
- The game-thread sampler starts in this build without DIAG_ON, with SamplerMinMs default 17 (every second below 60 fps).
Checked here: the module compiles against stubbed Windows declarations (g++) and its arithmetic was run on synthetic
frames (split sums back to the frame length; cause, percentiles, spikes, trend table). Not yet compiled with MSVC.

### 47.1 First laptop result (build 179, i7-8850H + Quadro P2000, 1920x1080, 4 v 4 against 7 AI, 22 minutes)
- **Minutes 1-6: 58-60 fps** (missed-60 frames 0-2 %). From minute 7 (armies meet, 1,200-3,900 meshes a frame) it falls:
  52 -> 44 (min 9-10) -> 23-31 fps (min 12-18, the big fights) -> 37-41 (min 20-22). 1 % lows 8-15 fps throughout the fights.
- **CPU-bound on the game thread, not GPU-bound**: game thread on a CPU 97-98 % of the time; GPU 3D load 10-27 %; time
  inside Present 0.0 ms (DXVK never waited for the GPU); render thread 46-50 % busy (5-13 ms a frame); waits for it 1-2 ms.
- **Where a fight frame goes** (minute 15, 40-42 ms a frame): logic 15 ms, views 14-15 (mesh flush 5-6 for ~5,000
  meshes, particles 1.4), shadow pass 4-5, client update 5-6, interface 1. The drawing work on the game thread
  (~25 ms) is larger than the logic (~15 ms): even with no logic at all this laptop would stay near 40 fps there.
- **The worst frames (100-120 ms, about 30 every 5 s)** are frames with 2 logic passes (catch-up) of 83-94 ms logic:
  SkirmishAI 9.5-12 ms and AI 2-7 ms of it. 58 % of the logic samples are in sub-frame 5 (the subsystems: SkirmishAI
  8.4-9.5, sub4358 3.2, AI 2.4-2.6, sub3BE8 1.1 ms per step); module updates 10 ms a frame (unit AI update vt C6A5A8
  2.7 ms, horde update C5D3E0 1.2). The logic profile is flat (pathfinding 0x639340 / 0x63C4E0 / 0x63A860 ~4 % of samples).
- Game speed held at 98-100 % (catch-up: up to 697 extra passes in 30 s, 205 of them a second one in the same frame).
- **Clock**: 133-146 % of the nominal 2.6 GHz normally, down to 112 % in minutes 15-16 and 119-124 % in 21-22, with
  Windows' performance limit at 100 % - the laptop's own turbo / power budget. Power mode was "Balanced". The thermal
  zone reads a fixed 25 C on this laptop (no use).
- About 17 % of the views samples are in the accelerator's own code (tapi32.dll+07485x / +07510A / "lineShutdown" =
  the nearest export, not the function) - the record-queue cost on the game thread; to be resolved with tapi32.diag.map.
- **Measurement bugs found**: the frame record was taken at the Present, which is inside the client update, so each
  frame got the previous frame's client update; frames shorter than that (a quarter of them in the fights) were set
  aside as "inside a long engine call", and the trend table's logic and game-speed columns undercounted (speed showed
  53-76 % while catch-up measured 98-100 %). Build 180 takes the record at the end of the client update.

### 47.2 Second laptop run (build 180, the frame split fixed, 13 minutes)
The fix holds: 0 frames set aside, and the trend's game speed matches catch-up's own (99-100 %, 84 % in minute 13).
58-59 fps in minutes 2-3, 52-57 in 4-6, 37-45 in 7-10, 28-32 in the fight of minutes 12-13 (up to 3,400 meshes a frame).
In the fight the frames that missed 60 are put down to the **views 104 times, logic 17** (5 s at 12:2x). On average,
such a frame was views 13.8 + logic 6.8 + client 4.7 + shadow 4.5 + waits 2.5 ms. The worst frames, 97-109 ms, are
again catch-up frames: 2-3 logic passes for 61-76 ms of logic, plus 6-7 ms of lock waits. The game thread was on a
CPU 88-91 % of the time, the render thread 44-65 % (16 ms a frame of queue work), GPU 13-21 %, Present 0.0, clock
123-136 %, still in Windows' "Balanced" mode. Two separate limits: the steady frame rate is set by the views on the
game thread, the hitches by catch-up stacking logic passes into one frame.

### 47.3 Smoother catch-up - tried on paper, not built
Idea: run an extra logic pass only while the frame's logic stays within the cost of the heaviest pass, so the heavy
sub-frame (n5) gets a frame of its own. Simulated with the laptop's fight numbers (light passes 3-6 ms, n5 ~23 ms,
drawing 25 ms, CatchUp 2): spreading by cost raised the fps but dropped the game speed from 100 % to 76 % (the same
work in more frames needs more drawing); letting the budget grow with the debt kept the speed at 100 % but moved the
worst frame only from 59 to 57 ms. With an occasional 60 ms logic step added, both ways reproduce the laptop's
~110 ms frames (old 111, new 114 ms). So at a held game speed the hitches are not catch-up's ordering: they are single
logic steps that are themselves very heavy, and no pass ordering can split one. The code was reverted (build 180 stays).
Next: find what makes those single steps heavy (a per-pass record in the diagnostic build).

### 47.4 Per-step records (build 181, diagnostic build only)
To find what makes single logic steps heavy (47.3): `phLogic` calls `g_dqPassBegin` / `g_dqPassEnd` around every
GameLogic update; each step's record holds its length (rdtsc), sub-frame index, the twelve subsystems (`g_subT`
deltas), all unit-module updates (`g_mtTot`, added to `mtUpdate`) and the largest single module update with its
vtable. Every 5 s: steps by sub-frame (count, average, longest) and up to 3 "HEAVY STEP" lines (30 ms or more) split
into subsystems + modules + rest; the minute trend and the match table get a "steps >= 30 ms" column. The game-thread
sampler gets a "logic-long" table: samples taken while a logic step had already run 25 ms, i.e. the functions the heavy
steps spend their tail in ("rest" above). Checked with g++ against stubs (split sums back to the step length); not yet
compiled with MSVC.

### 47.5 Build 181 laptop run (i7-8850H + Quadro P2000, 4 v 4 against 7 AI, 24 minutes, power mode still "Balanced")
- **Trend:** 58-59 fps in minutes 2-5, 43-56 in 6-9, **22-23 fps in 10-12 and 19-21** (game speed 75-93 %), 30-52 fps
  between. GPU 3D 12-30 %, Present 0.0 throughout - CPU-bound. The CPU clock falls from 134-142 % of nominal in the
  calm minutes to **108-111 % in every big fight** (Windows' limit 100 %): the laptop's own power budget, ~20 % of
  single-thread speed lost exactly when it is needed.
- **Logic grows with the armies, not with what is on screen:** minutes 22-24 still 10-11 ms of logic a frame at
  1,150-1,450 meshes (minute 10: 12.7 ms at 3,900). Per logic step in the late fight: n1 2.4, n2 4, **n3 21, n4 21,
  n5 33**, n6 1.6 ms - about 420-440 ms of logic per second of game time, so at 100 % speed less than 600 ms a second
  is left for drawing.
- **What the heavy steps are (563 HEAVY STEP lines, 524 of them n5):** unit modules 29.4 ms (65 %), SkirmishAI 5.4
  (12 %), rest 4.4, AI 2.1, sub4358 2.1, sub3BE8 1.4. In 262 of them one single module update took 10 ms or more
  (vt C629BC 181 times at ~18 ms, C61FA4 17 times at ~56 ms, C60670 14 at ~19, C769EC 17 at ~12): 21 % of all
  heavy-step time; without that one call the steps still average 29 ms. The SkirmishAI is not the hitch in this game.
- **logic-long sampler (3,125 samples):** flat - the top function (0xED3F77 < 0x69AB8B < 0x625149) is 3 %, nothing else
  above 2 %. The heavy steps are many units each doing ordinary work, not one bad loop.
- **Missed-60 frames by the largest part:** logic 9,707, views 7,878, client 1,894.
- **Views in the fights:** ~32 % of the views samples are NtWaitForSingleObject and ~15-20 % accelerator code
  (tapi32+075232/075236/075AEA, "lineShutdown+328E"), all on the vb.Lock paths 0x539090 / 0x53A4E0 / 0x4D1ACD / 0x538F80.
  `waits:` 5.0-5.4 ms a frame, 98 % of it one lock a frame at 0x53911B waiting for the queued vb.Unlock of the same
  buffer (the build 175/176 dead end: ring buffer with partial DISCARD). The map file (tapi32.diag.map) is still needed
  to name the accelerator functions.
- RTTI is absent from game.dat, so the module vtables cannot be named from the binary alone.

### 47.6 Unit names for the big single updates (build 182, diagnostic build only)
47.5 found single module updates of 10-56 ms (vt C629BC, C61FA4, C60670, C769EC) in half the heavy steps, but game.dat
has no RTTI to name them. `mtUpdate` now keeps the object of the step's largest update (a module holds its object at
+8; the interface the engine calls is at +0x10) and, when that update took 5 ms or more, reads its template's name
right after the call (the object is still alive: deletion waits for the destroy list). Where an object keeps that name
is found once, as the particles find theirs: 64 distinct objects are sampled from the module updates, and the report
thread tries object+a -> template, template+b -> AsciiString data, text at +c (a, b < 0x200, c = 0/4/8), keeping the
offsets that name at least 3/4 of the objects with the most different names (SEH-guarded reads; up to 5 tries with
fresh objects). The log line `diag: unit names found - ...` gives the offsets and example names, to check they are
template names. The HEAVY STEP lines add `unit <name>`; every 5 minutes, at a new match and at exit a table lists the
single updates of 10 ms or more by module type and unit (count, average, longest, total). Checked with g++ against
stubs (fake objects in low memory: offsets 0x88/0x1C/8 found, names in the lines and the table); not yet compiled with MSVC.

### 47.7 Build 182 laptop run (43 minutes, Windows plan "High performance")
- **Unit names work:** object +0x4 -> template, template +0x64 -> name (text at +8); 64 of 64 sampled objects named,
  38 different (MenPorter, Bat, FarmTemplate, ...).
- **Power plan:** the CPU clock held 128-142 % through the fights up to minute 21 (build 181 on "Balanced": 108-111 % in
  every fight). Fights of 3,500-4,000 meshes ran at 33-40 fps (build 181: 22-25). From minute 22 to 37 the clock sat at
  103-108 % even in quieter minutes and came back to 137 % only when the game calmed down (minute 39+): the laptop's
  heat / power budget after a long load, not a Windows setting. The worst fights (minutes 31-33, 4,600-6,300 meshes)
  ran at 16-21 fps with the game speed at 65-85 %.
- **Single unit updates of 10 ms or more over the match** (the build 182 table): UlmoRainCaster 91 times, ~19 ms each
  (1.7 s in all, vt C629BC); MirkwoodDarknessCaster 18 x 11 ms (same vt); the porters (Men/Rivendell/Rohan/Mirkwood/Wild,
  vt C61FA4) 35 x 19-26 ms, up to 35 ms; the summon "eggs" (SummonRohanRohirrimEgg, ManyMeetingsSummonEgg,
  SummonEotheodEgg, vt C60670) 30-68 ms once each; MenSpellBook 8 x 20 ms; the Rivendell citadel/encampments (vt C67E2C)
  13-22 ms. About 3.5 s in a 43-minute match - hitches, not the average cost. These are mod objects (spell casters,
  resource carriers, summons): changing what they do is game logic, which must stay identical for multiplayer and
  replays - for the AotR team, not the accelerator.
- **Heavy steps** (813, 793 of them n5): unit modules 63 %, SkirmishAI 13 %, rest 11 %, sub4358 5 %, AI 5 % - still broad.
  Module types in the fights: unit AI update C6A5A8 (141 calls a frame, 3.2 ms a frame over n3+n4), C6D948 (76 calls,
  1.4 ms, n5), C66D3C (9 calls, 1.1 ms), horde C5D3E0 (0.6 ms).
- **The accelerator on the game thread in the fights** (17 windows at 43.7 ms a frame, resolved with tapi32.diag.map):
  waiting for the render thread at locks 4.7 ms a frame (NtWaitForSingleObject in the views); the lock staging work
  2.6 ms - memcpy 1.1 (the "lineShutdown+328E" samples are the CRT memcpy), rtBufUnlock 0.9 (the v105 whole-buffer
  compare against the mirror), rtDrainToAt 0.55. Small dynamic buffers staged whole: 1,055,386 locks in the session,
  **0 written outside the locked range** - the v105 compare has never found a write there (it exists because the
  engine READS outside its range; the read side needs the whole-buffer copy, the write-side compare may not).

## 48. WholeBufferCheck - the v105 compare on a sample of the unlocks (build 183 test, default since build 184)
47.7: at each unlock of a small dynamic buffer (<= 64 KB, staged whole since v105 because the engine reads outside its
locked range) `rtBufUnlock` compares the whole staging copy with the mirror, to upload bytes written outside the range.
In 1,055,386 such locks it never found one; the compare cost ~0.9 ms a fight frame on the laptop. `[Engine]
WholeBufferCheck = N` (default 1 = every unlock): with N > 1 only one unlock in N compares outside the range; the others
upload the locked range (and the slack check, v93, still runs). The whole-buffer copy at the lock stays (the reads need
it). The first outside write found on a compared unlock logs `rt: WholeBufferCheck - the game WROTE outside ...` and sets
N back to 1 for the session; the `blocks:` line counts the unlocks not compared. Risk: an outside write on an uncompared
unlock is lost until the next write there (streak / ground / model glitch for that buffer) - hence a visual test.

### 48.1 Build 183 result (laptop, 4 v 4 against 7 AI, ~41 minutes of play, WholeBufferCheck = 64)
About 1.02 million whole-staged unlocks, 1,004,946 of them not compared outside their range; on the ~16,000 compared ones
0 writes outside the locked range, no switch-back, no stale mirror. The sampler (resolved with build 183's map) puts the
time inside `rtBufUnlock` at **0.00 ms a heavy frame** at every load, against 0.66-0.80 ms in build 182 (windows grouped
by views time 1-3 / 3-5 / 5-8 / 8+ ms a frame). memcpy (0.6-1.0) and rtDrainToAt (0.2-0.5) are unchanged, as expected.
The match was lighter than build 182's (peak ~2,600 meshes), so the fps cannot be compared directly.

### 48.2 Second build 183 run and the default (build 184)
Laptop, 4 v 4 against 7 AI, ~1 h 40 min of play, peak ~8,900 meshes, WholeBufferCheck = 64: 2,174,292 whole-staged
unlocks, 2,140,319 not compared outside their range, 0 outside writes, no switch-back; the player saw no streaks,
flickering ground or broken models. Together with 48.1 that is ~3.2 million unlocks with no outside write, on top of the
1,055,386 compared ones of build 182. Build 184 makes **WholeBufferCheck = 64 the default** (code and default ini);
1 brings back the compare at every unlock. The player's own ini is used as is, so an ini written by build 183
(`WholeBufferCheck = 1`) keeps the full compare until the line is changed or removed.

## 49. Where the laptop's logic time goes (build 183 run, ~1 h 40 min, no new build needed)
The per-type module totals (`modtime:` every 30 s, 196 windows) and the sampler's focus tables were already in the log;
summed over the match (scratchpad mt.py / foc.py / ll2.py):

| module type | ms a frame | share of module time | calls a frame | us a call | sub-frames | example units |
|---|---|---|---|---|---|---|
| C6A5A8 (unit AI / movement) | 3.43 | 43.9% | 143 | 24 | n3/n4 | every unit |
| C66D3C | 1.01 | 12.9% | 8 | 125 | n3/n4 | hordes |
| C6D948 | 0.69 | 8.8% | 83 | 8 | n5 | faction spellbooks |
| C5D3E0 (horde update) | 0.63 | 8.1% | 8 | 75 | n5 | hordes |
| C67598 | 0.45 | 5.7% | 5.5 | 81 | n5 | Eye of Sauron, towers, citadels |
| C57F80 | 0.28 | 3.6% | 0.5 | 591 | n5 | casters |
| all others | ~1.4 | ~19% | | | | |

All module updates average 7.9 ms a frame. The porters and summon eggs that lead the "single updates of 10 ms or more"
table are rare spikes: 0.3-0.4% of module time in total.

Inside C6A5A8 (16% of all game-thread samples) the time is flat: the costliest leaf function is 4.9% of the subtree, the
next ones 4.4 / 4.3 / 2.1 / 2.1 / 2.0%. There is no single loop to fix or cache - it is the per-unit AI and movement work
of ~140 units a frame, at 60 logic steps a second. The only concentrated hotspot is game.dat+0x4557B4 (60% of sub3BE8: a
linear search by id through three lists at this+0xA40/A44/A48, then an array and a map, with ref-counted copies and
critical sections); sub3BE8 is ~1.5-2 ms per n5 step, ~0.2-0.3 ms a frame, so a fix there is worth little.

Conclusion for the laptop (i7-8850H): the game's logic is ~11 ms a frame on average and comes in 20-40 ms steps five
times a second (n3/n4/n5); the 1% lows of ~10 fps are those steps. Spreading them over frames is LogicSpread (units
glide - rejected); fewer steps a second changes game speed. A steady 60 fps in late AotR games is beyond this CPU; the
accelerator's own costs on the game thread are now small (WholeBufferCheck, section 48).

## 50. Particle update on helper threads - checked, not built (2026-12-01)
Size (build 183 laptop run, `budget:` lines): the particle update 0x5F5123 takes 0.9 ms a frame on average (1.0-1.5 at
20-39 fps, 0.7 at 40-49), 3.5% of all game-thread samples.

What it is, read from game.dat: 0x5F5123 = ParticleSystemManager::update - once per logic frame it walks the system
list [mgr+0x4C] with ref-counted copies (0x44C4E2 / 0x44C465) and calls each system's update (slot +0x10 = 0x5FA2CE);
a system that returns false is deleted at once (destructor, then 0x42F6A0). 0x5FA2CE: attached drawable looked up by ID
([TheGameClient]+0x40) and its bone transform taken (0x672AEE - may fill the drawable's pose cache), emission 0x5F3CCF
(GameClientRandom 0x6D343B, new particles from the memory pool, linked into shared lists), the module update 0x5F9F6D,
then 0x5F332E (alive check, which also destroys finished particles / systems: 0x7B09A1, 0x5FA0E6).

Where the 0.9 ms goes (sampler focus over the match): per-system update 74% - of that the alive check / destruction
path 50%, emission 14%, the module (particle physics) update only 1.2%; system removal 0x5F7909 (std::find over the
whole system list, then erase) 8.7%; the rest is the manager loop and its ref-counted copies. The work is per-system
bookkeeping - creating, destroying, allocating and unlinking - which writes shared lists, memory pools, the random
generator and drawables. None of it can run on another thread without locks around exactly those parts; the part that
could (particle physics) is ~0.01 ms. The linear removal search could be replaced by an index, but it is worth
~0.08 ms a frame. Not built: risk (crashes, visual differences) far above a gain of well under 0.5 ms.

## 51. The wait at NOOVERWRITE locks on the laptop - NoOverwriteProbe (build 185, test)
The build 183 laptop log (minute ~50, 20-22 fps): game thread 45-50 ms a frame = logic 18-20 + client 5.5 + shadow pass
4-6 + views 16-17 + ui 0.5, **render thread busy only 17-20 ms**, yet the game thread waited 5-7 ms a frame for it -
all at `vb.Lock` from game.dat 53911B (the W3D lock wrapper 539090, 14 callers), "waited for a queued vb.Unlock
(the newest record in the queue)", ~0.7-1.1 waits a frame of ~6-7 ms each. Section 46 concluded the wait was the render
thread setting the pace - true on the 9850X3D, not on the laptop: there it is latency (the v107 direct NOOVERWRITE lock
waits until the queued staged write of the same buffer has run, i.e. most of a frame's queue), worth ~13% of a heavy
frame.
Skipping it means handing the game staging memory for the NOOVERWRITE range and queueing the write - safe only where
the game writes every byte it locks and reads none of it (builds 175-176: some buffers get only positions written, the
rest kept). Build 185 measures that, per caller (the return address in the caller of 539090, read at the hook's
return address + 0x34; `*` = the lock's own address for other code):
- locks and waits a frame, wait ms a frame, sizes;
- the buffer's previous lock (DISCARD / NOOVERWRITE / other) for the waited ones, and whether the locked range lies past
  everything written since the buffer's last DISCARD (a fresh ring append) or overlaps it;
- a write test on a sample (first 4 per caller, then 1 in 16, 1 in 64 over 64 KB, up to 256 KB): the range is copied
  aside and filled with CDCDCDCD before the game gets it; at the unlock every dword still CDCDCDCD is counted as not
  written and restored (before the mirror takes the range), so the buffer ends as without the test. A caller that
  READS the range would see the fill for that one lock - exactly what a staging copy would do to it.
`[Engine] NoOverwriteProbe` (default 1 in build 185, 0 = off). Report: `noov:` lines with the waits: lines, every 30 s.
Next: if the callers behind the wait show "every byte written" on all samples and fresh appends, a test build stages
those (and only those) locks and queues them without the wait.

### 51.1 Build 185 result and NoOverwriteAppend (build 186, test)
Laptop, 4 v 4 against 7 AI, ~36 minutes; no fault in the probe, no new exception (the one IsBadStringPtrW line at frame
66 is in build 183's log as well). Heaviest windows: 3.4-3.8 ms a frame waited at NOOVERWRITE locks in all, of it:
- **50D057 (call at 50D052, the sorted-polygon ring: 1 MB, 0x10000 vertices; at overflow it flushes (50977A), resets
  and locks DISCARD, else NOOVERWRITE):** 3.3-3.7 ms a frame, ~1 wait a frame. The buffer's lock before every waited one
  was its DISCARD (37,199 of 37,199), every waited range lay past all written since that DISCARD, and the write test
  found every byte written in 46,974 of 46,974 samples (0 partly).
- 4D1C4C* (vb, 720,096 bytes): 0.5 ms a frame at most; ranges overlap what was written since the DISCARD and 79% of
  dwords are not written - must keep waiting.
- 53A5B3* (vb, 1.4 MB, 102-117 locks a frame): 0.02 ms; 20.7% of dwords not written (+12, +36, ... - positions only).
- 510C92* (vb, 640,000 bytes, 71 locks a frame): 0.00 ms; never fully written (46%).
- 47536B / 47512B (vb, 5,600 bytes), 538836* (ib): all bytes written, but waits are negligible.
**Build 186 (`[Engine] NoOverwriteAppend`, default 1):** for the caller 50D057 only (checked by the hook's return
address 53911B and 539090's own return address at +0x34; the bytes at 50D052 / 539118 are verified at start, else
off), a NOOVERWRITE lock that would wait for a queued write of its buffer and lies past everything written since the
buffer's DISCARD is staged instead: arena memory filled from the buffer's mirror (kept by the DISCARD's whole-buffer
staging and every unlock), the write queued at the unlock like any staged lock (the render thread locks NOOVERWRITE and
copies, in order after the DISCARD). The next appends see that queued write and are staged too. No mirror / arena full
-> the v107 direct lock with its wait. The probe stays on to show the effect ("staged and queued instead" per caller).

### 51.2 Build 186 result, the index buffer and a stack overflow (build 187)
Laptop, ~25 minutes, ended by a crash (below). NoOverwriteAppend: 376,144 sorted-polygon vertex appends staged and
queued, 0 fell back to waiting; 50D057 waited 0.00 ms a frame. The wait moved to the ring's **index buffer**: ib.Lock
538434 in the index lock wrapper 5383A0, called from 50D080 right after the vertex lock - 3.0-3.15 ms a frame in the
heaviest windows (~1 wait a frame, after the ib's queued DISCARD), 95% of all waiting. Write test 45,216 of 45,216
locks fully written, every waited range a fresh append. **Build 187** gives it the same treatment (caller 50D085 = the
return address of 5383A0, at the hook's return address + 0x30; bytes at 50D080 / 538431 verified at start) and the
probe now names the callers of 5383A0 too.
**The crash:** C00000FD (stack overflow) on the game thread at game.dat+6D2303 (AD22F0: a sin/cos rotation helper,
callers AD2393 / AD2D3C / AD2E55) in logic sub-frame 2, frame 53,852, 24:20 of the match, while the logic took 60-70 ms
steps (unit modules 17-35 ms). The game thread's stack is 1 MB (game.dat's header), so this was a deep or endless
recursion in the game's logic - not the render-side locks build 186 changed (they run in the views, not in logic).
The handler skipped its stack walk on an overflow (no room); build 187 walks the overflowed stack from a helper thread
with its own stack and logs the nearest and the most frequent return addresses, which name a recursion.
Seen once in all the test logs so far (not in builds 179-185).
Also in that run: a particle-heavy stretch at minute ~19 (00:03:55) - particles 25 ms a frame (update 14.7) with only
1,100-1,200 meshes, 15 fps: an ability with very many particle systems; worth a look with ParticleReport = 1.

### 51.3 Build 187 result and the gain so far
Laptop, ~40 minutes, clean exit, no crash (only the usual IsBadStringPtrW line at frame 66), no probe fault, 0
appends that fell back to waiting. A light match: only 7 five-second windows with 2,000+ meshes, so the fps cannot be
compared directly with builds 183/186. Grouped by meshes on screen, build 183 -> 186 (game thread waited on the render
thread, ms a frame): 4,000-5,000 meshes 4.8 -> 2.2, 5,000-6,500 5.5 -> 2.8, 6,500+ 8.1 -> 2.4. Views went down
~1.3-1.7 ms at the same mesh counts (14.7 -> 13.0, 16.1 -> 14.7) - less than the wait did - and the logic of the two
matches differed by 1-2 ms, so the fps at the same mesh count stayed about the same (25.0 / 25.1, 23.0 / 22.7).
What still waits in build 187: **4D1C4C** (vb, 720,096 bytes, function 4D1ACD: a DISCARD lock at 4D1C24, then
NOOVERWRITE at 4D1C49) - 2.4-2.5 ms a frame in this match's heaviest window (0.1-0.5 in the other runs); its ranges
overlap what was written since the DISCARD and ~79% of the dwords are not written (it updates parts of vertices in
place), so it cannot be staged like the ring; and 53A5B3 (vb, 1.4 MB, 0.8 ms; ~20% not written - positions only).
Both would need the game's unwritten bytes kept on the device (a merge of only the written dwords, e.g. with a marker
fill as in the probe) - possible, but a lost dword whose value equals the marker would be a visible fault, so not done
without a reason.

### 51.4 Build 188 - NoOverwriteAppend kept, the probe off
No visual fault in builds 186-187 (player's report: no glitches in translucent effects). NoOverwriteAppend stays on
(default 1); NoOverwriteProbe is off by default (its marker fill was a test; 1 brings it back). The stack-overflow walk
of build 187 stays.

### 51.5 Build 189 - NoOverwriteAppend reverted
With build 188 (probe off, NoOverwriteAppend on; likely the first release build of it - 186-187 were diagnostic builds)
the player reported visual issues. NoOverwriteAppend is off by default again (the lock path is as in build 184);
1 brings it back for a test. Open: what the issues were, and whether they also show with NoOverwriteAppend = 0 (then
they are not from this change). Note: with the probe on (185-187) a sampled lock's range was filled and restored;
with it off nothing else differs, so 186-187 and 188 should behave the same apart from release vs diagnostic build.
Confirmed by the player: with NoOverwriteAppend = 0 the visual issues of build 188 are gone - the change caused them
(not seen in the diagnostic builds 186-187; what they looked like is not known yet). It stays off.
Suspects, unproven: the game reading outside the locked range of the sorted-polygon buffers (staged, it reads arena
memory there - the same kind of fault as v105/v108), or a timing difference of the release build.

## 52. Client update and views - where the time goes (analysis of the build 185 diagnostic log, 2026-12-02)
From the game-thread sampler's 12 heaviest windows of the build 185 run (heavy frames 22.7-46 ms, average 29.5 ms;
values in % of the samples of heavy frames, 1% ~ 0.3 ms; accelerator names from tapi32.diag.map):
- **Client update ~16.6% (~4.9 ms):** the particle manager update 0x5F5123 5.0% (~1.4 ms; section 50: bookkeeping,
  cannot move); a chain 08BCF2 / 25BF2F -> 2457F5 -> 271302 3.5% (~1 ms); 033240 / 02FED0 2.5%; then 08527B,
  27C482, 275996, 1DB60A, 079FC4 at 1.2-1.7% each and a long tail. The accelerator itself: ~0.01 ms. No block that is
  both large and read-only.
- **Views ~33% (~9.8 ms):** the scene draw (4CE75B -> 06F48E 27.8% -> 030170 23.1% / 142990-142B40 22.1% ->
  14B500 19.9% -> 19C080 / 1A4DD0 15.6%: the per-mesh render path down to the device calls). Self time by module (top
  entries only): game.dat 2.35 ms spread over hundreds of functions (the largest, 0x44C43F/44C4BE/44C84A - an
  intrusive list link/unlink whose cost is cache misses on the owner objects - ~0.6 ms in the views, ~0.8 ms in all
  phases); waiting for the render thread 1.9 ms (vb.Lock 539090/53911B - the wait NoOverwriteAppend removed, reverted
  in build 189 for its visual issues); the accelerator 1.5 ms (CRT memcpy of staged buffer writes 0.73, rtDrainToAt
  0.47 - the spin part of those waits, pose jobs pjAddJob/pjDispatch 0.25).
- **Shadow pass ~0.9 ms listed** (memcpy 0.2) and **ui ~0.2 ms**.
**Conclusion:** neither the client update nor the views has a large read-only part (no culling or list-building
function with real self time) that could go to other cores; the time is the game's per-mesh / per-object work spread
thin, plus the lock wait. Moving more to other cores is not promising here.

## 53. The shadow map's sun camera - why it changes (build 190, measurement)
How the game frames the shadow map: every frame 0x48BA87 (and 0x48BD90) call 0x47D37D(view camera) on the shadow
manager [0xDC7A38]: it copies the player's view camera into the manager's camera (CameraClass copy 0x534AD0) and
recomputes the sun camera from it (0x47C276, ~4 KB: the light direction at mgr+8..+10, the view frustum against the
terrain through [0xDC78EC]->vtbl+0x234, then fits the sun's camera). ShadowHalfRate reuses last frame's map only when
the manager, the sun camera (0x180 bytes) and the map size are byte for byte the same - in the laptop's fights 442 of
535 redraws in 30 s were forced by a change. Build 190 records, for every such changed frame, the largest relative
change of any dword (histogram in "shadowrate:" lines every 30 s) and, every 2 minutes, which dwords change, how often
and by how much. If most changes are tiny (below ~1e-4 relative - a fraction of a shadow-map texel), a tolerance can let
those frames reuse the map with no visible difference; if they are real camera moves, only a framing margin (coarser
shadows, opt-in) would help.

### 53.1 Build 190 result and ShadowFlagFix (build 191)
Laptop, a short (5-minute), light game. Of the redraws forced by a "change", 2,156 differed only in the sun camera's dword
at +0xFC, 1 -> 0 - every other byte equal (histogram: from minute 3 on, 260-396 changed redraws per 30 s, all "under
1e-6", i.e. that dword alone). Real camera moves (cam+24 / +34 / +44 / +F0 - position and orientation, up to 1% per frame)
came only in the first minute (~70). +0xFC is the camera's cached-matrices flag: 0x47C276 sets the sun camera's
transform every frame, which clears it, even when the values are the same; using the camera sets it again - so the
snapshot after a redraw (1) never matched the next frame (0). **Build 191 (`[Engine] ShadowFlagFix`, default 1)** leaves
that dword out of the comparison (srTake zeroes it in both snapshots). Same picture: every value that frames the map
must still be equal. Expected: ShadowHalfRate skips every second redraw while the camera stands still in fights - up to
half of the 4-7 ms shadow pass there; nothing changes while scrolling. To measure in a big fight.
Build 191 result (laptop, ~3 minutes, 4,700-7,500 meshes): the flag-only changes are gone (histogram bucket "under
1e-6" 0, was 260-396 per 30 s); with the camera still the map was left out of every second frame (30 s: drawn 636, left
out 635, "changed" 0). Changes left are real camera moves (1e-5 .. 0.1 relative). Shadow pass at 5,000+ meshes 1.62 ms a
frame (25 windows) against 2.15 in the build 190 game (2 windows) - a short run, the saving in a long fight still to be
seen. No crash, no late change.
Player's report: shadows looked and moved normally - ShadowFlagFix stays on (default).

## 54. The huge fight (13,000-15,000 meshes): the "client update" is mostly waiting (build 191 diag replay)
Release run: 17-21 fps, game thread 46-57 ms = logic 11-13 + client 18-22 + shadow 2.6-4 + views 13-18. Diag replay of
the same fight: 20-28 fps at 9,700-14,100 meshes, game thread 35-44 ms, **render thread busy only 17-25 ms, the game
thread waited on it 7-10 ms a frame**. waits: lines in the fight: vb.Lock 4D1C4C (function 4D1ACD) 4.4 ms a frame,
3.3 waits a frame; ib.Lock 538836 (function 538780) 3.0 ms a frame, 1 wait a frame. The sampler puts the vb wait inside
the client update (ZwWaitForSingleObject < 4D1ACD < 4D20C6, 9.3% of the heavy-frame samples). The rest of the client
update is spread thin (particle update ~1.4 ms, many 0.1-0.3 ms functions); a ZwDelayExecution 5.3% of the samples
attributed to 645AAB is not explained yet (pacing reported 0.0 ms).
**4D1ACD** (code patched by the mod/60 fps patch - jumps into 0xBCFC00..) is a ring buffer: 30,000 vertices of 24 bytes
(720,000 bytes): when pos + count + 2 reaches 30,000 the ring restarts at 0 with a DISCARD lock (4D1C24), otherwise a
NOOVERWRITE lock at pos (4D1C49); its index ring is 60,000 indices (120,000 bytes, DISCARD 4D1C79 / NOOVERWRITE 4D1C8B,
lock returns at 4D1CA1). The build 185 probe found its locks "overlapping" what was locked since the DISCARD and ~79% of
the dwords not written - consistent with the game locking room for more vertices than it writes and advancing the ring
only by what it wrote (so the next lock starts inside the last locked-but-unwritten part). If so, the bytes it does not
write are never drawn, and the lock could be staged and queued like the sorted ring (NoOverwriteAppend) - but that
change showed visual issues in build 188 (cause not known), so this needs its own switch and a careful test.

### 54.1 NoOverwriteRing (build 192, test)
`[Engine] NoOverwriteRing` (default 1 in this test build): a NOOVERWRITE lock returning to 4D1C4C (the ring's lock at
4D1C49) that would wait for a queued write of its buffer gets staging memory filled from the buffer's mirror (kept by the
ring's whole-staged DISCARD and every unlock) and its write is queued at the unlock - the same path NoOverwriteAppend uses,
but with no "fresh range" condition (the probe saw its ranges overlap what was locked since the DISCARD - room locked but
not written). Code bytes at 4D1C49 / 4D1C24 / 4D1C30 (push 0x1000) / 4D1BF1 (cmp 0x7530) are checked at start, else off.
No mirror or no arena room -> the old wait. A "waits:" line counts the staged locks. The risk: if the game reads the
range or draws bytes it did not write in this lock, staging shows the mirror's bytes there instead of the buffer's.

### 54.2 Build 192 result and build 193
Replay of the huge fight, ~2.5 minutes, no crash; 26,241 vertex-ring appends staged and queued, 0 fell back. The wait
moved to the ring's index ring (ib.Lock 4D1CA1, 3.5-4.6 ms a frame, ~3 waits a frame) - as with the sorted ring in
build 186 - and the shared dynamic index buffer (ib.Lock 538836 in the lock wrapper 538780, 13 callers) still waited
3.4 ms a frame; in all 8.1 ms a frame, not less than in build 191 (at 12,000+ meshes 10.6 against 8.7, fewer comparable
windows). **Build 193:** NoOverwriteRing also covers the index ring (4D1CA1; bytes at 4D1C9E and the 60,000-index limit
checked); **NoOverwriteDynIB** (default 1, test) stages a NOOVERWRITE lock returning to 538836 that would wait, only
when its range lies past everything written since the buffer's DISCARD (the build 185 probe: 73,356 of 73,356 locks
written in full). The rtNPNote bookkeeping that tells "fresh" runs whenever NoOverwriteDynIB is on.

### 54.3 Build 193 result - the wait moves on; both switches off again (build 194)
Replay of the huge fight, no crash: 17,443 ring and 512 dynamic-IB appends staged and queued, 0 fell back, 0 waits left
at 4D1C4C / 4D1CA1 / 538836 - and the game thread now waited 4.8 ms a frame at vb.Lock 53A5B3 (function 53A4E0, the
1.4 MB buffer that writes only the positions of its vertices, ~20% of the dwords, keeping the rest), 92% of all waiting.
At 12,000+ meshes: waited 9.7 ms a frame (191: 8.7, 192: 10.6), 22.8 fps (191: 22.9). Each removed sync point only
moved the wait to the next lock in the frame that needs the render thread to have caught up: the game thread runs
ahead by most of a frame, and whichever lock comes first after that pays for it. The next one (53A5B3) relies on the
bytes it does not write, so it cannot be staged without a mirror that is exactly the buffer (builds 90-114, 175-176).
**Build 194:** NoOverwriteRing and NoOverwriteDynIB default to 0 (the code stays, 1 turns each on). Removing the wait
needs every sync point of the frame gone, including 53A5B3 - not possible safely; this line of work is closed.

## 55. Big fights with level-15 spellbook powers (2026-12-08, build 204+Tacitus log, build 207)
Log of 2026-12-07 (RTX 4090, Ryzen 7 9850X3D, DXVK 3.2, 2 v 2 LAN, build 204 with Tacitus wrapping the device's
Present / DrawIndexedPrimitive):
- **Slowest windows (23:24:49-23:25:19):** 29.6-37.4 fps; game thread 25.9-33.5 ms = logic 6.0-7.8 + client 2.4-3.3
  + shadow 2.5-3.2 + views 14.4-18.5; 7,650-10,680 meshes, ~7,000-7,700 draw calls after merging (400-666 shared
  draws). Render thread busy 15.3-20.5 ms; the game thread waited 8.8-11.7 ms a frame for it, at vb.Lock 53A5B3 (fn
  53A4E0) and 53911B (fn 539090) - inside the particle draw, which is why "particles views draw" read 4-10 ms there.
  Game thread own work ~18 ms + render thread ~17 ms, but frames of 27-33 ms: ~10 ms a frame is lost to the two
  threads not overlapping - the game thread runs logic and the client update (~9 ms, no device work) while the render
  thread has nothing queued, then waits at the late lock while the render thread works through the frame. Each ms
  the render thread saves comes off that wait ~1:1. The wait itself cannot be removed (section 54.3).
- **The spell-heaviest minute (23:35, 747 particle systems a frame, 3,485 particles):** particles ~1 ms a frame
  (ParticleMerge: 636 systems a frame drawn inside other systems' draw calls); 35.8-48.6 fps; but single frames of
  113, 135, 234 and 372 ms; sub-frame-5 "AI" (the pathfinder) 9.5 ms a step against 2.5 elsewhere; up to 4,886
  vertex/index buffers created in 5 s (new units / effect models). The 5 s lines cannot tell what one long frame was.
- **D3DCREATE_MULTITHREADED:** checked - game.dat's CreateDevice (0x5241B6 / 0x524222) builds its flags at 0x5240D2:
  HARDWARE (0x40) or SOFTWARE (0x20) vertex processing, PUREDEVICE (0x10) when the caps allow, FPU_PRESERVE (0x2) when
  [0xDD343C] is set - never MULTITHREADED. No device lock in DXVK to strip.

**Accelerator or game.dat?**
| | accelerator | game.dat |
|---|---|---|
| performance | rendering, particles, buffers, threads: everything client-side - where ~2/3 of a big-fight frame is | logic only (units, AI, damage, pathfinding) - must give bit-identical results |
| stability | every hook byte-checked at start, self-checks, ini switch per part, the log says what ran | no self-checks; a mistake is a desync or a crash for everyone |
| compatibility | one DLL for every AotR game.dat (code check), works beside Tacitus | every player must have the same game.dat; the AotR team owns it |
| complexity | medium per item, reversible by ini | high: binary patches, re-verification of every later AotR release |
Rendering and frame pacing belong in the accelerator. Logic costs (a caster's update, the pathfinder, a summon's object
creation) are game logic: making them cheaper means changing the mod's data or game.dat for everyone - for the AotR
team, with the hitch report's names as the evidence (section 47.7 already listed UlmoRainCaster at ~19 ms an update).

**Build 207:** `aotr_hitch.inc`, `[Engine] HitchReport` (default 1), `HitchMs` (default 100). At every frame start
(stBegin(1)) the frame that ended is measured from counters the other timers keep (logic / client / stage ticks, the
render-thread wait and busy time, logic passes, meshes, buffers / textures created, files opened, the 12 subsystem
timers); mtUpdate keeps the largest single module update of the frame and, at 5 ms or more, the unit's template name
(object +4 -> template, +0x64 -> name, text at +8 - build 182's calibration, accepted only if it is an identifier).
A frame of HitchMs or more goes into a 32-entry ring; the budget thread prints up to 6 a 5 s and a 30 s summary by
cause (one unit / a subsystem / many units / waiting for the render thread / views / shadow / client / ui / outside)
with the units seen most often. Frames of 3 s or more (loading, pause, minimised) are only counted.
**Next, by what the hitch report and a RenderProfile run show:** if the render thread's time in a big fight is mostly
D3DX (BeginPass / CommitChanges, ~38 % of its executing samples in the November profile at light load), idea K -
DevicePass for the game's own frame - is the lever (est. render thread -20 %, which comes off the game thread's wait
1:1); if one unit type makes the hitches, its data is for the AotR team.

## 56. Idea K, step 1: repeated BeginPass calls (build 210, measurement)

**The data (2026-12-08, 4-player online game, build 209, 9600X + RTX 3070, RenderProfile on).** Big fights
(5,000-8,700 meshes, 44-55 fps): render thread executing 51-57 % of its samples; by module d3dx9_27 44-47 %, DXVK
(d3d9_dxvk3) 23-25 %, tapi32 19-20 %, ntdll / msvcrt ~10 %; by queued call fx.BeginPass 25-31 % (in d3dx9 ~53 %,
tapi32 ~26-31 %), fx.CommitChanges 23-24 %, parameter blocks 12-13 %, dev.DrawIndexedPrimitive 12.5 %, effect
parameter runs ~8 %. The game thread waited ~1.25 s per 5 s at vb.Lock (`texjobs: ... waited ... vb.Lock`). The two
other players: Mitchel (5600X + RX 6600) 17-40 fps in late fights, game-thread bound (SkirmishAI, views stalls of
0.3-1.7 s with the render thread idle); Wesly (9600X + RTX 3070) ran with the render thread OFF ("ID3DXEffect vtable
does not match this d3dx9_27 build"), lowfx / allocator swap / fastcrt also off - his d3dx9_27 or msvcr71 differ.

**Why not a recording replay for the game's own frame.** devpass (section 7 idea K as first written) replays device
calls in a second pass, after D3DX has made the frame once; D3DX is left exactly as the first pass left it. In the
game's own frame D3DX's own state (the open pass, its dirty flags) would no longer match what it was told, and
d3dx9_27 is a closed binary (no Microsoft copy here to read its structures; the local ones are Wine's). The only
black-box-consistent way to skip its work is to keep a pass OPEN across batches: leave out EndPass / End / Begin /
BeginPass between two batches of the same (effect, technique, pass) and let the CommitChanges that follows upload
what was written in between (written inside an open pass = dirty). Equal to the game's own sequence when the
BeginPass left out would have set only (a) states / textures / samplers / shaders the device already has and (b)
float constants of parameters written since the last commit. With Begin's state saving (flags without
DONOTSAVESTATE) the End's state-block restore is left out as well; that is equal only if nothing else changed the
device in between - counted separately.

**Build 210 (`aotr_passprobe.inc`, `[Engine] PassProbe` = 1, `PassProbeEvery` = 4).** In one frame in 4 the render
thread keeps a copy of the device state (`PrDev`: render states, textures, texture stages, samplers, shaders, float /
int / bool constants) from the game's own queued device calls (`prBefore`, before every record) and from the device
calls D3DX makes inside Begin / BeginPass / CommitChanges / EndPass / End (`prOpen` / `prClose` around those five
records: the devpass recorder `g_dvr` pointed at a buffer of its own while no devpass stretch is open; the constant
short form is off because curOp = 0). A state block applied (End with state saving, the game's own Apply, Reset)
makes the copy unknown. Between two BeginPass of the same effect, pass and technique (GetCurrentTechnique asked at
each BeginPass) the gap is classified: only float parameter writes / the same parameter block again / another block
/ int, bool, texture writes / the game's own device calls (constant uploads among them flagged) / another effect's
pass (not a repeat). Each repeated BeginPass is compared with the copy: nothing new, only float constants changed,
a state changed (render state / texture / stage / sampler / shader or int-bool constant), or not known. Every 30 s
three `passprobe:` lines: calls and ms a frame of the five effect calls, Begin with state saving, CommitChanges that
set states (tells whether D3DX's CommitChanges re-applies state assignments of dirty parameters), the repeats by gap
kind with their classes and the ms that could go (BeginPass + the EndPass / End / Begin before it), the kinds of
state change, and why the others are not repeats. Measured times include the listening (dvNote memcpy).

**Step 2 (next build, from this data).** For the gap kinds where repeats only ever change constants: keep the pass
open - at an EndPass, look ahead in the queue; if the next pass calls of that effect are End / Begin / BeginPass of
the same pass with only allowed records between, skip them and issue CommitChanges where the BeginPass was (if no
CommitChanges follows before the draw). A rolling audit (one repeat in N made the old way and compared) keeps it
honest. If the "another parameter block" kind dominates and changes states (materials), step 2 wins little and the
next lever is the parameter blocks themselves (12-13 %).

**Build 211 (after the first build-210 log, 2026-12-08 23:53, light scene).** Two probe bugs: (1) frames were counted
at every record with flag bit 0 - build 197 sets that bit on staged DISCARD unlocks (kind 3) - so ~8 "frames" per real
frame; now only op 17 / 393 count. Real numbers in that log: ~600 BeginPass (~0.9 ms) and ~1,900 CommitChanges
(~0.9 ms) a frame at 2,000-3,100 meshes. (2) Every Begin saves state (74 of 74), so every End applies a state block and
the copy was invalidated - all repeats "not known". Keeping the pass open leaves that End out too, so its apply now
leaves the copy as it is (`prWalk(..., keepApply)` for the End of the run's own effect). Seen anyway: 89-95 % of
BeginPass calls are repeats; nearly all have texture or int / bool writes in between; ~1 in 3 CommitChanges sets
states (D3DX's CommitChanges re-applies state assignments of dirty parameters - good for step 2). Texture and int /
bool gaps are now separate kinds; the first line lists which states CommitChanges sets.

**Build 211 big-fight result (2026-12-09 00:00, 11,000-14,000 meshes, 12-19 fps).** Render thread busy ~31 ms a frame,
game thread waited ~16 ms. A frame: BeginPass 3,334 (5.4 ms), CommitChanges 8,061 (4.2 ms), Begin / EndPass / End
9,928 (0.6 ms); every Begin saves state. 96 % of BeginPass are repeats, ~95 % with texture writes in between; of
3,074 such repeats 3,020 change a state (shaders / int-bool constants 3,130, render states 1,103, textures 893,
samplers 50 - counted per repeat and kind). CommitChanges set shaders in 2,980 and textures in 116 of 8,061 calls,
render states in none: D3DX re-evaluates shader and texture assignments of dirty parameters at CommitChanges, not
render-state expressions. Keeping the pass open would leave render states of the previous material: only ~53
repeats a frame (0.07 ms) qualify. **Idea K as "keep the pass open" is dropped.**

**Build 212: material count.** `prMatKey` hashes a BeginPass's output without float constants (and without state
block calls) plus effect / technique / pass. Per sampled frame: distinct materials; per run (chain of repeats of one
pass): switches now and distinct materials (= switches if sorted inside the run); runs with ALPHABLENDENABLE (rs 27)
on counted apart (order fixed). If sorted runs would switch far less, the next step is sorting the batches of a run
by material where the engine's order does not matter (opaque only), then leaving out the BeginPass of a repeated
material.

**Build 212 result (2026-12-09, fight, partly covered).** ~1,101 BeginPass a frame, 131 distinct materials. Inside
runs: 445 material switches now, 115 sorted. Sortable (non-blended) runs hold only 266 BeginPass: 73 switches now, 7
sorted; 172 BeginPass with blending on. Sorting would save ~0.1 ms a frame: **not built**. But ~60 % of BeginPass
(1,101 - 445) already repeat the previous material, while build 211 found a changed state in ~98 % of repeats. Likely
reason: the build-211 compare is against the device right BEFORE the BeginPass; the previous batch's CommitChanges
switched shaders (30-40 % of calls) and the next batch's own CommitChanges sets them again before its draw.

**Build 213: what the draw meets.** For each repeated BeginPass (sampled frame), every state id it sets to something
the copy does not hold (or does not know) is put in a bit set (`g_prPend`: render states 0-255, textures 256-275,
TSS 276-539, samplers 540-819, shaders 820-821, int 822-853, bool 854-885, float regs 886-1397). Any later set of that
id before the draw (CommitChanges walk, the game's own device calls) clears it - the same call would come with the
BeginPass left out. At a draw (ops 81-84): empty = elidable (time dt + gapT counted); else the kinds left; only
not-known bits left = not known; another BeginPass before any draw, or Present / in-between pictures / a lost copy,
are counted apart. Fifth "passprobe:" line. Caveat: with the pass kept open, CommitChanges is assumed to make the same
device calls; float constants left over may still be uploaded by it (parameters written in between are dirty), so the
float count is an upper bound on trouble.

**Build 213 result (2026-12-09 00:16, fight 8,800-15,000 meshes, 17-25 fps).** Render thread busy 20-24 ms, game
thread waited 11-13 ms. A frame: BeginPass 4,974 (6.9 ms), CommitChanges 11,144 (6.9 ms), Begin / EndPass / End 14,880
(0.85 ms); 4,898 repeats (a SetTechnique of the same technique before every one), 4,701 with texture writes in between.
At the draw: 2,749 (56 %) the same -> up to 3.88 ms a frame. Left differences (per repeat): render states 1,575,
textures 843, shaders / int-bool 512, float 95, samplers 46, stages 0. Commit set shaders 4,550, textures 116, render
states 0. Note the category precedence (DEV > TEX > MAT ...) hides int / bool writes inside "texture parameters".

**Build 214: kept-open outcome by the whole gap.** With the pass kept open, the CommitChanges before the draw sets
textures / shaders / constants of the dirty parameters, never render states, stages or samplers. So a repeat is "could
go" when at the draw nothing is left, or only textures / shaders / constants (no unknown). Counted by the full gap
mask (`P.gap & 0xFF`: F S B M T D C Q), top 8 gaps with same / Commit-fixes / not and their time (BeginPass + End /
Begin), plus the render states left most. Step 2 needs a predictor known before the BeginPass; if the "not" cases sit
in gaps with M (int / bool / values) or B (blocks) while F/T/Q gaps are clean, the rule is simple. Assumption to audit
in step 2: a kept-open CommitChanges makes the texture / shader calls the BeginPass would have.

**Build 214 result (2026-12-09 00:20-00:24, battle at 40-50 fps, ~1,000 repeats a frame; not the big fight).** Could
go with the pass kept open: 57-70 % (same at the draw 35-43 %, Commit-fixable 15-35 %), up to 0.8-1.2 ms a frame at
that load. "Not": almost only render states - CULLMODE (22) 235-339 a frame, ALPHABLENDENABLE (27) and
ALPHATESTENABLE (15) 70-127 each, then 19 / 20 / 24 (blend factors, alpha ref); samplers 18-77, stages 0. By gap mask:
FBMTQ (floats + another block + int/bool + textures + SetTechnique) is ~80 % and splits ~50 % same / ~12 % fixable /
~38 % not, so the gap KIND does not predict; FMTDQ (game's device calls) is ~95 % fixable.

**Build 215: a guess from the gap's VALUES.** The render states come from parameter values; if the gap before a
BeginPass wrote exactly what the gap before the previous BeginPass wrote (same handles, values, parameter blocks),
the parameters stand as before and so do the render states. Hashes over the gap (`R.h[3]`, previous `R.hp`, valid
`R.hv` only when the previous BeginPass was itself a repeat): 0 = non-float non-texture writes + block keys; 1 = the
same without blocks; 2 = everything but textures. At the draw each "said same" is scored wrong (render state / stage
/ sampler or not-known left), Commit-fixable or the same. Step 2 only on a guess with zero wrong. Caveat: block keys
are identities, not contents - a re-recorded block under the same proxy index would fool guess 0 (blocks recorded
through the queue: ~60-900 per 5 s), so an EndParameterBlock (kind 5) clears `R.hv`: the guess right after it is not made.

**Build 215 result and close (2026-12-09 00:28-00:31, battle at 40-50 fps, up to ~2,000 repeats a frame).** Kept-open
ceiling 64-70 % (1.3-1.9 ms a frame). Guesses before the BeginPass, "said same" a frame (wrong / Commit fixes / same):
0 (int-bool-values + blocks) 120-270 (3-9 / ~80 % / rest), ~0.3 ms; 1 (without blocks) 400-1,000 with ~30 % wrong;
2 (with floats) 3-13, 0 wrong. Render states the pass sets depend on per-object float parameters too, so the only
zero-wrong guess is useless and the useful one is not safe. **Idea K closed in build 216.** A replay cache (remember
the render states a material's pass sets, leave the BeginPass out and set them directly) could reach the 3-4 ms of a
big fight but needs D3DX passes kept open across SetTechnique / ApplyParameterBlock, which cannot be checked here;
not pursued. PassProbe is now opt-in (`[Engine] PassProbe = 2`; the old default 1 means off).


### 57. Build 216 result: a stack overflow in the reaction weapons (build 217)

LAN game, 2026-12-09 22:04, frame 58894, logic sub-frame 1: C00000FD on the game thread at game.dat+6D2CE6, 16,257
return addresses on 1,012 KB, the same 14 repeated 1,082 times. The circle: FireWeaponWhenDamagedBehavior::onDamage
(0x885CD5, return 0x885D8B) -> createAndFireTempWeapon (0x6CF3D2 -> 0x6CEF6D -> 0x6CC915) -> the weapon nugget
(0x6CCF1A) -> area damage over the objects in range (0x90DEFA / 0x90E246) -> the object's damage (0x698E7D, 0x697E50,
0x6B4E57) -> body -> damage modules (0x8C436F) -> onDamage again. About 0.94 KB of stack a level. Game logic and mod
data; nothing of the accelerator on it (0x435DC4 / 0x43017D in the list are stale frames of LeaveCriticalSection and
the game's free).

Build 217 (aotr_reactguard.inc): a jump at 0x885CD5 (8 bytes the same in all 33 AotR builds at hand and 2.02) counts
the nesting; past ReactionDepth (16) levels, or 16 x that many reactions since the outermost hit, onDamage returns
without firing. Deterministic, so lockstep games stay in step among players with the same build.

### Build 219: ShadowHalfRate made moving shadows stutter at a steady 60 fps

User report: unit and hero shadows stutter or move unevenly while the units themselves move smoothly, also at a
stable frame rate. Cause: the one-frame 17 ms test of ShadowHalfRate. At the 60 fps cap frames are 16.7 ms with ~1 ms
jitter, so about one redraw in four was left out (build-217 log, 58-59 fps: 336 of 1,396 per 30 s), and skipping
changes the next frame's time, so the pattern was irregular. Bones and positions advance every frame; the shadow map
only on the drawn frames. Build 219: default 0 (redrawn every frame); 1 = only under sustained heavy load (32-frame
average above 28.6 ms on, under 22.2 ms off, 2 s hold), then a strict every-second-frame cadence.

### Build 221: a sound deleted over and over (stack overflow, build-220 LAN game)

Build-220 log, frame 180141, logic sub-frame 0: C00000FD, 42,965 return addresses, the circle 0x45F7D0 -> 0x45F4E0
(MilesAudioManager release of a playing sound) -> 0x45E1A5 (channel slot release) -> 0x450762 (Release, count at
[obj+4]) -> 0x4A889E / 0x4A882F (the sound's destructor) -> 0x45F7D0, 5,367 times (0x45F4EA and 0x6807C8 in the
list are stale: the SEH prolog's return address and an uninitialised local). The slot ([mgr+0xBD4] + index * 0x48)
holds its sound as a plain pointer (0x460526); with [slot+3] set, 0x45E1A5 takes a temporary reference (0x671FB0),
notifies (0x45D456), releases it and only then clears [slot+3] (0x45E1F9). A sound whose last reference was just
released is resurrected and deleted again, endlessly. Same bytes in the stock game.dat. aotr_audioguard.inc: a jump
at 0x45E1CE drops the notification when [[slot+0x14]+4] <= 0.

