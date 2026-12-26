# ZAKSIM

Simulator of two sister computers, [ZAK180](https://github.com/agkaminski/ZAK180) and
[ZAK181](https://github.com/agkaminski/ZAK181), with a debugger. It simulates the hardware:
Z180 at 6.144 MHz with all its on-chip devices and MMU, EPROM, 1 MB of RAM, VGA card,
keyboard matrix, sound generator, PIO, serial ports, and a floppy disk controller (ZAK180)
or a CF card (ZAK181). It knows nothing about the software: EPROM and disk images are up to
you.

![The debugger](docs/debugger.png)

![ZAK181 with the test program](docs/zak181.png)

## Build

Linux or macOS (serial ports use POSIX), CMake 3.16+, a C11 and a C++17 compiler:

    cmake -S . -B build
    cmake --build build -j

SDL3 is taken from the system. If it's not there, SDL 3.4.22 is downloaded and built.
On Debian or Ubuntu this needs the headers of the window system first:

    sudo apt install build-essential cmake git libx11-dev libxext-dev libxrandr-dev \
        libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev \
        libwayland-dev wayland-protocols libegl-dev libpulse-dev libasound2-dev

The last two are for the sound. [Dear ImGui](https://github.com/ocornut/imgui), used for
the menu and the debugger, is always downloaded.

`-DZAKSIM_GUI=OFF` builds a version without windows, in pure C and without any libraries.

## Usage

    build/zaksim --floppy disk.img eprom.bin
    build/zaksim --machine zak181 --cf card.img eprom.bin

EPROM is a binary image of up to 16 KiB. Floppy and CF images are raw sectors. What the
computer writes goes at once to the image file, unless it's inserted as read only. Images can
be also chosen from the menu or dropped on the window. `--help` lists all options.

ZAKOS boots from the drive 1, so `--floppy` inserts the disk there, `--floppy0` is for the
other one.

`--fdc pc8477b` puts National PC8477B in the socket of the floppy disk controller instead of
Intel 82077AA. Programs see the difference mostly when they use DMA.

| Key                     | Function                            |
|-------------------------|-------------------------------------|
| Pause or Ctrl+Alt+P     | pause, continue                     |
| Ctrl+Alt+D              | show or hide the debugger           |
| Ctrl+Alt+R              | reset                               |
| Ctrl+Alt+Enter          | full screen                         |
| Menu or right Meta      | Fn                                  |

Other keys go to the simulated keyboard, by their position on a US keyboard. Keys that
the computer doesn't have (F1-F12, `` ` ``) are pressed as a combination with Fn.
`--keyboard 68` selects the 68-key layout.

### Serial ports

`--usb` is ASCI 1 and `--rs232` is ASCI 0. They can be changed later in the menu. Each can be
connected to:

| Connection     | Meaning                                                      |
|----------------|--------------------------------------------------------------|
| `none`         | nothing (default)                                            |
| `stdio`        | the terminal the simulator was started from                  |
| `tcp:PORT`     | TCP server on localhost, e.g. for `nc localhost PORT`        |
| `pty`          | new pseudo terminal, its name is printed at the start        |
| `/dev/ttyUSB0` | real serial port, set to the baud rate chosen by the program |

### Debugger

The debugger has its own window. It can stay open in the background while the computer is
running, and it shows up by itself when a breakpoint is hit. `--debug` stops before the first
instruction.

| Key        | Function                                    |
|------------|---------------------------------------------|
| F5         | continue, pause                             |
| F11        | step into                                   |
| F10        | step over calls, LDIR and similar           |
| Shift+F11  | step out of the function                    |
| F4         | run to the cursor                           |
| F9         | set or remove a breakpoint at the cursor    |
| Ctrl+G     | go to an address or a symbol                |
| Ctrl+P     | go to PC                                    |

- **Code** is shown with logical and physical addresses, symbols and names of ports. Click the
  margin to set a breakpoint, use the right button for more.
- **Memory** has three views: logical (as the CPU sees it through the MMU), physical and VRAM.
  Click a byte and type digits to change it. A view can follow a register. Sectors of disk
  images can be seen too.
- **I/O**: all on-chip registers and every device have their own panels, `I/O space` shows the
  external and internal ports together. Looking at them has no side effects. Writing does the
  same as `OUT`.
- **Values** that have changed since the last stop are red. Click a register to change it.
- **Breakpoints** stop on execution, on reads and writes of memory (logical or physical, ranges
  too, also by DMA), on I/O, on interrupts, on undefined opcodes and on HALT
  with interrupts disabled. A condition can be added,
  e.g. `c == 37 && [hl] != 0`. Numbers are hexadecimal, `[x]` is a byte of the logical memory,
  `data` and `addr` describe the access.
- **Symbols** are loaded from `.map` and `.noi` files of SDCC, or from lines like
  `name = 1234`. Many files can be loaded and each can be turned off, which helps when programs
  use the same addresses.

Panels can be moved, docked and closed, the `Window` menu restores the layout.

Breakpoints and symbols can be also given in the command line:

    build/zaksim --floppy disk.img --symbols kernel.map --break 9A52 --break p02400 eprom.bin

### Without the window

`--headless --seconds N` runs N seconds of the simulated time, `--speed 0` doesn't wait for
the real time. With `--type`, `--text`, `--screenshot` and serial ports it can test programs:

    build/zaksim --headless --speed 0 --seconds 15 --floppy disk.img --usb stdio --text eprom.bin

`--break` works here as well: the simulation ends there and the reason is printed. More options
for tests:

- `--expect TEXT` ends the simulation as soon as the computer sends the text by any of its serial
  ports, with the exit code 0. If `--seconds` pass without it or a breakpoint stops the computer,
  the exit code is 3. `--fail-on TEXT` is the opposite: this text means that the test has failed and
  ends it with the code 3. Both can be used many times. The port doesn't have to be connected.

      zaksim --headless --speed 0 --seconds 60 --floppy disk.img --stop-on-halt \
          --expect "ALL TESTS PASSED" --fail-on "FAILED" eprom.bin

- `--stop-on-halt` stops when the CPU executes HALT with interrupts disabled. Nothing but reset
  can wake it up then, so usually it's a panic of the system. In the debugger it's one of the
  events of breakpoints.
- `--dump` prints registers, MMU, code at PC, the stack and callers to the standard error at the
  end, with names if `--symbols` are given.
- `--random-ram SEED` fills RAM and VRAM with random data at the start, like on the hardware. The
  same number gives the same data, so a run can be repeated.
- `--save-state FILE` saves the whole computer at the end and `--load-state FILE` continues from
  there, e.g. to boot the system only once:

      zaksim --headless --speed 0 --seconds 22 --floppy disk.img --save-state booted.zakstate eprom.bin
      zaksim --headless --speed 0 --seconds 5 --load-state booted.zakstate --usb stdio

A state has everything but the contents of disks. The same image files are used after loading,
or others of the same size, if they are given in options. Remember that the system may have a part
of the old disk in its memory. `--seconds` and `--type-at` are counted from the loading. The file can
be loaded only by the same version of the simulator. States can be also saved and loaded in the
`Machine` menu.

## Tests

    ctest --test-dir build --output-on-failure

They check times of all instructions and on-chip devices of Z180, the other chips, a program
for ZAK181 (colours, scrolling, CF card) and ZAKOS on ZAK180: from EPROM, through the kernel
loaded from a floppy disk, to its shell. Exit codes of the program are checked too.

- `-DZAKSIM_ZAKOS_DIR=<dir>` uses your own build of ZAKOS, see `tests/zakos/README.md`.
- `-DZAKSIM_ZEXDOC=<file>` adds the Z80 instruction exerciser (`zexdoc.com`). It takes several
  minutes. All its tests pass.

ZAKOS doesn't support ZAK181 yet, so this computer was checked only with its own test program.

## How it works

One step of the Z180 core is one instruction. Every machine cycle in it, with wait states,
refresh and DMA, moves the other devices forward before data is transferred, so programs see
devices in the right clock cycle. The disk spins and bytes pass under the head at their real
speed: a program that is too slow gets an overrun, like on the hardware.

| File                          | Part                                          |
|-------------------------------|-----------------------------------------------|
| `src/z180.c`, `src/z180_io.c` | CPU with MMU, on-chip devices                 |
| `src/machine.c`               | the whole computer, decoders                  |
| `src/vga.c`, `ay.c`, `pio.c`, `keyboard.c`, `fdc.c`, `cf.c`, `serial.c` | devices |
| `src/state.c`                 | saved states                                  |
| `src/debug.c`, `disasm.c`     | debugger, without the user interface          |
| `src/gui.cpp`, `panels*.cpp`  | windows                                       |

### DMA of the floppy disk controller

DREQ1 of the CPU is `~(DRQ | INT)`, as in the ZAK180 schematic since the commit 335d672. DACK is
pulled up, so the DMA mode of the controller (ND = 0 in SPECIFY) can't transfer anything: `DRQ`
is active, but reads and writes of the FIFO don't count without DACK. In the non-DMA mode INT is
the request and the FIFO is accessed with CS, like by the CPU.

What decides if it works is time, so it's simulated in the resolution of nanoseconds:

- Z180 samples DREQ1 at the rising edge of the clock before T3 of the write cycle. When it writes
  to the FIFO, WR is still active then. INT can't be cleared yet, so with the level sense the FIFO
  gets bytes it has no place for. The edge sense needs a new edge of INT for each byte.
- INT is cleared after the end of RD or WR with the longest delay from data sheets: 55 ns in
  PC8477B, t5 + 125 = 375 ns at 500 kb/s in 82077. 23 ns are added for the gate and 20 ns for the
  setup time of DREQ1. A real 82077AA may be faster, but it isn't guaranteed.
- PC8477B has the non-burst mode (the MODE command), where INT is inactive for 350 ns after each
  byte.

| Transfer by DMA channel 1    | PC8477B                | 82077AA                       |
|------------------------------|------------------------|-------------------------------|
| read, level                  | works                  | needs 2 memory wait states    |
| write, level                 | never                  | never                         |
| write, edge, FIFO            | in the non-burst mode  | never                         |
| read or write, edge, no FIFO | works                  | works, 16 us for each byte    |

## Differences from the hardware

ZAK181 is simulated as if errors of its revision E were fixed:

- I/O devices are at addresses given in its README. In the schematic the address lines A5-A7
  of the decoder U8 (74HC138) are in the reversed order.
- DCD0 is active. In the schematic it isn't connected, in ZAK180 it's tied to the ground.

Simplifications and things that documents don't specify:

- Access to the video memory while the picture is drawn doesn't disturb the picture.
- Nothing on the bus reads as 0xFF.
- CTS of serial ports is always active. Received data waits until the receiver is enabled.
- Multiprocessor mode of ASCI: received bytes always have the MPB bit set.
- Writes to the area of the enabled EPROM are lost.
- On-chip data registers have no additional wait states, which on the hardware depend on the
  phase of the internal clock.
- Floppy drives are ready at once after the motor is turned on. Images hold only data, so
  deleted data marks and formats other than 512-byte sectors can't be stored.
- TC and DACK of the floppy disk controller aren't connected in ZAK180, so transfers end after
  the last sector given in the command, with the End of Cylinder error, like on the hardware.
  For 82077AA the times of INT come from the data sheet of 82077SL, the one in the ZAK180
  repository. MODE of PC8477B sets only the FIFO, its SET TRACK command isn't supported.
- Times of CF operations are approximate and its geometry (CHS) is made from its size.
- External signals of PIO are pulled up, they can be changed in the debugger.
- RAM is cleared at the start, on the hardware its contents are random (see `--random-ram`).

## License

The simulator is available under the [MIT license](LICENSE). Other parts:

- `rom/font.bin` is the font EPROM from the ZAK180 repository, made from
  [raster-fonts](https://github.com/idispatch/raster-fonts). ZAK180 is under CC BY-NC 4.0.
- `tests/zakos` has binaries of [ZAKOS](https://github.com/agkaminski/ZAKOS), which is under
  CC BY-NC 4.0. They are used only by tests.
- `assets/DejaVuSansMono.ttf` has [its own license](assets/DejaVuSansMono-LICENSE.txt), it's
  used by the menu and the debugger.
- SDL3 (zlib license) and Dear ImGui (MIT) are linked to the program.
