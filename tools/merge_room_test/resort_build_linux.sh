# b.sh SRC_DIR_OF_INC OUT
clang++ -m32 -fms-extensions -fasm-blocks -fdeclspec -O2 -w -msse2 -mstack-alignment=4 -mstackrealign -fno-pie -no-pie -Wl,-Ttext-segment=0x20000000 -Ishim -I"$1" resort_test_g.cpp lmain.cpp -o "$2"
