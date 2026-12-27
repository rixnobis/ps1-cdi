# ps1-cdi

Runs Philips CD-i programs on a PlayStation. A CD-i program is a 68000 module for the OS-9 system in the player. Here
its own code runs in a 68000 interpreter, and every call it makes to the system is answered by native code. There is no
CD-i ROM in this, and the player's chips are not emulated: a program that goes around the system stops with a line that
says where.

![TwBurn's CD-i controller test, off the video output of a SCPH-1001](docs/debugcontrol-scph1001.png)

*TwBurn's controller test, off the video output of a SCPH-1001.*

It is early. What works today, checked on a SCPH-1001:

- program modules: header, CRC, initialized data and its pointers, parameters, stack;
- memory, time, sleep, the terminal (text on the screen and on the debug output), and files in `/nvr`, which are kept
  in memory and lost at power-off;
- pictures made with the display control calls (`SS_DC`): both planes, 7 and 8 bits per pixel, the colors, color keys,
  mixing, line control tables, and the `line_event` event;
- controllers as the player's pointing devices, one for each port;
- the [controller test](https://github.com/TwBurn/cdi-debugcontrol) by TwBurn, at the full 60 fields per second;
- three of the examples of [clang-retro/cdi-sdk](https://github.com/clang-retro/cdi-sdk): `hello`, `sysinfo`, and
  `abitest`, which passes its 32 checks.

Not there yet: run-length, DYUV, RGB and 4-bit pictures, mattes, mosaics, the drawing calls (`SS_DM`, `SS_DR`), the
graphics cursor, sound, anything from a disc, signals, trap handler modules, and the timing of
the player's CPU. No commercial title runs, and none may ever.

## Building

```
git clone --recursive https://github.com/rixnobis/ps1-cdi
make -C ps1-cdi/ps1 MODULE=/path/to/a/module
```

This makes `cdi.ps-exe` with the module built in. Without `MODULE` it takes `tests/hello.mod`, made from
`tests/hello.s`. The toolchain is the one of [nugget](https://github.com/pcsx-redux/nugget). `make EXTRA=-DTRACE` prints
every system call on the debug output.

The same code runs on a PC:

```
make -C ps1-cdi/host
ps1-cdi/host/out/run -v ps1-cdi/tests/hello.mod
```

## Layout

- `m68k/`: the interpreter, for user-mode code only.
- `os/`: modules, memory, paths and system calls.
- `ps1/`: the PlayStation program.
- `host/`: the PC program, and `vectors`, which runs the user-mode half of
  [SingleStepTests/m68000](https://github.com/SingleStepTests/m68000): 158659 instructions, and all of them end with the
  right registers, memory and flags. `make -C host check VECTORS=<checkout>` does it.

## Sources

The system calls follow the OS-9/68000 Technical Manual as cdi-sdk's headers give it, and the CD-i Full Functional
Specification (the "Green Book", May 1994). Values that come from neither are marked in the code.
