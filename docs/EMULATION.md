# Emulation internals

This page describes how ZXSim models the 48K hardware and why demos that depend on exact timing work. Times are in T-states at 3.5 MHz.

## Frame

| Value | 48K |
|---|---|
| T-states per line | 224 (128 paper fetch + 96 border and retrace) |
| Lines per frame | 312 (64 above the paper, 192 paper, 56 below) |
| T-states per frame | 69888, 50.08 Hz |
| INT | asserted for 32 T from frame start (T 0–31) |
| Pixels per T-state | 2 |

`zx_machine_run_frame` runs the CPU until T ≥ 69888, then subtracts 69888. An instruction that runs past the end carries its extra T-states into the next frame.

## CPU (Sources/Z80)

The core is a cycle-exact NMOS Z80: every documented and undocumented opcode, with the undocumented X/Y flags, MEMPTR, the SCF/CCF Q quirk, R refresh and the real-silicon flag effects of repeating block instructions.

Each instruction performs its bus cycles in Fuse order. Before every memory-type cycle on address A, including the 1-T internal cycles that put IR, PC, HL and so on on the bus, the CPU calls `mem_delay(A, t)` and adds the wait states it returns.

I/O cycles follow the 48K ULA pattern:

| Port | Pattern |
|---|---|
| high byte in 0x40–0x7F, bit 0 = 0 | C:1, C:3 |
| high byte in 0x40–0x7F, bit 0 = 1 | C:1, C:1, C:1, C:1 |
| other high byte, bit 0 = 0 | N:1, C:3 |
| other high byte, bit 0 = 1 | N:4 |

C means a contended phase, N an uncontended one. The `in`/`out` callbacks run after the first phase.

Interrupt acceptance takes 13 T for IM1 and 19 T for IM2, which reads its vector from `(I<<8)|0xFF`. The full convention is in `Sources/Z80/include/z80.h`.

## Contention

A cycle on 0x4000–0x7FFF is delayed when it starts during the paper fetch. The delay follows the pattern 6, 5, 4, 3, 2, 1, 0, 0 for each 8-T group, beginning at T = 14335 + 224·line for the 192 paper lines, over the first 128 T of each line. The delays come from a precomputed table indexed by T-state.

## ULA video: the racing beam

The renderer never draws a whole frame at once. It keeps a "rendered up to T" pointer and catches up before:
- any `OUT` to port 0xFE (border change);
- any CPU write to 0x4000–0x5AFF (screen memory);
- the end of the frame.

Everything the CPU changes therefore shows up exactly where the beam is at that moment.

### Paper
- The ULA fetches each 16-pixel pair of character cells as four bytes on consecutive T-states, in the order bitmap, attr, bitmap+1, attr+1, followed by 4 idle T.
- The fetch for paper line y, group g starts at `14338 + 224·y + 8·g`.
- The fetched bytes are latched, and the first paper pixel appears 2 T later, at T = 14340.
- A write to a cell before its fetch time changes this line; a write after it appears from the next line. That difference is what makes multicolour work.

### Border
- The border colour is sampled on a 4-T (8-pixel) grid.
- A border write takes effect 3 T after the `OUT` callback and starts at the next 4-T boundary.
- Border stripes from loaders and BorderTrix-style effects are therefore exact and stable from frame to frame.

### Framebuffer
- The framebuffer is 352×296 palette indices: 48 px of border left and right, 48 lines above the paper and 56 below. This is what a typical TV shows.
- Index bits 0–2 are the colour (blue, red, green) and bit 3 is BRIGHT.
- FLASH swaps ink and paper every 16 frames.

### Calibration
The constants 14335, 14338, the fetch lead of 2 and the border delay of 3 were chosen so that the 48K timing suite passes, including floating-bus tests 35–37. They are not measured on real hardware.

## Floating bus

A read from a port that no device answers returns what the ULA is putting on the data bus at that T-state:
- during the paper fetch, the bitmap and attribute bytes in fetch order, or 0xFF in the idle T;
- 0xFF otherwise.

The sample is taken at the last T of the I/O cycle. Programs that synchronise to the beam this way see the same values as on a real 48K.

## Ports

