BFME2 Accelerator - HITCH FIX test build, 15 December 2026
==========================================================

Base: the diagnostic build you ran on Old Brown Lands (build 222 + profiler + ParticleLod).
Two new parts. No game.dat change, no change to game logic.
Not compiled here (needs VS2022) and not yet run in the game.

What is new ([Engine] in bfme2_accel.ini; the defaults work without any ini change)
--------------------------------------------------------------------------------
FileWriteBuffer = 1   Saving the game froze it for 15.2 s: the save is written in pieces of
                      a few bytes, each one its own call to Windows. They are now collected
                      into 64 KB blocks. Same file, byte for byte. 0 = off.
FileKeep = 12000      Models, textures and sounds are held open ahead of the game, so that
                      its first use of one does not wait for the virus scanner. 0 = off.

1. Build
--------
src\build_release.bat (for playing) or src\build_diag.bat (measures like last time).
Use build_diag.bat if you want to send me logs to compare.

2. Install
----------
Back up tapi32.dll and d3d9.dll in the game folder, then copy the two new ones in.
Move the old bfme2_accel.log away.

3. Test
-------
a) Skirmish, 7 AI, Old Brown Lands. After 10 minutes or more: save the game and watch how
   long it stands still (was 15 s).
b) Load that save. It must load and go on normally. Please keep your older saves until
   this has worked.
c) Play on and train units or place buildings not used yet. There should be fewer short stops.
d) Quit through the menu.

4. Check in accelerator\bfme2_accel.log
---------------------------------------
"files: small writes (a saved game) are collected into 64 KB ones; self-test ... passed"
"files: holding handles of the game's models, textures and sounds - ..."
"files: ... opens of the game answered from handles held ..."   (every 30 s in play)
"files: last 5 s - ... took more than a millisecond"            (should be much lower)

Good to know
------------
- If the game crashes in the middle of saving, up to about a second of that unfinished save
  is missing from the disk. Such a save was not usable before either.
- Do not update the mod while the game runs. A file held open can be deleted, but its name
  may stay taken until the game is closed.
- With less than 512 MB free on the disk the write buffer stays out of the way.
