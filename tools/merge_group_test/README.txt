Offline test of MergeGroup, the effect table and MeshParticleColourLoad on Linux (g++-multilib and clang):
python3 slice.py && clang++ -m32 -std=c++17 -fms-extensions -O2 -w -msse2 -fno-pie -no-pie -Wl,-Ttext-segment=0x20000000 merge_group_test.cpp -o /tmp/merge_group_test && /tmp/merge_group_test <game.dat>
