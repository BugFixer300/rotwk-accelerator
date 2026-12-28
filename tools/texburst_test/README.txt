Offline test of the extra texture workers and the table of decoded textures (Linux, clang++).
  python3 slice.py ../../src sliced.inc
  clang++ -std=c++17 -O2 -w -pthread texburst_test.cpp -o texburst_test
  ./texburst_test 0                 order, references, table: must end with ALL OK
  ./texburst_test 1 0 12 32         start of a match with 4 workers (groups of 32 textures)
  ./texburst_test 2 60 12 32        the same with the extra workers, steps 60 % slower while more than 4 workers are busy
The second kind only shows how the queue behaves. It is not a measurement of the game.
