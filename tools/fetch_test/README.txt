Offline test of [Engine] FetchAhead on Linux (clang, g++-multilib). It uses the engine's own 0x59C2D0 and 0x59C2F0:
python3 slice.py ../../src/aotr_posewarm2.inc s.inc && clang++ -m32 -std=c++17 -fms-extensions -O2 -w -msse2 -fno-pie -no-pie -Wl,-Ttext-segment=0x20000000 -I../merge_room_test/shim fetch_test.cpp -o /tmp/fetch_test && /tmp/fetch_test <game.dat>
The milliseconds are those of the test machine with nothing in its cache; only the direction carries over to a game.
