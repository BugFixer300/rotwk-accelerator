Offline test of MergeDraws in both kinds of pass on Linux (clang, g++-multilib), with the engine's own code from game.dat:
python3 slice.py ../../src/aotr_merge.inc s.inc
clang++ -m32 -std=c++17 -fms-extensions -O2 -w -msse2 -fno-pie -no-pie -Wl,-Ttext-segment=0x20000000 -I../merge_room_test/shim merge_view_test.cpp -o t && ./t <game.dat>
For the version before MergeViews slice that aotr_merge.inc; "./t <game.dat> same" gives every shader room for 90 bones, as the game's units have.
Real: the flush 0x573BEB with our patch in it, its batch comparison 0x549430, the shader chain 0x56815D / 0x5681B0, the shadow pass's
wrapper 0xBDCB44 (it swaps the technique), the collection of a group's transforms, the palette writer 0x54D926.
Not real: Direct3D and the effect (a recorder), and the mesh draw 0x54A1F0 (only its palette step is made).
