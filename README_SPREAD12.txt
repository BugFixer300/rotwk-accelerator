BFME2 Accelerator - SPREAD 2-12 + UNRELENTING SUN + COLLISION + CATCH-UP + TARGET SEARCH v2 + WATER REFLECTION test build, 16 December 2026
=============================================================================

accel_ls_anim_build_v2 plus two fixes from the 1 hour 7 AI test.
Not compiled here (needs VS2022). Not yet run in the game.
v2: after an expensive spell the whole logic step could land in one picture. Fixed.

1. LogicSpread over the whole step
----------------------------------
The heavy logic used pictures 2-6 of 12. In big fights those five took 28 ms each, the game fell
behind and ran 4-6 parts in one picture (60-90 ms). Now pictures 2-12 share it.
Same updates, same order. Expected (simulated with the test's numbers): worst picture about 30 ms
instead of 80-90 ms. Average fps stays about the same.

2. Unrelenting Sun
------------------
8,000-10,000 effects end together and the game searched its whole list for each.
Now each is found directly. Drawing only. Expected: 0.1-0.25 s less in those pictures.

Build
-----
src\build_diag.bat (with measurements) or src\build_release.bat (for playing).

Settings (bfme2_accel.ini, section [Engine])
--------------------------------------------
LogicSpread = 1     new, pictures 2-12 (default)
LogicSpread = 3     yesterday's version, pictures 2-6, to compare
LogicSpread = 2     oldest version, glides
LogicSpread = 0     off
ParticleIndex = 1   find ending effects directly (default, also when the line is missing)
ParticleIndex = 0   off

Test
----
1. Diagnostic build, 7 AI, about 30 minutes with big fights. Watch for gliding and stutter.
2. Cast Unrelenting Sun on a big army and let it run out.
3. Save in a big fight, load it, play on for a few minutes. A save can now fall in the middle of a
   logic step more often than before.
4. Online only after 1-3 are fine, and then all players with the same version.

3. Unit collisions (new)
------------------------
bfme2_accel.ini, [Engine]:  CollideIndex = 1   CollideNames = 1     (both on without the lines; 0 = off)

4. Catch-up spread over pictures (new)
--------------------------------------
bfme2_accel.ini, [Engine]:  CatchUpMaxLogicMs = 45     (on without the line; 0 = as before)

5. Target search (new)
----------------------
bfme2_accel.ini, [Engine]:  TargetAskLast = 1     (on without the line; 0 = off)

6. Water reflection (new)
-------------------------
bfme2_accel.ini, [Engine]:  ReflectionCull = 1   ReflectionMargin = 10     (on without the lines; 0 = off)
                            ReflectionHalfRate = 0     (1 = every second picture below 40 fps, camera still)
Look at: reflections at the edge of rivers and lakes, also while scrolling. Missing there: ReflectionMargin = 20.

7. Touching pairs worked off faster (new)
-----------------------------------------
bfme2_accel.ini, [Engine]:  CollideFast = 1     (on without the line; 0 = off; needs CollideIndex = 1)
Log line: "contacts: fast pairs ON - last 5 s ..."; "wrong" must stay 0.

8. Dynamic buffers without waiting (new, test)
----------------------------------------------
bfme2_accel.ini, [Engine]:  NoOverwriteMirror = 1     (on without the line; 0 = off)
Look at: particles, fire, streaks (construction, arrows, spells), translucent effects. Wrong there: set 0.
Log line: "buffers: NOOVERWRITE locks ON - last 5 s ..."; "differed" and "written outside" must stay 0.
17 December: the first version switched itself off after two minutes (a mirror's "undefined" mark was missing); fixed.
For the next profile also send src\tapi32.diag.map of the same build (names of the accelerator's own functions).

9. The long logic steps of a big battle (new, test)
---------------------------------------------------
bfme2_accel.ini, [Engine]:  CollideLeave = 1   HurtVoice = 1   OrphanWalk = 1   CellCount = 1   TurnMemo = 1     (on without the lines; 0 = off)
Same results as the game's code. Start: "battle steps: ON: CollideLeave HurtVoice OrphanWalk CellCount TurnMemo | OFF: none".
Log line: "battle steps: last 5 s - ..."; "wrong" at its end must stay 0.

10. Units put back into the collision lists (new, test)
------------------------------------------------------
bfme2_accel.ini, [Engine]:  CollideResort = 1   CollideResortMin = 24     (on without the lines; 0 = off)
Start: "resort: CollideResort ON". Log line: "resort: last 5 s - ..."; "wrong" at its end must stay 0.

Check in accelerator\bfme2_accel.log
------------------------------------
"logicspread: v28.1, the step spread over ALL its frames (2-12 at 60 fps)"
"particles: direct find ON"
"logicspread: last 5 s - ... 0 out of sequence"
"particles: direct find - ... wrong 0"      (only while effects end)
"contacts: direct find ON"  and  "contacts: shape names no longer copied for every test"
"contacts: direct find - last 5 s ... wrong 0"
"water reflection: ReflectionCull = 1"  and  "water reflection: last 5 s ... cut to the water (x ms each ...), whole to compare (y ms each) ... no match 0"
"target search: ON"  and  "target search: last 5 s ... wrong 0"
"catchup: spread over pictures ON"
"catchup: spread over pictures - ... pictures were drawn with passes still owed"
