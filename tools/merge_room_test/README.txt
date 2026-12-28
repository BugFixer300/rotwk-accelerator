Offline tests on Linux (clang, g++-multilib).
merge room: python3 slice.py ../../src s.inc; clang++ -m32 -std=c++17 -fms-extensions -O2 -w -msse2 -fno-pie -no-pie -Wl,-Ttext-segment=0x20000000 -Ishim -DNEWV -DSLICE='"s.inc"' merge_room_test.cpp -o t; ./t [budget MB]
resort: copy ../../src/resort_test.cpp here as resort_test_g.cpp and resort_main_linux.cpp as lmain.cpp; bash resort_build_linux.sh ../../src t; GARB=1 ./t game.dat
