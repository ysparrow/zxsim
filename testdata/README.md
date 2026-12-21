# Test data

Freely available Spectrum programs used to test the emulator. Each one was downloaded from the source listed and is kept as it was. Rights stay with the authors; they are here only for testing.

## tests/ : CPU and timing test suites
- `z80test-1.2a/*.tap`: Patrik Rak's Z80 instruction tests (MIT licence; see license.txt).
  z80full/z80doc check all flags, z80memptr checks MEMPTR, and z80ccf checks the SCF/CCF Q behaviour.
  Source: github.com/raxoft/z80test (release v1.2a)
- `z80tests-woodmass.tap`: Mark Woodmass's Z80 tests.
  Source: github.com/MrKWatkins/EmulatorTestSuites
- `timing_tests_48k_v1.0.z80`: 48K instruction timing tests, uncontended and contended, plus floating-bus tests (snapshot).
  Source: github.com/MrKWatkins/EmulatorTestSuites (originally zxspectrum4.net)

## tap/ : 48K demos for beam timing, multicolour and border effects
- `BorderTrix.tap`: border effects (Andrew S. Owen, 2012)
- `Joefish_River_Raid_Tech_Demo_01.tap`: multicolour (attributes changed per scanline) (Jason J. Railton, 2009)
- `coloristic.tap`: colour effects (Martin Bórik, 2020)
- `256B-Colormesh-MoNsTeR_GDC.tap`: 256-byte intro (2019)
Source: spectrumcomputing.co.uk

## trd/ : TR-DOS disk images (48K, Beta 128)
- `RED_SECT.TRD` (Red Sector demo) and `TAM.TRD` (Tam demo): scene demos
- `SP_DUEL.TRD`: Space Duel demo
- `DOOMDEMO.TRD`: Doom demo (Cobra Soft)
- `TR-DOSNavigatorV0.73b.trd`: file manager (exercises a lot of the disk controller)
- `ZED1_02B.TRD`: ZED editor, 50 files
Most images are shorter than a full 640K disk, so they also test reading images of different sizes.
Source: spectrumcomputing.co.uk (/pub/sinclair/trdos/)
