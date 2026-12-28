# ps1-cdi

Runs Philips CD-i programs on a PlayStation. A CD-i program is a 68000 module for the OS-9 system in the player. Here
its own code is translated to the console's, and every call it makes to the system is answered by native code. There is no
CD-i ROM in this, and the player's chips are not emulated: a program that goes around the system stops with a line that
says where.

![TwBurn's CD-i controller test, off the video output of a SCPH-1001](docs/debugcontrol-scph1001.png)

*TwBurn's controller test, off the video output of a SCPH-1001.*

![A fox in front of the moon](docs/fox-scph1001.png)

*`tests/fox.s`, off the same console: a run-length picture that stays packed in memory, with stars that are holes in it.*

It is early. What works today, checked on a SCPH-1001 if not said otherwise:

- program modules: header, CRC, initialized data and its pointers, parameters, stack;
- discs, in PCSX-Redux only so far: the loader starts from the disc, finds the CD-i track and starts the program that
  its label names, and that one can open and read files, change directories, and read raw sectors;
- reading in real time (`SS_Play`): sectors at the speed of a player, 75 in a second, into the program's buffers by kind and
  channel, with a signal for each full one, for triggers and for the end. If the next buffer is still full, the disc waits for up to two
  seconds. A player ends the play at once then. `tests/play.s` checks 45 things about it. On the
  console this ran with the track in memory, from the drive only in PCSX-Redux;
- the ADPCM sound that a program plays that way or out of its memory (sound maps, `SS_SM` and `SS_SD`), at 37800 and 18900 Hz, with 4 and 8 bits, stereo and mono (`tests/song.s`). The
  sound chip's voices take the same kind of data in another order, so nothing is decoded;
- several processes at the same time (`F$Fork`, `F$Wait`, `F$Chain`, `F$SPrior`), which take turns by priority and age as in the OS-9 manual,
  also in the middle of a loop (`tests/tasks.s`); up to six of them. And program modules by
  their names (`F$Load`, `F$Link`, `F$UnLoad`), where the higher revision of two replaces the other. Two foxes take turns that
  way (`tests/family.py`);
- trap handlers that a program brings itself (`F$TLink`, `tests/traps.s`), linked at the start or by the first call;
- what programs look up in the kernel's memory: the system globals (`F$SetSys`, or the pointer at address 0), the module
  directory and the descriptor of their process, as far as they are documented. The modules of the player itself are in there with a name only;
- the C library module of the player, `cio`: files with and without a buffer, the `printf` and `scanf` families, `malloc` and its
  relatives, time and dates. `tests/cio.s` checks 93 things about it, 9 of them with files on a disc, those in PCSX-Redux only. Eight functions
  of its 70 are missing, the ones for directories, `os9exec` and `modloadp`. A program that calls one of them stops with its name;
- signals and a routine of the program that takes them, alarms, events, and the kernel's smaller calls: `tests/calls.s` checks 88 things about those, line control tables, and files in `/nvr`;
- memory, time, sleep, the terminal (text on the screen and on the debug output), and files in `/nvr`, which are kept
  in memory and lost at power-off;
- pictures made with the display control calls (`SS_DC`): both planes, 4, 7 and 8 bits per pixel, the colors, color keys,
  mixing, mattes, pixel hold and repeat, line control tables, and the `line_event` event;
- run-length pictures with 3 and 7 bits per pixel, unpacked again whenever they change.
  One that is shown before it was read, whose lines have no end yet, costs no more than others (`tests/late.s`);
- DYUV pictures (`tests/aurora.s`), at any brightness;
- the graphics cursor (`SS_GC`), blinking too (`tests/cursor.s`);
- controllers as the player's pointing devices, one for each port;
- the [controller test](https://github.com/TwBurn/cdi-debugcontrol) by TwBurn, at the full 60 fields per second;
- three of the examples of [clang-retro/cdi-sdk](https://github.com/clang-retro/cdi-sdk): `hello`, `sysinfo`, and
  `abitest`, which passes its 32 checks.

When something looks wrong, hold Select and L1 for half a second: the loader writes the last hundred or so calls, signals and plays, and
the settings of both planes, to the debug output, between two lines with "black box" in them. A stop does it too, and a play that ends with an error.

How fast the program's own code runs, on a SCPH-1001, over the controller test's start:

| | translated | interpreted |
|---|---|---|
| unpacking its picture, 68000 instructions per second | 6.6 million | 0.31 million |
| clearing its memory | 1.5 million | not measured alone |
| everything up to the picture | 2.4 million | 0.31 million |

How many of those a real player does in a second is not measured here.

Translating takes one or two milliseconds for each piece of code, so there is only so much of it in a field, and the
rest is interpreted until a later one. Code outside of program modules can be replaced while the program runs, by the program or from
the disc. A piece of that looks for marks of a store before it runs, which costs about one percent in `tests/walk.s`, and is compared with
its source when there are any (`tests/patch.s`).

The fox is 384 by 280 pixels in 25863 bytes, and all of the visible 240 lines are unpacked for every step that it
moves. With everything else that takes up to 255 of the 263 scanlines of a field, so it is 60 steps per second, and not
much more would fit. A picture with longer runs is much quicker, about three times for the controller test's background.

`tests/walk.s` is what a game with a side view asks for: a wall twice as wide as the screen moves by two pixels, and the program
takes four figures of 48x64 pixels away and draws them again, pixel by pixel. That is 20 steps per second on the same console, and
40 with the figures as code (`walkcode`), one long row of stores for each picture of them.

![Northern lights over a lake](docs/aurora-scph1001.png)

*`tests/aurora.s`, a DYUV picture that stays packed in memory. Unpacking its 240 lines takes the console 54 milliseconds,
so this is for pictures that stay for a while.*

![Two pictures mixed, with a round matte in each](docs/mattes-scph1001.png)

*From `tests/scenes.s`: the lights in one plane and the fox in the other, mixed, with a matte for each of them.*

Double resolution pictures have 768 pixels in a line and the screen here 384, so it shows the mean of two. The colors of a
picture are cut off at 16 and 235 before the brightness and the mixing, on a player maybe after it.

Sound with 8-bit samples goes to three voices for each channel, which add up to it. Sound with emphasis at 18900 Hz is put right by the
reverb unit's filter; at 37800 Hz it is still too bright. Off the digital output of a SCPH-1001 the four kinds in the song are 40 to 46 dB
from what the decoder on a PC makes of them, after the best short filter for the chip's interpolation. That one takes something off high
notes, most at 18900 Hz: 1 dB at 2 to 4 kHz, 4 dB up to 7 kHz.

Not there yet: RGB pictures, the drawing calls
(`SS_DM`, `SS_DR`), CD audio, the error maps of `SS_Play`, the `math` module of the
player, and the timing of its CPU. There is no commercial disc here to test with: expect one to stop at something that is missing.

## Building

```
git clone --recursive https://github.com/rixnobis/ps1-cdi
make -C ps1-cdi/ps1 MODULE=/path/to/a/module
```

This makes `cdi.ps-exe` with the module built in. Without `MODULE` it takes `tests/hello.mod`, made from
`tests/hello.s`. The toolchain is the one of [nugget](https://github.com/pcsx-redux/nugget). `make EXTRA=-DTRACE` prints
every system call on the debug output, and `make INTERPRETER=1` leaves the translator out.

clangd works without setting anything up: `compile_flags.txt` and `.clangd` have the flags. It needs the submodules,
`mipsel-none-elf-g++` on `PATH` (a link to `mipsel-linux-gnu-g++` with that name will do),
and an editor that passes `--query-driver=**/mipsel-*-g*` to clangd, as `.vscode/` does.
`ps1/main.cpp` includes the module, which the first `make` turns into a header, and two files in `host/` need the headers
of a 32-bit C library.

`make DISC=1` leaves the module out, and the loader starts what is on the disc in the drive. `tools/mkdisc.py` makes such a
disc. It needs an ordinary Python 3:

```
make -C ps1-cdi/ps1 DISC=1
cd ps1-cdi
tools/mkdisc.py -exe ps1/cdi.ps-exe -app FOX -o fox FOX=tests/foxdisc.mod PICTURES/FOX.RL7=tests/fox.rl7
```

This is an ordinary PlayStation disc, and the CD-i track is one file on it, `CDI.IMG`, of whole sectors. All sector
numbers in the track count from the start of that file. `make DISC=1 TRACK=<file>` puts a small track into the loader instead,
for a console without the disc; `mkdisc.py -label` makes one. When there is a CD-i disc label in sector 16 of the disc itself, they
count from the start of the disc. `EXTRA='-DPROGRAM=\"FILES\"'` starts another program than the one in the label. There is no license data in the image; a console that insists on it gets it with
`-license`.

The same code runs on a PC, and takes a module or a disc image:

```
make -C ps1-cdi/host
ps1-cdi/host/out/run -v ps1-cdi/tests/hello.mod
```

A disc that has the CD-i track itself, as one for a player has, doesn't start a PlayStation. In
[PCSX-Redux](https://github.com/pcsx-redux/pcsx-redux) the loader can be started from outside then. Take `cdi.ps-exe` from the releases
here, or make it with `DISC=1`:

```
pcsx-redux -iso disc.cue -loadexe cdi.ps-exe -run
```

or open the image with `File` / `Open Disk Image` and then the loader with `File` / `Open Binary`. The image has to be a `.bin` of whole
sectors, 2352 bytes each, alone or with its `.cue`; a CHD is not read. A `.cue` that says
`CDI/2352` for a track needs a PCSX-Redux development build from December 27, 2026 or later; for an older one, change that to `MODE2/2352`. When a program wants something that is not there,
the loader stops, and the first lines on the screen say what: the name and number of the system call with its registers, or the group and
number of a function. Things that a program can do without are left out, with a line about it, and
the list of them comes with the stop. `cdi-trace.ps-exe` prints the system calls before that, on the debug output, with the time in seconds; one that looks like one of the last ones is only counted. `cdi-speed.ps-exe` (`EXTRA=-DSTATS`)
says every two seconds what the time went to, in scanlines.

## Layout

- `m68k/`: for user-mode code only: the interpreter (`m68k.cpp`), and the translator (`jit.cpp`), which leaves to it
  what it can't do: divisions, decimal arithmetic, `ADDX` and `SUBX`, `ROXL` and `ROXR`, and some rare ones.
- `os/`: modules, memory, paths and system calls.
- `ps1/`: the PlayStation program.
- `tests/`: program modules with their sources: `hello`, `fox`, `aurora`, `iris`, `scenes`, and `files`, which checks 39 things about reading from a disc
  that `files.py` makes for it, and `play` with `play.py`, for reading in real time. `song`, with a disc by `song.py`, plays music that is made there too, and
  `maps` with `maps.py` does the same with sound effects from its memory, and checks their times. `ring` with `ring.py` takes pictures out of three buffers in turn at the speed of the disc, as an animation does, and `stall` is the same one with
  pauses that make it too slow for that. `phases` has more code than there is room for in translation. And `runlength`, which checks and measures the run-length code on the console.
- `host/`: the PC program, and `vectors`, which runs the user-mode half of
  [SingleStepTests/m68000](https://github.com/SingleStepTests/m68000): 158659 instructions, and all of them end with the
  right registers, memory and flags. `jit` does the same with the translator, on a small interpreter for the console's
  CPU, and compares the two on random programs; `runjit` is `run` with the translator. `tables` compares the
  way through the line tables that skips what is known with a plain one, over random tables. `make -C host check
  VECTORS=<checkout>` runs the checks.

## Sources

The system calls follow the OS-9/68000 Technical Manual as cdi-sdk's headers give it, and the CD-i Full Functional
Specification (the "Green Book", May 1994). Values that come from neither are marked in the code.

The books have no numbers for the functions of the video and sound devices and of the C library module. Those were looked up
in lists of interface numbers. The comments at the tables in `os/calls.hh`, `os/video.cpp`, `os/sound.cpp` and `os/library.cpp`
say which ones a running program has passed, and which are only from a list. For the C library module, that is all of them so far.
