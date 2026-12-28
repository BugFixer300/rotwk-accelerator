BFME2 Accelerator - DIAGNOSTIC build for a 7-AI game, 15 December 2026
======================================================================

Base: build 222 + profiler + ParticleLod v2 (not the 240 fps line). It only measures.
Not compiled here (needs VS2022) and not yet run in the game.

1. Build
--------
Run src\build_diag.bat (Visual Studio 2022 C++ Build Tools, as for build_release.bat).
Result: dist_diag\tapi32.dll and dist_diag\d3d9.dll. Keep src\tapi32.diag.map.

2. Install
----------
- Back up tapi32.dll and d3d9.dll from the game folder, then copy the two new ones in.
- Leave the accelerator folder and your bfme2_accel.ini as they are. No ini change is
  needed: the profiler and freeze catcher are on by themselves.
- Check only that these are NOT on (they distort the measurement):
    no file called DIAG_ON in the accelerator folder
    LoadProfile, RenderProfile, BattleProfile, PanProfile, GpuHud = 0 (the defaults)
- Delete or move the old bfme2_accel.log.

3. Play
-------
- Your 7-AI skirmish, maximum graphics. 30-40 minutes or more, until it is slow.
- Once, in a big fight, keep the camera still for about 30 seconds.
- If it freezes, just note the game minute. The log catches it by itself.
- End the match and quit through the menu. If it crashes, send the logs anyway.
- fps will be a little lower than normal. Do not use this run to compare fps.

4. Send back (zip them)
-----------------------
- accelerator\bfme2_accel.log
- accelerator\bfme2_accel_profile.log
- src\tapi32.diag.map   (names the accelerator's own functions)
- your game.dat         (so I can look up the exact code; one time only)
- resolution, V-sync on/off, map name

Do not start the game a second time before copying the logs: the profile log is renamed
to bfme2_accel_profile.prev.log at the next start, and deleted at the one after.

5. What it records
------------------
bfme2_accel.log ("diag:" lines, every 5 s and a table per minute)
  fps, percentiles, 1% low; logic, client, shadow, views, interface, waiting for the
  render thread, pacing, Present; render thread busy time; every logic pass of 30 ms or
  more split by subsystem and unit; CPU clock, GPU load, video memory; each freeze in
  one line ("freeze: F1 ...").
bfme2_accel_profile.log (every 30 s, and per freeze)
  up to 1000 samples a second of the game thread, about half that of the render thread;
  functions, callers, call paths; logic by subsystem, module type and unit; time per
  computer player; objects in the game by type; a full block for each freeze.

6. Limits
---------
- Not split out: time per draw call type, or weapons / damage as a group of their own.
  They show up as functions and call sites instead.
- If game.dat's AI update code differs, the time per computer player and the object count
  switch off with a "diagdeep:" line. Everything else still works.
- Size: roughly 10-15 MB an hour for the profile log (estimated from an earlier log,
  about 90 KB a snapshot, plus the freezes). At 150 MB it slows down by itself.
- Cost: the sampler halves its rate if it holds the game thread more than 4 % of the
  time. The extra samples during a freeze are on top of that. Both are logged.

Optional ini keys under [Engine] (defaults in brackets):
  DiagProfile (1), DiagProfileHz (1000), DiagProfileStackKB (32), DiagProfileFreezeMs (250),
  DiagProfileSpikeMs (40), DiagProfileMaxHeld (40 = 4 %), DiagProfileMaxMB (150)
  ProfileBurstUs (500)
