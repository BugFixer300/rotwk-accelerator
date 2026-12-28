Offline test of ParticleById on Linux (g++-multilib and clang):
clang++ -m32 -std=c++17 -fms-extensions -O2 -w -fno-pie -no-pie -Wl,-Ttext-segment=0x20000000 byid_test.cpp -o byid_test && ./byid_test <game.dat>
