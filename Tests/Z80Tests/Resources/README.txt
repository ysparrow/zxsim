Test data for Z80Tests (not part of the shipped app).

zexdoc.com, zexall.com   Frank Cringle / Yaze Z80 instruction exercisers (CP/M .com),
                         fetched from https://github.com/anotherlin/z80emu (testfiles/).
fuse_tests.in            Core test vectors of the FUSE Spectrum emulator
fuse_tests.expected      (z80/tests/tests.in and tests.expected, GPL-2.0+),
fuse_README              fetched from https://github.com/fuse-emulator/fuse (z80/tests/).

Run the long exercisers with:  ZEXALL=1 swift test -c release --filter Z80Tests.ZexTests
