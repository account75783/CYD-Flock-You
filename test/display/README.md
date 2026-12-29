# Display test

Runs the firmware's own drawing code on an emulated CYD screen and checks what
comes out. No board needed.

```bash
pio pkg install -e cyd        # fetches TFT_eSPI, once
test/display/run.sh           # about 20 seconds
```

It needs `g++` and `python3`, nothing else. Pass the path of a TFT_eSPI
checkout as the argument to use that instead of PlatformIO's copy.

## What runs

- `extract.py` cuts the display functions and their state out of `main.cpp`,
  unchanged, and reads the panel configuration from `platformio.ini`.
- They are compiled with the real TFT_eSPI library. `host/` stands in for the
  Arduino core: every byte the library sends over SPI goes to an emulated
  ILI9341 (`host/host.cpp`), which keeps the picture.
- `driver.cpp` puts the firmware into states and lets it draw:
  every screen, landscape and portrait, in eight states from "just booted" to
  "widest possible values"; changes of values while a screen stays up; the
  FLOCK FOUND alert; rotation; and a random walk of 6,000 steps through
  values, screens, rotations, alerts and the phone connecting and leaving.
- `check.py` reads the result.

## What is checked

| Finding | Meaning |
|---------|---------|
| `off-screen` | text runs past the edge of the screen |
| `out-of-box` | text runs past the box or bar it stands in |
| `text-on-text` | two texts overlap |
| `painted-over` | a box, frame or line is painted over a text |
| `box-overlap` | two boxes partly overlap |
| `leftover` | after values changed, the screen differs from a fresh drawing of the same values |
| `flicker` | a refresh with nothing new to show changed pixels |
| `overlay` | an alert is painted again while it is already up |

The random walk checks `leftover` and `flicker` after every step and prints
`FUZZ step …` lines for what it finds. `FUZZ_STEPS=20000 test/display/run.sh`
walks longer.

The run fails (exit status 1) if anything is found. Pictures of all screens
are in `test/display/build/screens/`, twice their size.

## Limits

- It tests drawing, not the hardware: colours on the real panel, the
  backlight, touch and timing are not covered.
- The state the screens show is set directly, not produced by Wi-Fi, BLE or
  the SD card. Those parts of `main.cpp` are not compiled here.
- Only the built-in 6×8 font works on a 64-bit desktop. TFT_eSPI reads the
  tables of its other fonts through 32-bit pointers.
- `extract.py` finds the display code by function name (`cydDraw…`,
  `cydUi…` and a few more) and the display state by two marker lines. New
  display functions with other names, or state declared elsewhere, have to be
  added there.