| Port | Read | Write |
|---|---|---|
| 0xFE (bit 0 = 0) | keyboard rows selected by the high byte (ANDed), bit 6 = EAR, bits 5 and 7 = 1 | bits 0–2 border, bit 3 MIC, bit 4 EAR/beeper |
| 0x1F (A5 = 0), Kempston | joystick bits: 0 R, 1 L, 2 D, 3 U, 4 fire | – |
| 0x1F/3F/5F/7F/FF, only while TR-DOS is paged | WD1793 registers / Beta system register | same |
| anything else | floating bus | ignored |

With no tape signal, EAR follows the last value written to bit 4 (issue 3 board). Issue 2 behaviour can be selected through the API.

## Audio

Beeper (EAR), MIC and the tape input are level changes with exact T-state timestamps. They are synthesised with band-limited steps:
- a 24-tap Blackman-windowed sinc, with 256 sub-sample phases, into an accumulator;
- a one-pole DC-blocking filter;
- output at the device sample rate (about 958 samples per frame at 48 kHz).

There is therefore no aliasing even for very high-pitched beeper music. The app plays the samples through AVAudioEngine and paces emulation by how full the audio buffer is, which keeps the frame rate at 50.08 Hz without drift.

## Tape (Sources/ZXTape)

- Every format becomes a lazily generated list of pulses in T-states; nothing is expanded in memory.
  - TAP uses the ROM timings: pilot 2168 T (8063 or 3223 pulses), sync 667/735 T, bits 855/1710 T, and a 1 s pause.
  - TZX 1.20 supports all playable blocks: turbo, pure tone, pulse sequences, pure data, direct recording, CSW, generalised data, pauses, loops, jumps, calls, stop and set-level.
  - WAV goes through a DC-removing, peak-following Schmitt trigger with sub-sample edge times.
