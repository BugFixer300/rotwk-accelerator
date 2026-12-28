BFME2 Accelerator 2.0
=====================

A smooth 60 frames a second at the stock game speed, even scrolling, faster loading and a
higher frame rate in big battles - for The Rise of the Witch-king 2.02 and the mods built on
it (Age of the Ring, Edain and the rest). Same game, same rules.

The engine was written in 2006 for a single CPU core, and it still runs that way: one thread
doing all the work while the rest of your processor sits idle. The accelerator is a DLL that the
game loads by itself from its own folder. It moves the Direct3D work to a second core,
replaces the engine's slowest routines with ones that produce the same results, and draws the
picture more often than the game's own 30 frames.

It does not modify game.dat or any other file of the game. Delete tapi32.dll and it is gone.


Running it
----------
1. Copy tapi32.dll and d3d9.dll into the folder that holds game.dat (rotwk\ for The Rise of
   the Witch-king and its mods, bfme2\ for The Battle for Middle-earth II), replacing the
   d3d9.dll there, and the folder "accelerator" next to the mod's folder (for Age of the Ring
   into ...\AgeoftheRing\, beside aotr\ and rotwk\; next to game.dat when there is no mod).
2. Start the game the way you always do. The accelerator starts with it.
Everything else - settings, log, texture cache, DXVK - stays inside the accelerator
folder. INSTALL.txt has the details. To remove it, delete tapi32.dll and that folder.

Coming from 1.0: replace all the files, the settings file included. Without its [Engine] part
the 60-frame picture, the in-between frames, the even scrolling and the shared draws stay
switched off.


What it does
------------
All of this is on as shipped. Every item is a line in bfme2_accel.ini with its explanation
above it, and can be switched off there.

- Direct3D on its own core. Everything the game sends to the graphics card is queued and
  carried out by a second thread. (with TestKeys = 1 in the ini, Scroll Lock switches it off and on while you play, for a
  before/after look at the frame rate.)
- 60 pictures a second at the stock game speed. The game's own cap is 30 because its logic
  runs once per frame; here the logic stays at 30 steps a second and the picture is drawn
  twice as often, with animation carried on between the steps.
- In-between frames. In a big battle the game itself cannot draw 60 frames, so the render
  thread draws an extra one between every two of the game's - every unit, object and the
  camera halfway. Real geometry through the game's own shaders. (Ctrl+F10)
- Even scrolling. While the camera scrolls, exactly one picture goes up for each refresh of
  your screen, shown from where the camera is at that moment, so a hitch of the game is not a
  hitch of the scroll; and the scrolling speed no longer depends on the frame rate. A frame
  counter reads your screen's rate while you scroll. (Ctrl+F8)
- Fewer draw calls: runs of the same unit model are drawn in one call. (Ctrl+F11 with TestKeys = 1)
- Faster loading: textures are prepared on all cores and kept on disk for the next time (the
  texcache folder next to the DLL, 6 GB at most - TextureCacheMB), files are read ahead and
  opened before the game asks for them, ground textures are built on several cores.
- No faction limit for computer players: a computer opponent of any faction plays on any map
  (FactionAI - see "Multiplayer and saves").
- The game's own crash when a skirmish is left through Exit no longer happens.

Not switched on as shipped, because they change the picture. If your graphics card is from
the last ten years they are worth having - set them in bfme2_accel.ini:

- SmoothShadows = 1    shadow edges as an even gradient instead of visible squares
- ShadowMapScale = 2   a shadow map twice as fine on every map
- ShadowMapMatch = 1   maps that stretch their shadows over a long view (Helm's Deep) get a
                       proportionally larger shadow map
- TearFree = 1         with vsync off under DXVK: no tear line (DXVK's own tear-free mode)

Without DXVK (Windows' own Direct3D 9) the render thread - and the in-between frames, pan
pictures, merged draws, threaded texture decoding and smooth shadows that run on it - is
left off by itself, because there it crashes the game at the main menu. The rest still
works. For all of it, put DXVK's 32-bit d3d9.dll in the game folder. RenderThread in
bfme2_accel.ini overrides this.


If something is wrong
---------------------
Antivirus: a DLL that changes how another program runs can look like malware to a scanner.
If tapi32.dll disappears from the game folder, that is what happened - add the folder to your
exclusions.

Otherwise read bfme2_accel.log next to the DLL. The first lines say which game it recognised
and what was switched on; a line that says "Please report" is one the author wants to see.

To find out whether a problem comes from one part, switch that part off in bfme2_accel.ini
(InBetweenFrames, PanPictures, MergeDraws, FactionAI ...), or set FpsLimit = 0 and LogicHz = 0
for the game's own 30 frames. Move tapi32.dll out of the game folder and none of this is there.


Multiplayer and saves
---------------------
Multiplayer has not been tested.

Everything except one item changes pictures and timing only: the simulation computes what it
always did. The exception is FactionAI, which gives a computer player a side the map did not
carry: in a network game every player would need it on, and a saved game made with such a
computer player needs it on to load. Set FactionAI = 0 if you want none of that.


What it was tested on
---------------------
One machine: Windows 11, an Intel ten-core, an NVIDIA card, Age of the Ring on The Rise of the
Witch-king 2.02 with DXVK as the game's Direct3D 9 (a d3d9.dll in the game folder). Windows'
own Direct3D 9, other graphics cards, and processors with two or four cores are untested with
2.0. The Battle for Middle-earth II without the expansion: tapi32.dll goes into its bfme2\
folder the same way; nothing more is known.

A game build it does not know gets only the parts that do not depend on that build; a program
that is not this engine gets nothing at all. The log says which.


Checking the files
------------------
The 2.0 download's files carried a digital signature (right-click, Properties, Digital
Signatures): "OH1A". A tapi32.dll you build yourself is not signed. The certificate's fingerprint and the SHA-256 of the
download are on the project page:

    https://github.com/OhadBaehr/bfme2-accelerator

The source is there too, under the MIT licence. This is an unofficial fan project with no
connection to Electronic Arts.
