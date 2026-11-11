# NC2000 + NC3000 (branch `nc3000`)

Fork of [wangyu-/NC2000](https://github.com/wangyu-/NC2000) that adds the
NC3000's SPCE061A voice coprocessor.  Everything the parent project supports
(NC2000 / NC2600 / NC1020 / NC1020TW / PC1000 / CC800 / NC3000 shell) is left
untouched; the 061 lives in `dsp061/` and is wired in through five small hooks.

## Why this branch exists

Upstream already emulates the NC3000's 6502 SoC, memory map, NAND, keyboard
and LCD.  What it does not have is the SPCE061A: on the real device that chip
decodes speech (S600/S200) and music (MS01/A1600) and drives the speaker, so
upstream's NC3000 is silent and self-test item 9 (`SPCE061检测`) fails.

`dsp061/` is a plain-C99 SPCE061A core (unSP interpreter + peripherals +
optional x86-64 dynarec), vendored from the author's standalone project.  No
submodule, no generated firmware blob: the image is loaded at run time.

## Layout

| path | what |
|---|---|
| `dsp061/` | unSP CPU, SPCE061A peripherals, NC3000 link protocol, dynarec |
| `dsp061_bridge.cpp/.h` | 061 <-> main-CPU glue (time base, UART, reset line, DAC) |
| `sound.cpp` | 061 DAC stream + resampler mixed into the existing audio callback |
| `io_new.cpp` | `$0E` bit4 = DSP busy / bit3 = DSP /RESET, `$1C` key groups |
| `iv_uart.cpp` | `$3A` bytes go to the 061 in NC3000 mode |
| `nc2000.cpp` | `RunTimeSlice()` gives the 061 `49152000/CYCLES_SECOND` insns/cycle |
| `dsp/` | stub for Lee's unpublished SPDS104A core (NC2000/NC1020 audio) |

## Build

The toolchain (mingw-w64 + SDL2) is not in this repo.  Resolution order:
`-Toolchain <dir>`, `$env:NC2K_TOOLCHAIN`, `./toolchain`, `../WQX_NC3K_SYS/toolchain`.

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1          # nc2000.exe   (x64)
powershell -ExecutionPolicy Bypass -File .\build.ps1 -XP      # nc2000_xp.exe (32-bit/WinXP)
```

## Run

```powershell
# NC3000 (needs the FULL 69,172,224-byte nand dump, not a truncated one)
.\nc2000.exe --nc3000 --rom D:\roms\nc3000

# the 061 firmware: 64 KB factory dump
set NC3_DSP_FW=C:\path\to\061.dat
```

Without `NC3_DSP_FW` the bridge looks for `roms/dsp/061.dat` and then
`<rom>.061`; if none is found the NC3000 still boots, just silent.

## Status / known issues

* NC3000 boots to the "闪存中有数据 清除吗" prompt with a full-size NAND dump.
  A **truncated** `.nand` (e.g. 53.7 MB from a 64 MB device) makes upstream pad
  to 69 MB with 0xFF; the firmware then believes the filesystem is damaged and
  powers off before drawing anything.  Use a complete dump.
* Boot → 2×6 main menu → 游戏 → 华容道 (level select and the board) all work
  with `NC3_AUTOKEYS`; the 061 is loaded and running (`reset entry $8243`).
* **Open: the 6502 never starts the DSP protocol.**  In a 30 s session the
  firmware issues ~2000 `$3A` accesses but *none* with the register bank
  (bk = `$3D & 3`) set to 0, so no data byte ever reaches the 061 (`tx=0`),
  the DAC stays at its 8 kHz idle rate and no samples are produced.
  The old standalone tree sends 702 bytes in the same dictionary scenario
  (`[061] sent=702 recvd=12`, 39997 samples @36790 Hz), so this is a wiring
  difference, not the 061 core.
  Next step: instrument a copy of the old tree
  and compare the `$3A`/`$3D` access sequence byte for byte.

  A/B done so far (old tree rebuilt in `%TEMP%\old3k` with the same trace):
  * dictionary lookup itself works on the new tree - the LCD shows
    "A [ei] 英文字母之第一个字母", and `$C7` decodes 0D / 0x61 / 0F;
  * both trees read the DSP ready line `$0E` as `08` (bit4 = not busy);
  * the old tree polls `$0E` **40+ times** before the handshake, the new one
    only **14** and then gives up, never writing `$3A = 0xBB`;
  * swapping in the old tree's ROM set changes nothing, so it is not the ROM.
  => the firmware gives up on the coprocessor after ~12 polls.  Next: find
  what it is waiting for in that loop (watch the firmware PCs between the
  `$0E` reads, or diff the two bridges' `nc3_dsp_ready()` side effects - the
  old one advances the chip by 24 instructions per poll, ours does too, but
  the old bridge also keeps a `link_active` window and a `g_slice_charged`
  budget that our trimmed version may have dropped).
* 061 firmware loading from the NAND (`/sysdir/升级061.bin`) is not implemented
  yet - for now the 64 KB dump must be supplied via `NC3_DSP_FW`.
* NC2000/NC1020/PC1000 audio needs Lee's SPDS104A core, which upstream does not
  publish; `dsp/dsp.cpp` here is a stub (beeper only).
* NC3000 clock: 9.65 MHz (real device, measured from its own prompt tones).
  Upstream uses 10.24 MHz.
* Headless harness / perf counters / IrDA host bridge / XP build are not ported
  into this tree yet.