- The machine advances the tape on every read of port 0xFE and at the end of each frame.
- **Fast save:** the counterpart for SAVE, see [Recording](#recording-save).
- **Fast load:** when the CPU reaches the ROM's LD-BYTES routine at 0x056B and the next block uses standard timing, the whole block is copied in at once. IX, DE, the flags and the carry flag are set as the ROM would, and the CPU returns to the caller.
- **Auto tape:** starts the tape when LD-BYTES runs, and stops it after about 100 frames without EAR reads.
- **Auto-LOAD** (`zx_machine_set_auto_load`): opening a tape resets the machine. Once the ROM has cleared RAM and its FRAMES counter is running, it presses J, SYMBOL+P, SYMBOL+P and ENTER through a separate key matrix that is ORed with the user's keys. Each chord is held for 3 frames and released for 6, because the ROM needs at least 5 frames between repeats of the same key.

### Recording (SAVE)

Source: `Sources/ZXMachine/tape_rec.c` (the machine side) and `Sources/ZXTape/tapewriter.c` (the tape being built). The machine keeps a **recorded tape**, a list of blocks that survives resets, and two things feed it:

- **Fast save.** When the CPU reaches the ROM's SA-BYTES routine at 0x04C2 (A = flag, IX = start, DE = length), the block is built from memory: flag, data, XOR checksum. It goes to the recorded tape as a standard block with a 1 s pause. The CPU is then moved to the routine's epilogue at 0x053F, with the registers SA-BYTES leaves (IX = start + length + 1, DE = 0xFFFF, HL = 0, BC = 0x000E, AF = 0x0051, AF' = 0x0DBA, interrupts disabled). The epilogue is real ROM code: it restores the border from BORDCR, enables interrupts, checks BREAK and returns to the caller. The values were taken by running the real routine and are checked by a test. No T-states are spent. The trap is skipped while TR-DOS is paged in.
- **MIC edge recording.** Every write to port 0xFE tells the MIC level (bit 3). While recording, each level change is an edge with an absolute T-state, and the differences between edges are pulse widths. A gap of 300 ms or more closes the block (at the end of the frame, or when the next edge arrives); bursts under 16 pulses are dropped. The recording is on while armed by the user, and, when fast save is off, automatically from SA-BYTES to its epilogue. An automatic capture stops there, so key clicks after the SAVE don't end up in the block.

Pauses: the pause after a block is the silence before the next block's first edge. A block is counted at the end of the frame in which the silence reaches 300 ms, before the next block is known, so it first gets 1 s, and the value is corrected when the next block starts. For automatic captures, a measured silence over 5 s means an unrelated later SAVE and the 1 s stays.

**Detecting standard blocks.** `zx_tapew_append_recording` takes the pulse widths. It is a standard block if:
- a leading run of at least 256 pulses is within 12 % of 2168 T (the pilot, any length);
- then come two pulses within 30 % of 667 T and 735 T (sync);
- then pulse pairs where both halves are within 30 % of 855 T (bit 0) or both of 1710 T (bit 1), forming a whole number of bytes (at least 2).

The ROM's last half-pulse has no closing edge, or is closed by the epilogue's border write, so a block has either one pulse too few or too many. Byte alignment tells which, and the extra pulse is dropped or the missing half assumed. A standard block is stored as the decoded bytes (TZX ID 0x10, which is what `.tap` holds). Everything else is stored as exact pulses: runs of 8 or more equal pulses become ID 0x12, other pulses ID 0x13 (up to 255 per block), followed by an ID 0x20 pause. If a pulse is longer than 65535 T the block becomes an ID 0x15 direct recording at 40 T per sample. Edge times include ULA contention of the `OUT`, so pulses of a custom saver vary by a few T.

The writer is a TZX 1.20 image in memory with a table of logical blocks. `.tzx` export is that image, `.tap` export is the ID 0x10 blocks, and an error says which block can't go into a `.tap`. The recorded tape can be inserted as the current tape (a copy; `zx_machine_insert_recorded_tape`) without a reset.

## Disk (Sources/ZXBeta)

- The WD1793 is modelled as a timed state machine.
  - It evaluates lazily, whenever the CPU accesses a port.
  - It implements every command type, the step rates, the 15 ms head settle and the index pulse, with the disk rotating at 300 rpm (700000 T per turn).
  - A data byte is ready every 112 T (32 µs, MFM). A byte the CPU fails to take in time sets Lost Data.
- Each disk is stored as tracks of sectors with ID fields and CRCs.
  - TR-DOS images are 16 sectors of 256 bytes per track, interleaved 1, 9, 2, 10, and so on.
  - The size and side count come from the file size and the disk-type byte in sector 9 of track 0.
- TR-DOS paging:
  - The TR-DOS ROM replaces the 48K ROM when the CPU fetches an opcode from 0x3D00–0x3DFF.
  - It is paged out again on an opcode fetch at 0x4000 or above.
  - The Beta ports respond only while it is paged in.

## Snapshots and archives

- `.sna` (48K) and `.z80` versions 1–3 are supported. For v3 files the frame T-state is restored using the Fuse formula.
- `.z80` v3 snapshots can be saved through the API, `zxrun` and the app (File → Export Snapshot…). A `.z80` holds only CPU and RAM, so it loses the tape position, TR-DOS paging, disks and exact beam state; use a save state for those.
- The `.zip` reader supports stored and deflate entries, and shares its inflate code with the tape module.

## Save states (.zxstate)

`Sources/ZXMachine/state.c` writes and reads a complete machine state: `zx_machine_save_state`, `zx_machine_load_state[_ex]` and `zx_state_read_info`. `zx_machine_load_file` accepts `.zxstate` too. The tape and the disk interface serialise themselves (`zx_tape_save_state` / `zx_tape_load_state`, `zx_beta_save_state` / `zx_beta_load_state`); the machine embeds their blobs.

### Why it is exact

A state is taken between frames, which is the only time the API can be called. At that point the beam has no half-drawn work to describe: the renderer has finished the frame and reset its pointers. What remains is:
- the CPU, including the T-state carried over from the instruction that crossed the frame end, and its hidden latches (MEMPTR, Q, EI delay, the interrupt line, the data bus);
- the absolute clock (`frame_base`) and frame counter, because the FDC, the tape and the audio synthesiser all work on that monotonic clock;
- the ULA pixel/attribute latches, the border and the last port 0xFE value, the FLASH counter;
- the synthesiser: the integrator, the DC-blocker memory and the not yet emitted tail of the delta accumulator (64 samples), so the beeper waveform continues without a click;
- the tape: the original file bytes, then the exact generator state (block, phase, bit, pulses left, loop and call stacks; for WAV the Schmitt-trigger decoder, with floats stored bit for bit);
- the disks: every track and sector with its ID, flags (deleted data, CRC errors), byte positions and data, the dirty flags, plus the WD1793 registers, the command state machine, its event times and the byte transfer in progress.

Not saved: the keyboard matrix and the joystick (host input), the audio output FIFO (the app drains it each frame), and the 48K and TR-DOS ROMs (their CRC-32s are stored; a mismatch gives a warning on load). The emulation settings (fast load, auto tape, issue 2/3, Kempston, tape sound) are stored, but only restored with `ZX_STATE_APPLY_SETTINGS`, which `zxrun` uses and the app does not. The audio synthesiser continues exactly only when the sample rate and the mixed-in sources are the same; otherwise it restarts at the loaded machine's rate.

`StateTests.swift` checks this: it runs N frames, saves, runs M more frames while hashing the framebuffer, all memory, the registers, the beam position, the border, the tape and every audio sample of every frame, then loads the state into a fresh machine and compares the M per-frame hashes. It does so during a real-time tape load (in the middle of a data block, with tape sound), with the beeper playing, and with TR-DOS reading a disk (the FDC busy).

### File format (version 1)

All numbers are little endian.

```
"ZXST"  u16 version = 1  u16 reserved = 0
chunk*  { char id[4]; u8 encoding; u8 pad[3]; u32 stored_len; u32 raw_len; u8 data[stored_len] }
```
`encoding` is 0 (raw, `stored_len == raw_len`) or 1 (byte RLE: a control byte below 128 means that many plus one literal bytes follow; 128 and above repeats the next byte `control - 126` times). The last chunk is `CRC ` (raw, 4 bytes): the CRC-32 of every byte before its header. A loader rejects a file whose checksum fails, and skips chunks it does not know, so later versions can add chunks. A file with a higher version number than the loader knows is refused with a message.

| Chunk | Coding | Content |
|---|---|---|
| `META` | raw | u32 flags (bit 0 tape, bit 1 TR-DOS paged, bits 8–11 drive A–D holds a disk), u64 created (Unix time, 0 = unknown), u64 frames, u32 T-state in the frame, u16 PC, u32 CRC-32 of the 48K ROM, u32 CRC-32 of the TR-DOS ROM (0 = none), u16 title length, UTF-8 title |
| `THMB` | raw | optional: u32 image format (1 = PNG), image bytes. Supplied by the app (the framebuffer in the plain palette). Stored near the top so a browser needs only the start of the file. |
| `CPU ` | raw | AF BC DE HL AF' BC' DE' HL' IX IY SP PC WZ (u16 each); I R IFF1 IFF2 IM halted Q INT NMI EI-delay data-bus iff2-read block-quirks (u8 each); u32 T-state |
| `MACH` | raw | u64 frame_base, u64 frames, u8 TR-DOS paged, u8 border, u8 last port 0xFE, u32 flash counter, u8 flash phase, u32 fetch group, u32 fetch sub, u32 render tick, u64 tape clock, u8 auto-tape started, u32 port 0xFE reads, u64 last poll frame, 8 bytes auto-LOAD keys, i32 auto-LOAD step, u64 auto-LOAD frame, u8 auto-LOAD key down |
| `SETT` | raw | u8 each: fast load, auto tape, auto-LOAD, auto TR-DOS, Kempston, issue 3, tape sound |
| `RAM ` | RLE | 49152 bytes |
| `ULA ` | RLE | 6144 bitmap latches, 6144 attribute latches |
| `FB  ` | RLE | 352 × 296 palette indices of the last frame |
| `AUDI` | raw | u32 rate, i64 next sample, f64 integrator, f64 DC-blocker input, f64 DC-blocker output, f32 current level, u32 window = 64, 64 × f64 pending accumulator |
| `TAPE` | RLE | present only with a tape: `ZXTS` blob (u8 version, u8 format, u32 length, the tape file, playback state) |
| `BETA` | RLE | `ZXBS` blob (u8 version, interface registers, the four disks, WD1793 state and track buffers) |
| `CRC ` | raw | checksum, see above |

Loading builds the new tape from its blob and parses every chunk before anything is changed, then restores the disk interface (atomic by itself) and the rest. A file that fails to load leaves the machine as it was.

# NES / Famicom

`Sources/M6502` (the 2A03 CPU) and `Sources/NESMachine` (everything else). The public interface is `include/nesmachine.h`.

## Timing and regions

Time is counted in master clocks. A CPU cycle and a PPU dot are a fixed number of them:

| Region | Master clocks per CPU cycle / PPU dot | Lines per frame | Vblank flag (line) | CPU clock |
|---|---|---|---|---|
| NTSC | 12 / 4 | 262 | 241 | 1.789773 MHz |
| PAL | 16 / 5 | 312 | 241 | 1.662607 MHz |
| Dendy | 15 / 5 | 312 | 291 | 1.773448 MHz |

Every CPU cycle is one bus access. A read happens one master clock before the middle of the cycle and a write one after; the PPU is run up to that point, the access is made, and the PPU is run to the end of the cycle. So a write to a scroll, palette or emphasis register lands where the beam is. NTSC skips one dot every other frame while rendering is on. A frame ends after the last visible line.

The region comes from an NES 2.0 header, else from the file name (`(E)`, `(Europe)`, `(PAL)`, ...), else from the iNES TV bit, else NTSC. It can be forced, which power-cycles the machine.

## PPU

The PPU is emulated dot by dot: background fetches and shift registers, sprite evaluation (with the overflow bug), the sprite fetches, sprite 0 hit, the `$2007` read buffer, `$2002` races, delayed `$2006` and `$2001`, and the decay of the open-bus latch. The framebuffer is 256×240 colour numbers with the emphasis bits; `nes_palette_rgb` and `nes_signal_sample` turn them into colours from the composite signal.

## APU and DMA

Both pulses, triangle, noise, DMC and the frame counter. Most cycles only advance the resampler; the channels run at the next cycle where something can change, and channels that cannot be heard are caught up then.

The mixer is the documented non-linear one. The output is band-limited (windowed-sinc steps at exact cycles), filtered (high-pass 90 Hz and 440 Hz, low-pass 14 kHz), then multiplied by 2 and clipped at full scale. Games peak well below that; only unusual loud peaks clip. Synthesis is integer arithmetic; floating point only builds tables, so every compiler produces the same samples.

OAM DMA and DMC DMA halt the CPU on a read cycle and use alternate get and put cycles, including the extra reads and register conflicts of the 2A03.

## Cartridges

iNES and NES 2.0 images, also inside a ZIP. Mappers: 0 (NROM), 1 (MMC1), 2 (UxROM), 3 (CNROM), 4 (MMC3, and MMC6 with NES 2.0 submapper 1), 5 (MMC5, without its sound), 7 (AxROM), 9 and 10 (MMC2, MMC4), 11 (Color Dreams), 66 (GxROM), 69 (FME-7, without the 5B sound), 71 (Camerica), 206 (DxROM). Battery RAM is exposed to the front end, which stores it in a `.sav` file.

## Save states (.nesstate)

A state restores the machine exactly: what runs after a load is identical to what the saved machine would have run, sound included. It names its game (CRC-32 of PRG and CHR ROM) but does not contain it. Controller buttons are not saved.

All numbers are little endian. The file is `NSST`, u16 version (1), u16 0, then chunks of `char id[4]`, u32 length, bytes. The last chunk, `CRC `, holds the CRC-32 of everything before it. Unknown chunks are skipped; a change to a known chunk needs a new version number.

| Chunk | Contents |
|---|---|
| `META` | date, frame count, ROM CRC, region and region choice, ROM name, title |
| `THMB` | optional thumbnail (u32 format, image bytes) |
| `CPU ` | registers, interrupt latches, cycle count |
| `PPU ` | all PPU state, including the sprite line buffer |
| `APU ` | channels, frame counter, DMC, timers |
| `SYNT` | output rate, resampler and filter state |
| `DMA ` | DMA and controller read timing |
| `MACH` | master clocks, frame count, 2K RAM, open bus, controller shift registers |
| `CART` | nametable RAM, CHR RAM, PRG RAM, battery dirty flag |
| `MAPR` | mapper number, submapper, the mapper's registers |
| `FB  ` | the framebuffer |

Bank maps and filter coefficients are not stored; they are rebuilt. If the state was made at another output rate, the sound starts afresh and nothing else differs. A load works on a copy of the machine and takes it over only when the whole file has been read and checked, so a damaged, newer or wrong-game file changes nothing.
