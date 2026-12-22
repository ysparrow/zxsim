# ZXSim user guide

- [Starting](#starting)
- [Opening files](#opening-files)
- [Keyboard](#keyboard)
- [Typing on a Spectrum](#typing-on-a-spectrum)
- [Tapes](#tapes)
- [Saving to tape](#saving-to-tape)
- [Disks (Beta 128 / TR-DOS)](#disks-beta-128--tr-dos)
- [Saving and resuming a game](#saving-and-resuming-a-game)
- [Snapshots](#snapshots)
- [Joystick and gamepads](#joystick-and-gamepads)
- [NES / Famicom](#nes--famicom)
- [Display and CRT emulation](#display-and-crt-emulation)
- [Speed, pause and sound](#speed-pause-and-sound)
- [Menu reference](#menu-reference)
- [Where settings are stored](#where-settings-are-stored)
- [Windows and Linux](#windows-and-linux)
- [Limitations](#limitations)

## Starting

Run `swift run -c release ZXSim`, or open `build/ZXSim.app` (see [BUILDING.md](BUILDING.md)). The machine boots to the "© 1982 Sinclair Research Ltd" screen. The window title and a small status line show the frame rate (50 fps), the tape state, the disk drive LEDs and the audio buffer level. **Display → Show Status Overlay** hides them.

## Opening files

There are several ways to open a file:
- **File → Open…** (⌘O)
- drag the file onto the window
- **File → Open Recent**
- pass it on the command line: `ZXSim file.tap`
- in Finder, **Open With → ZXSim** (app bundle only)

| Type | What happens |
|---|---|
| `.tap` `.tzx` `.wav` | The tape is inserted and rewound. The machine resets to BASIC and types `LOAD ""` itself, so the program starts loading. With that option off, the tape is only inserted (see [Tapes](#tapes)). |
| `.trd` `.scl` | The disk goes into drive A and the machine resets into TR-DOS (needs `trdos.rom`). |
| `.sna` `.z80` | 48K snapshot: the program continues immediately. 128K snapshots are rejected. |
| `.zxstate` | A state saved by ZXSim (see [Saving and resuming](#saving-and-resuming-a-game)): the machine continues exactly where it was saved, with its tape position and disks. |
| `.zip` | Opens the archive and loads the best file inside, in this order: tzx > tap > trd > scl > z80 > sna > wav. |

## Keyboard

The Spectrum has 40 keys plus two shift keys: **CAPS SHIFT** and **SYMBOL SHIFT**. The Mac keyboard is mapped by physical key position.

| Mac key | Spectrum |
|---|---|
| Letters, digits, Space, Return | same keys |
| Left Shift | CAPS SHIFT |
| Right Shift, Control, Right Option | SYMBOL SHIFT |
| Left Option | SYMBOL SHIFT. With Kempston arrows it is Kempston fire; with Cursor-joystick arrows it is `0` (fire). |
| Delete (Backspace) | CAPS + 0 (DELETE) |
| Esc | CAPS + SPACE (BREAK) |
| Arrow keys | CAPS + 5/6/7/8 (cursor keys), or a joystick; see [Joystick](#joystick-and-gamepads) |
| `, . / ; ' - = [ ] \` and their shifted forms | shortcuts for the same symbols, typed through SYMBOL SHIFT. For example, Shift+`'` gives `"` (the same as SYMBOL+P). |
| Tab (hold) | warp speed while held |

As on a real Spectrum, symbols are typed with SYMBOL SHIFT and the key that shows the symbol, for example `"` = SYMBOL SHIFT+P. Use Right Shift or Control for SYMBOL SHIFT. Left Shift is CAPS SHIFT, so Left Shift+P gives a capital P.

The Mac symbol-key shortcuts in the table follow the US layout. On other layouts, a key gives the symbol printed at that position on a US keyboard.

**Machine → Show Spectrum Keyboard** (⌥⌘K) opens a picture of the keyboard. Click a key to press it. Clicking CAPS or SYMBOL SHIFT locks it until the next key, which is handy for keywords.

## Typing on a Spectrum

The 48K BASIC enters whole keywords with single keys. The cursor letter shows the mode:
- **K** (keyword): at the start of a line, a letter gives its keyword. For example, `J` = `LOAD`, `R` = `RUN`, `P` = `PRINT`, `L` = `LET`, `K` = `LIST`.
- **L** (letters): after a keyword, keys type letters.
- **E** (extended): press CAPS and SYMBOL together (Left Shift + Right Shift) for the keywords printed above and below the keys.

Useful sequences:

| You want | Press |
|---|---|
| `LOAD ""` | `J`, SYMBOL SHIFT+`P`, SYMBOL SHIFT+`P`, Return (Right Shift+P or Control+P) |
| `RUN` | `R`, Return |
| `BORDER 1` | `B`, `1`, Return |
| Stop a BASIC program | Esc (BREAK) |
| Enter TR-DOS from BASIC | `RANDOMIZE USR 15616`: `T` (RANDOMIZE), then Left+Right Shift for E mode, `L` (USR), `15616`, Return |

## Tapes

### Loading
Open a `.tap`, `.tzx`, `.wav` or a `.zip` that contains one. That's all: with **Machine → Auto-Type LOAD "" When a Tape Is Opened** on (the default), the machine resets to 48K BASIC and types `LOAD ""` and Return once the ROM is ready. Loading starts about 2 seconds after you open the file.

With the option off, the tape is only inserted and whatever is running keeps running. Type `LOAD ""` yourself when you want to load, for example to load a second tape into a program that asks for it. **File → Insert Disk** and the tape menu never reset the machine.

With **Machine → Fast Load (ROM trap)** on (the default), standard-speed blocks load instantly. Anything else plays in real time with the loading stripes in the border: turbo loaders, custom loaders, WAV recordings. Hold **Tab** to speed a real-time load up.

**Machine → Auto Tape Start** (on by default) presses Play when the ROM loading routine runs. It stops the tape again about 2 seconds after the program stops reading it. Some programs bring their own loader that doesn't go through the ROM (for example the Erbe `.tzx` of Exolon). If the border stops flashing and nothing happens, press **Tape → Play / Stop** (⌘J) yourself.

### Tape controls
- **Tape → Play / Stop** (⌘J) and **Tape → Rewind** (⇧⌘J).
- **Tape → Block List…** (⌥⌘L) lists the blocks, such as "Standard: Program: EXOLON", "Turbo data 6912 bytes" or "Pause 1000 ms", and highlights the current one. Double-click a block to move the tape there.
- **File → Eject Tape**.
- **Machine → Tape Sound** lets you hear the tape while it loads.

### WAV recordings
Any PCM or float WAV works: 8–32 bit, mono or stereo, any sample rate. The decoder removes DC offset and adapts to the volume. Normalise very quiet recordings and avoid heavy noise reduction or MP3 conversion. Recordings at 22 kHz and above are reliable.

### Saving to tape

`SAVE` works. Type `SAVE "name"` (or `SAVE "name" CODE 32768,100`, `SAVE "name" SCREEN$`, `SAVE "name" LINE 10`) as on a real Spectrum, press a key at "Start tape, then press any key", and the block is added to the **recorded tape**. You don't have to arm anything.

The recorded tape lives inside the emulator and survives **Machine → Reset**. It is only a file once you save it:
- **Tape → Save Recorded Tape As…** writes a `.tap` or `.tzx` file (pick the format in the panel). A `.tap` holds standard-speed blocks only, which is everything BASIC saves. A `.tzx` also holds blocks from turbo and custom savers.
- **Tape → Insert Recorded Tape for Loading** makes the recorded tape the current tape (rewound and stopped), so you can `LOAD ""` your program straight away, without resetting. Use **Tape → Rewind** to go back to the start.
- **Tape → Append to Current Tape File…** adds the recorded blocks to the end of the `.tap` or `.tzx` file you opened, after asking you to confirm. This is the only action that changes a tape file you opened. The recorded blocks are then removed from the recorder and the extended file is inserted, positioned at the first new block. It is disabled for `.wav` and `.zip` tapes.
- **Tape → Clear Recorded Tape** throws the recorded blocks away (it asks first if they are unsaved).

The status line shows `REC 2 blocks` once something is recorded, with `(unsaved)` until you save it, and `● REC` while recording is going on. Quitting with unsaved blocks asks first.

There are two ways a save is recorded:

| | How | When it is used |
|---|---|---|
| **Fast save** | **Machine → Fast Save (ROM trap)** (on by default). The moment the ROM's SAVE routine starts, the block is built from memory and the routine ends. Nothing is played, so the SAVE takes no time. | `SAVE` in BASIC, and machine code that calls the ROM routine at 0x04C2. |
| **Real time** | With Fast Save off, SAVE plays its pilot tone and data in real time (you hear it with Machine → Tape Sound, and the border shows the stripes). The emulator records the MIC output and cuts it into blocks. It does this by itself for each ROM SAVE. | You want the sound, or to test a program that checks the timing. |

Programs with their **own saver** (turbo savers, copiers, games that save high scores to tape) don't use the ROM routine, so the trap doesn't apply. For those, switch on **Tape → Record Tape Output (custom savers)** before the program saves, and switch it off afterwards. The recording is cut into blocks after 300 ms of silence. A block with the ROM's timing becomes a standard block (and can go into a `.tap`). Anything else is kept as exact pulses and can only be saved as `.tzx`. Bursts of fewer than 16 pulses are ignored as noise.

A saved tape works in other emulators and loads here again with `LOAD ""`, `LOAD "" CODE` and `LOAD "" SCREEN$`.

## Disks (Beta 128 / TR-DOS)

The Beta 128 interface with TR-DOS is emulated with four drives (A–D). It needs `trdos.rom`; **File → Load TR-DOS ROM…** loads a different one.

- **Opening a disk** (File → Open, drag and drop, or from a zip) puts it in drive A and resets into TR-DOS, which shows the `A>` prompt.
- **File → Insert Disk → Drive A–D…** inserts a disk without resetting, so you can change disks while a program runs.
- **File → Eject Disk** ejects a drive.
- **File → Save Disk As (TRD)** writes a drive's current contents, including your changes, to a `.trd` file. Changes are kept in memory until you save; the original file is never modified. When you quit with unsaved disk changes, the app asks first.
- `.scl` images are converted to a full 80-track double-sided TRD on load.

TR-DOS takes about 10 seconds to show the `A>` prompt after a reset, because the drive head first steps back to track 0. At the prompt, keyword entry works as in BASIC. File names are case-sensitive.

| Command | Keys | Effect |
|---|---|---|
| `LIST` | `K`, Return | show the catalogue with disk details |
| `CAT` | Left+Right Shift (E mode), then Right Shift+`9`, Return | show the catalogue |
| `RUN` | `R`, Return | run the program named `boot` |
| `RUN "name"` | `R`, SYMBOL SHIFT+`P`, name, SYMBOL SHIFT+`P`, Return | run a BASIC program |
| `LOAD "name"` | `J`, … | load a BASIC program |
| `SAVE "name"` | `S`, … | save the BASIC program in memory |

The drive LED in the status line (`[A●]`) shows disk activity. **Machine → Reset** (⌘R) returns to 48K BASIC.

## Saving and resuming a game

ZXSim can stop a game and continue it later, exactly where it was. A saved state holds everything: memory, the CPU, the sound and screen, the tape position (even in the middle of a block) and every disk, including the changes you made to them. When you load it, the next frame is identical to the one that would have followed. The files have the extension `.zxstate`.

| Menu item | Shortcut | What it does |
|---|---|---|
| **File → Save State** | ⌘S | Quick save. Each program has its own slot, named after the file you opened last (`Exolon.quick.zxstate`). Saving again overwrites that slot. |
| **File → Load State** | ⌘L | Quick load: restores this program's slot, or the newest quick save when the program has none. Greyed out until a quick save exists. |
| **File → Save State As…** | ⇧⌘S | Saves to a file you choose. The panel starts in the States folder, with the program name and the time as the file name. |
| **File → States…** | ⌥⌘S | Opens the list of saved states (below). |
| **File → Export Snapshot (.z80)…** | ⌥⌘E | Writes a standard `.z80` snapshot that other emulators open. |
| **File → Auto-Save on Quit and Offer to Resume** | | When on, quitting saves the running program, and the next launch asks "Resume …?" (Resume / Start Fresh). Off by default. |

A short message ("State saved", "State loaded") appears over the screen. Saving never stops the emulation.

**States…** shows each saved state with a thumbnail of the screen, the program name, what it holds (tape, disks), the kind (Quick save, Auto-save, Saved) and the date, newest first. Double-click or press Return to load one. Delete (or **Move to Trash**) moves it to the Trash, so you can still get it back. **Show in Finder** selects the file.

A `.zxstate` file also loads with **File → Open…**, by dragging it onto the window, or by double-clicking it in Finder (app bundle).

States are saved in `~/Library/Application Support/ZXSim/States/`. You can copy a state to another Mac. A state saved inside TR-DOS needs `trdos.rom` on the machine that loads it, and ZXSim warns if the ROMs differ from the ones used when saving.

Things to know:
- Loading replaces the machine's tape and disks with the ones in the state. If you have unsaved disk changes in the current session, use **Save Disk As** first.
- Your current settings (Fast Load, Auto Tape, Tape Sound) stay as they are; they are not taken from the file.
- Held keys and the joystick are not part of a state.
- **Bug reports:** if a game freezes or misbehaves, save a state and send the file. It can be replayed exactly with [`zxrun --load`](ZXRUN.md#saving-and-replaying-states).

## Snapshots

`.sna` and `.z80` (versions 1, 2 and 3, compressed or not) restore the whole machine state. Only 48K snapshots are supported. A snapshot holds only memory and CPU, so it cannot restore a tape position or disks; use a saved state for that. **File → Export Snapshot (.z80)…** writes a `.z80` v3 file for other emulators, and `zxrun` can too: see `--save-z80` in [ZXRUN.md](ZXRUN.md).

## Joystick and gamepads

**Machine → Joystick / Arrow Keys** chooses what the arrow keys do:
- **Arrows = cursor keys:** CAPS+5/6/7/8. This is the default and the right choice for BASIC editing.
- **Arrows = Kempston joystick:** Left Option is fire.
- **Arrows = Cursor joystick:** keys 5/6/7/8 without CAPS, and Left Option is `0` (fire), for Protek/AGF games.

Game controllers (MFi, Xbox, PlayStation) are mapped to the Kempston joystick: D-pad or left stick to move, A or X to fire. The Kempston interface is always present on port 0x1F.

## NES / Famicom

ZXSim also runs NES and Famicom games. This section uses the Mac's keys and folders; [Windows and Linux](#windows-and-linux) lists what differs there.

**Machine → ZX Spectrum 48K** and **Machine → NES / Famicom** choose the machine. The other one stays in memory, paused, with everything in it. Opening a file switches to the machine it belongs to. Without `48.rom`, the app can run the NES alone: it starts directly with a NES file, and otherwise offers **NES Only**. It asks for the ROM when you first choose the Spectrum.

While the NES is active, the tape, disk, Spectrum keyboard, joystick, TR-DOS and `.z80` items are greyed out.

The picture is described under [NES picture](#nes-picture). For what is not emulated exactly, see [Known gaps](TESTING.md#known-gaps).

### Files
| Type | What happens |
|---|---|
| `.nes` | iNES or NES 2.0 image. The cartridge is inserted and the console switched on. |
| `.zip` | If it holds a `.nes` file, that is loaded; otherwise it is treated as a Spectrum archive. |
| `.nesstate` | A NES state saved by ZXSim. |

A file that cannot be loaded leaves the running game as it was.

### Keys and controllers
| Key (player 1, standard) | Button |
|---|---|
| Arrow keys | D-pad |
| X | A |
| Z | B |
| Return | Start |
| Right Shift | Select |
| Tab (hold) | warp speed |

Player 2 has no keys at first. Gamepads: the first is player 1 (together with the keyboard), the second player 2. A and Y (✕ and △) are A, X and B (□ and ○) are B, Menu is Start and Options is Select; the left stick works as the D-pad.

**Machine → NES Controls…** changes all of this, separately for each player and for keyboard and gamepad. Click a field, then press the new key or gamepad button (Esc cancels); **Set All…** goes through a whole column. For a gamepad field you can press the button on any connected gamepad.

- If the key belonged to another button, the two swap; a key can belong to one player only. Gamepad buttons swap in the same way, within one player.
- Shift, Control and Option work as keys too, left and right separately. Tab, Esc, Caps Lock, Fn and ⌘ cannot be used, and macOS may take some combinations for itself, such as Control with an arrow key (Mission Control). Keys are taken by their position on the keyboard.
- The window shows which gamepad plays for whom. **Machine → Swap Controllers** exchanges them, so that with one gamepad the keyboard can be player 1 and the gamepad player 2. The chosen buttons stay with the player, not with the gamepad.
- The choice is the same for all games and is kept with the preferences.

Opposite directions pressed together are ignored, as a real D-pad cannot do that.

**Machine → Reset** (⌘R) is the console's reset button. **Machine → Power Cycle** switches it off and on.

### Region
**Machine → NES Region** chooses NTSC, PAL or Dendy timing. **Auto** takes the region from the file: the NES 2.0 header, a tag in the name such as `(Europe)` or `(E)`, or the iNES TV bit, else NTSC. Your choice is remembered per game. Changing it restarts the game. The window follows the region's pixel shape (PAL pixels are wider).

### NES picture
The NES has display settings of its own: its CRT sliders, preset or active profile, skin, Screen Glare, Aspect Correction, Blend Frames and Crop Overscan are remembered separately from the Spectrum's, and switching machines switches them. Display profiles are shared.

With **Composite video signal** on (the default), ZXSim generates the console's actual video signal and decodes it as a television would, so you see what games were drawn for: colour fringes on fine detail, alternating columns that blend into new colours, and dot crawl along vertical edges (on NTSC it moves from frame to frame). Large areas of one colour have exactly the palette colour. PAL and Dendy are decoded as PAL, with the line-by-line phase switch and a delay line. With it off the console's colours are shown directly, as with an RGB modification.

| NES preset | Look |
|---|---|
| Raw pixels | the palette, sharp square pixels, no effects |
| Sharp RGB monitor | no composite signal; scanlines and aperture grille |
| NTSC TV / PAL TV | a good composite television of the console's region (default) |
| Worn TV | less sharp, more crawl, shadow mask, curvature and signal faults |

In Display Settings the NES has no Palette menu, and has **Dot crawl**: how much of the colour carrier gets into the brightness. At 0 edges are clean and still (colour fringes remain); 1 is a television with a simple notch filter. **Chroma** and **Luma bandwidth** set the sharpness of colour and brightness; **Delay-line averaging** applies to PAL and Dendy only.

**Display → Crop Overscan** hides the top and bottom 8 lines, which televisions did not show and many games leave untidy. It is on for NTSC and off for PAL and Dendy until you choose; the window changes height with it.

### Saved games (battery saves)
Cartridges with a battery keep their save memory in `~/Library/Application Support/ZXSim/NES Saves/`, one file per game: `<name>-<checksum>.sav`. It is loaded with the game and written a few seconds after the game changes it, and also when you open another game, power cycle or quit. A file of the wrong size is renamed to `….sav.wrong-size.bak` and ZXSim tells you; it is never overwritten. Before a saved state replaces the save memory, the previous file is kept as `….sav.bak`.

### Saved states
**Save State**, **Load State**, **Save State As…**, **States…** and auto-save work as for the Spectrum, with `.nesstate` files and separate quick slots for each game and machine. A NES state does not contain the game: ZXSim remembers where each game was opened from (`rom-index.json` next to the saves) and asks you to locate the ROM if it has moved. When both machines were auto-saved on quit, only the newer state is offered.

## Display and CRT emulation

### Presets (Display menu)
| Preset | Shortcut | Look |
|---|---|---|
| Raw pixels | ⌥⌘5 | sharp square pixels, no effects |
| Sharp RGB monitor | ⌥⌘6 | RGB monitor: light scanlines and aperture grille, no composite blur |
| PAL TV | ⌥⌘7 | PAL composite TV (default) |
| Worn TV | ⌥⌘8 | old TV: strong blur, shadow mask, curvature, noise, line jitter, hum bar |

The four presets are built in and read-only. To keep your own look, save it as a [display profile](#display-profiles).

### Display options
- **Window Size 1x–6x** (⌘1–⌘6): the size is reduced if it doesn't fit on the screen. **Enter Full Screen** (⌃⌘F) keeps the 4:3 shape with black bars.
- **Screen Glare** (⌘G): turns off the bloom haze and the beam widening around bright pixels, giving clean edges. This is useful at large sizes.
- **Aspect Correction:** shows the slightly wide pixels of a PAL TV (ratio 1.0546).
- **Blend Frames to Display Rate:** on 60/120/144 Hz screens, mixes the two latest 50 Hz frames by time. Motion is smoother and there is one frame of extra delay.

### Skins
A skin draws a television or monitor around the picture. Choose one in **Display → Skin** or with the **Skin** popup in Display Settings; **None** gives the plain picture back.

| Skin | Modelled on |
|---|---|
| Walnut Console TV (1970s) | a wooden set with two channel dials |
| Orange Portable TV (1970s) | a plastic portable with a tuning scale |
| Black Trinitron-Style TV (1990s) | a living-room aperture-grille set |
| Silver Flat-Screen TV (2000s) | a late flat-tube set with side speakers |
| Broadcast Studio Monitor | a rack-mounted studio monitor |
| 8-Bit RGB Monitor (1980s) | the metal-cased RGB monitors of school computers |
| Home Computer Monitor (1980s) | the beige monitors sold with home computers |
| Beige PC Monitor (1990s) | a 15-inch VGA monitor |
| Електрон Ц-380Д (1980s) | the 51 cm colour set made in Lviv from 1984 |
| Sony PVM-1344Q (1988) | the 13-inch Trinitron professional video monitor |

The skin works with every preset, Raw pixels included, and does not change the CRT values; choosing a built-in preset leaves it as it is. A display profile stores it. The Spectrum and the NES each remember their own. The picture keeps the size set by Window Size and the window grows around it, up to the size of the screen. In full screen the whole set is shown, so the picture is smaller than without a skin.

### Display Settings (⌘, or Display → Settings…)
Every effect has a slider. Moving one switches the preset to "Custom" (or marks the active profile as modified). The buttons under the Preset popup are **Save as Profile…**, **Update**, **Revert** and **Manage…** (see [Display profiles](#display-profiles)).

| Group | Settings | What it does |
|---|---|---|
| Palette | Ideal / Real ULA (approx.) | the 16 Spectrum colours |
| PAL signal (NES: Composite signal) | Chroma bandwidth, Luma bandwidth, Delay-line averaging, Saturation | colour and brightness are blurred along the line like a 1.3 MHz chroma / 5 MHz luma composite signal. Dithered and checkerboard patterns blend into new colours, as artists intended. The delay line averages colour with the previous line, like PAL. |
| Phosphor | Persistence | part of the previous frame stays lit, so 50 Hz flicker tricks blend |
| Beam | Scanline strength, Beam width (dark/bright), Horizontal spot | the shape of the electron beam; bright lines are wider |
| Mask & glow | Mask type (off / aperture grille / shadow mask), Mask strength, Mask scale, Bloom, Bloom radius | phosphor mask and glass glow |
| Geometry | Curvature, Corner radius, Vignette | screen shape |
| Worn TV | Noise, Line jitter, Hum bar | signal faults |
| Tone | CRT gamma, Brightness | output levels |

### Display profiles
A profile is a named look that you keep. It appears next to the built-in presets in the Display menu and in the Preset popup of the Display Settings window.

**What a profile stores:** every Display Settings value (palette, PAL signal, phosphor, beam, mask, glow, geometry, worn-TV faults, tone) plus the display options that belong to the look: the **Skin**, **Screen Glare**, **Aspect Correction** and **Blend Frames**. Window size, the status overlay and all machine, tape and joystick options are not part of a profile. Selecting a profile applies all of it, so Aspect Correction and the skin can change the window shape. Built-in presets only change the CRT values, never these options.

| To | Do this |
|---|---|
| Save the current look | **Display → Save as Profile…** or **Save as Profile…** in Display Settings. Enter a name. An empty name is refused, and so are names longer than 60 characters and the names of built-in presets. If a profile with that name exists, you can replace it. |
| Use a profile | Choose it in the Display menu or the Preset popup. The active one has a checkmark. The first two profiles have the shortcuts ⌥⌘9 and ⌥⌘0. |
| See changes | After you move a slider or change the skin, Glare, Aspect Correction or Blend Frames, the entry reads **My TV (modified)**. It goes back to **My TV** if you put everything back. The stored profile is not changed until you update it. |
| Keep the changes | **Update** (Display Settings) or **Display → Update Profile “My TV”** stores the current settings in the active profile. |
| Discard the changes | **Revert** or **Display → Revert to Stored Profile** applies the stored profile again. |
| Rename, delete, update another profile, import or export | **Manage Profiles…** (Display Settings or Display menu). It opens a sheet with a list. **Update from Current Settings** and **Export…** act on the selected profile. |

The active profile is remembered when you quit, together with any modifications. Choosing a built-in preset or "Custom" in the popup detaches the profile (the profile itself is kept). Switching to another profile discards unsaved changes to the previous one; use Update first if you want to keep them.

**Sharing:** **Export…** writes the stored profile as a `.json` file; **Import…** reads one. If the name is already taken you can replace the existing profile or keep both (the imported one gets a number). Values from a file are limited to the slider ranges, and fields missing from the file take their default, so profiles from other versions still load. A file that is not a ZXSim display profile is refused.

All processing happens in linear light and the output is sRGB. If the shader fails to compile, the app shows raw pixels.

## Speed, pause and sound

- **Machine → Pause** (⌥⌘P).
- **Machine → Turbo** (⇧⌘T) runs at up to about 25× speed until you turn it off. **Hold Tab** for the same while the key is down. Sound is muted during turbo.
- **Machine → Mute** (⇧⌘M).
- **Machine → Reset** (⌘R) does a 48K reset; the tape and disks stay inserted.

Emulation is paced by the audio output: about 50.08 frames per second, the real 48K rate. The beeper is synthesised without aliasing at the output device's sample rate.

## Menu reference

| Menu | Item | Shortcut |
|---|---|---|
| ZXSim | Display Settings… | ⌘, |
| File | Open… | ⌘O |
| File | Save State | ⌘S |
| File | Load State | ⌘L |
| File | Save State As… | ⇧⌘S |
| File | Export Snapshot (.z80)… | ⌥⌘E |
| File | States… | ⌥⌘S |
| File | Auto-Save on Quit and Offer to Resume | |
| File | Open Recent, Insert Disk (A–D), Save Disk As (TRD), Eject Disk, Eject Tape, Load TR-DOS ROM… | |
| File | Close Window | ⌘W |
| Machine | Reset | ⌘R |
| Machine | Pause | ⌥⌘P |
| Machine | Turbo | ⇧⌘T (hold Tab for warp) |
| Machine | Fast Load, Fast Save, Auto-Type LOAD "" When a Tape Is Opened, Auto Tape Start, Tape Sound | |
| Machine | Mute | ⇧⌘M |
| Machine | Joystick / Arrow Keys | |
| Machine | Show Spectrum Keyboard | ⌥⌘K |
| Tape | Play / Stop | ⌘J |
| Tape | Rewind | ⇧⌘J |
| Tape | Block List… | ⌥⌘L |
| Tape | Record Tape Output (custom savers), Save Recorded Tape As…, Append to Current Tape File…, Insert Recorded Tape for Loading, Clear Recorded Tape | |
| Display | Presets | ⌥⌘5–⌥⌘8 |
| Display | Your display profiles (listed after the presets) | ⌥⌘9, ⌥⌘0 for the first two |
| Display | Save as Profile…, Update Profile, Revert to Stored Profile, Manage Profiles… | |
| Display | Window Size 1x–6x | ⌘1–⌘6 |
| Display | Enter Full Screen | ⌃⌘F |
| Display | Skin | |
| Display | Screen Glare | ⌘G |
| Display | Crop Overscan (NES), Aspect Correction, Blend Frames, Show Status Overlay | |
| Help | Keyboard Mapping | ⌘? |

## Where settings are stored

- **Preferences and CRT settings:** UserDefaults for the app (the `app.prefs.v1` key and the CRT settings key `crt.settings.v1`).
- **Display profiles:** UserDefaults, as JSON: `display.profiles.v1` (all profiles) and `display.activeProfile.v1` (the active one).
- **NES display settings:** `nes.crt.settings.v1`, `nes.display.v1` (skin, glare, aspect, blending, crop) and `display.activeProfile.nes.v1`.
- **ROMs you choose in a dialog:** copied to `~/Library/Application Support/ZXSim/`.
- **Disk images:** never written back to their original file; use Save Disk As.
- **Saved states:** `~/Library/Application Support/ZXSim/States/` (quick saves, the auto-save, and whatever you save there with Save State As). The auto-save preference is in the app preferences with the others.
- **Tape files:** never changed, except by **Tape → Append to Current Tape File…** after you confirm. The recorded tape is kept in memory until you save it.

## Limitations

- Only the 48K model: no 128K, +2 or +3. 128K snapshots and programs that need 128K memory don't run.
- The Kempston interface is always on. A few programs that read port 0x1F expecting nothing there may misbehave; the machine API can turn it off (`zx_machine_set_kempston_enabled`).
- The Mac symbol-key shortcuts follow the US layout; SYMBOL SHIFT combinations work on any layout.

## Windows and Linux

The Windows and Linux version (`ZXSim.exe`, `ZXSim`) is a separate front end with the same emulator, the same file formats and the same features as the Mac app: tapes, TR-DOS disks, save states, tape recording, NES / Famicom games, display profiles, skins, gamepads. Everything in this guide applies unless this section says otherwise. See [BUILDING.md](BUILDING.md#windows-and-linux-cmake) for how to build or install it.

Start `ZXSim.exe` (double-click, or `ZXSim.exe file.tap`), or drag a file onto the window. The menu bar is part of the window (an ImGui bar, not a native menu): use it with the mouse, or press **F10** to hide and show it.

### Keyboard

Keys are mapped by physical position, as on the Mac. The differences are in the shifts and the shortcuts. The shortcuts use function keys and Ctrl+Alt, because Ctrl is SYMBOL SHIFT here and Ctrl+letter would collide with Spectrum keys.

| PC key | Spectrum |
|---|---|
| Letters, digits, Space, Enter (also the keypad) | same keys |
| Left Shift | CAPS SHIFT |
| Right Shift, **Ctrl** (either), Right Alt | SYMBOL SHIFT |
| Left Alt | SYMBOL SHIFT (Kempston arrows: fire; Cursor-joystick arrows: `0` / fire) |
| Backspace | CAPS + 0 (DELETE) |
| Esc | CAPS + SPACE (BREAK) |
| Arrow keys | CAPS + 5/6/7/8, or a joystick (Machine → Joystick / Arrow Keys) |
| `, . / ; ' - = [ ] \ `` ` `` | the same symbols through SYMBOL SHIFT (US key positions); with Left Shift, the shifted ones |
| Tab (hold) | warp speed while held |

Shortcuts (also shown in the menus and in **Help → Keyboard Mapping**):

| Key | Action |
|---|---|
| F1 | Keyboard help |
| F2 / F3 | Quick save / quick load (File → Save State / Load State) |
| F5 | Reset |
| F6 / F7 | Tape Play/Stop / Rewind |
| F8 | On-screen Spectrum keyboard |
| F9 | Pause |
| F10 | Show or hide the menu bar |
| F11, Alt+Enter | Full screen |
| F12 | Turbo (toggle) |
| Ctrl+Alt+O | Open file |
| Ctrl+Alt+D | Display Settings window |
| Ctrl+Alt+L | Tape block list |
| Ctrl+Alt+S | Save State As |
| Ctrl+Alt+T | States window |
| Ctrl+Alt+E | Export snapshot (.z80) |
| Alt+F4 | Exit |

Shortcuts are handled before the emulated machine sees the key. On layouts that use AltGr, Right Alt is SYMBOL SHIFT only; Ctrl+Alt shortcuts use the left Alt. The window releases all Spectrum keys when it loses focus.

#### NES keys

The standard keys are the Mac's: arrows, X (A), Z (B), Enter (Start) and Right Shift (Select); Tab is warp speed. **Machine → NES Controls…** changes them for both players. Shift, Ctrl and Alt work as keys too, left and right separately. Tab, Esc, Caps Lock, F1–F12 and the Windows key cannot be used. F5 is the console's reset button; **Machine → Power Cycle** has no shortcut.

### Menus

File (Open, Open Recent, Save/Load State, Save State As, States, Export Snapshot, Auto-Save on Quit, Eject Tape, Exit), Machine (ZX Spectrum 48K, NES / Famicom, NES Region, NES Controls, Swap Controllers, Reset, Power Cycle, Pause, Turbo, Mute, tape options, Type `LOAD ""` Now, Show Spectrum Keyboard, Joystick), Tape (Play/Stop, Rewind, Block List, recording items, Eject), Disks (Insert Disk A–D, Save Disk As, Eject, Load TR-DOS ROM), Display (presets, profiles, Window Size, Full Screen, Skin, Screen Glare, Crop Overscan, Aspect Correction, Blend Frames, Status Overlay, Show Menu Bar, Settings), Help. The items are the same as in the [Mac menu reference](#menu-reference), with the shortcuts above.

### Where files are stored

Settings, states and ROMs you chose are in the per-user data folder: `%APPDATA%\ZXSim\` on Windows (`C:\Users\<you>\AppData\Roaming\ZXSim\`), `~/.local/share/ZXSim/` on Linux (`$XDG_DATA_HOME/ZXSim/` if set).

| File | Content |
|---|---|
| `prefs.json` | preferences (the Mac's `app.prefs.v1`): fast load/save, joystick mode, mute, window scale, auto-save, and so on |
| `crt.json` | the current CRT settings of the Spectrum (`crt.settings.v1`) |
| `nes-crt.json`, `nes-display.json` | the NES's CRT settings, and its skin, glare, aspect, blending and crop |
| `profiles.json` | display profiles and the active one of each machine; the same format as the Mac's, and **Display → Manage Profiles** imports/exports the shared `.json` profile files |
| `window.json` | window size, position and full-screen state |
| `recent.json` | File → Open Recent |
| `imgui.ini` | positions of the tool windows (Settings, States, Tape blocks, keyboard, NES Controls) |
| `States\` | quick saves, auto-save and saved states (`.zxstate`, `.nesstate`, shared with the Mac); override with `ZXSIM_STATES_DIR` |
| `NES Saves\` | battery saves (`.sav`) and `rom-index.json`; override with `ZXSIM_NES_SAVES_DIR` |
| `48.rom`, `trdos.rom` | ROMs copied here from a file dialog |

ROM lookup (first match wins): `ZXSIM_ROM` (48K only) → the data folder → next to the program → `roms\` next to the program or in a parent folder of the program or current folder. The Windows zip contains `roms\48.rom`; put `trdos.rom` in `roms\` or in the data folder, or use **Disks → Load TR-DOS ROM…**.

### Differences from the Mac app

- Delete in the States window moves the file to the **Recycle Bin** (Linux: the freedesktop trash); "Show in Explorer" / "Show in File Manager" opens the folder.
- The menu bar is inside the window and can be hidden; the Mac has the system menu bar.
- Display uses OpenGL 3.3 instead of Metal. The CRT passes and presets are the same, but pictures are not pixel-identical to the Mac's. If the CRT shader cannot be compiled, the app falls back to raw pixels.
- Window sizes 1×–6× are limited to the screen. VSync is always on.
- Gamepads (SDL) work as Kempston with hot-plugging; D-pad or left stick, A/X for fire. On the NES they are the controllers, in the order they were connected.
- The name of the Електрон skin is Cyrillic. On a Linux system without a font that has those letters, the menu shows it in Latin letters.
- On Windows, files can also be dropped on the exe or window; registering file types in Explorer is not done by the zip (use "Open with").
