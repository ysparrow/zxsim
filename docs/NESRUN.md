# nesrun

Headless NES runner, used to verify the emulation. One source (`tools/nesrun/main.cpp`), built by both build systems:

```
swift build -c release --product nesrun      # .build/release/nesrun
cmake --build <dir> --target nesrun          # <dir>/tools/nesrun/nesrun
```

```
nesrun [options] FILE(.nes|.zip)
```

| Option | Meaning |
|---|---|
| `--load FILE` | same as the positional file |
| `--region auto\|ntsc\|pal\|dendy` | default `auto` |
| `--frames N` | frames to run (default 60; 3600 with `--test`) |
| `--shot F:FILE.png`, `--shot-every N:PREFIX` | screenshots; frames count from 1 |
| `--wav FILE` | audio as 16-bit mono 48 kHz (silence until the APU exists) |
| `--pad F:BUTTONS[:HOLD]`, `--pad2 …` | hold buttons from frame F for HOLD frames (default 5), e.g. `120:START`, `60:RIGHT+A:30` |
| `--info` | cartridge details |
| `--reset-at F` | press reset before frame F |
| `--peek ADDR[:N]` | CPU memory at the end (hex address) |
| `--text F\|end` | the selected nametable as ASCII (test ROMs) |
| `--hash F\|end` | hash of the framebuffer |
| `--trace N` | first N instructions with registers, beam position and cycle |
| `--test` | blargg protocol at `$6000`, handling its reset request. Exit 0 passed, 1 failed, 3 no result |
| `--load-state FILE`, `--save-state FILE` | save states (not implemented yet) |
| `--sav FILE` | battery RAM: read if present, written at the end |
| `--speed` | frames per second |

Nothing is written unless an option asks for it.
