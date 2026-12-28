DXVK - Vulkan-based Direct3D 9 (https://github.com/doitsujin/dxvk), 32-bit d3d9.dll builds
=========================================================================================

  d3d9_dxvk3.dll   DXVK 3.2.1  (released 2026-12-08) - needs a Vulkan 1.3 graphics driver and DXVK 3's
                                                    required device features
  d3d9_dxvk2.dll   DXVK 2.6.2  (built 2025-06-10) - needs a Vulkan 1.3 graphics driver

  d3d9_dxvk1.dll   DXVK 1.10.3 - the last DXVK for older cards: needs only a Vulkan 1.1 graphics driver

Each file is DXVK's own d3d9.dll, unchanged, only renamed. The d3d9.dll in the game folder (the BFME2
Accelerator's) loads one of them at every start, whichever this PC's graphics card can run, and writes
which one into bfme2_accel.log.

DXVK is free software under the zlib/libpng licence; its licence text is in the LICENSE file of the DXVK
project at the address above. Its authors are not connected with the BFME2 Accelerator.
