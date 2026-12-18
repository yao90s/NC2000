# NC2000 + NC3000 (branch `nc3000`)

Fork of [wangyu-/NC2000](https://github.com/wangyu-/NC2000) that adds the
NC3000's SPCE061A voice coprocessor.

The local `new_main` tracks `wangyu-/NC2000:new_main`. Merge changes from
that branch into `nc3000` to retain the NC3000 audio implementation.

## Windows R2 · 2026-12-18

[Portable package and checksum](https://github.com/yao90s/NC2000/releases/tag/nc3000-20261218-r2) · [Chinese quick start](README.md) · [Performance report](docs/nc3000-wqx-web-061.md)

The package contains both GUI and headless executables for x64 and x86.
Run the commands below in the extracted `app` folder, or from the project
root after building and copying `roms/`. Use `nc2000_xp_headless.exe` on
32-bit Windows. The GUI launchers remain at the top level of the package.

### Changes since the first December 18 build

The [standalone SPCE061A changes](https://github.com/yao90s/WQX-SPCE061-Emulator/commit/247ed85fc5484818a1904d8813422abf90383f47)
were integrated in [3459366](https://github.com/yao90s/NC2000/commit/3459366a22d7d2407b6c1dec56bbcb21781b430f).
The 6502 volume cap at `$0A98` belongs to the host. Direct calls clamp to
the 283D level table at 0–15. The 061 has 2,048 RAM words, `$0000–$07FF`.
The link rejects missing payloads and lengths above 255 for command `0x22`.
The direct input file must contain whole 18-byte frames. Keyboard coordinates
are in the range 0–7, and a RAM dump must fit the 64 KiB CPU address space.

Timer A is driven by the firmware by default. A positive `fire_every` can
replace it during diagnostic playback when `audio_off` is clear. The full
emulator leaves this override disabled. A batch without timer or timebase
events advances in constant time. Otherwise the interpreter preserves each
edge, counting coincident A and B edges once in either-timer DAC mode.

### Choosing a recording

| Option | What the file contains |
|---|---|
| `--dump-061 song.wav` | A listening copy at the first output rate. Later samples are held for their original durations. Trailing holds after the last firmware write are omitted. |
| `--dump-061-raw codes.wav` | Every DAC2 latch, including final holds. The header uses the highest rate seen. Use this for sample comparisons. |
| `--mix-test` or `--mix-jitter` | Virtual sound card statistics. Run separately from a DAC dump, which bypasses the mixer queue. |

The first network song runs at 31,958 Hz following the 63,833 Hz boot music.
A single WAV header cannot describe both clock rates. R2 captures each
sample at the latch with its source rate. The signed 16-bit output retains
10 significant bits. JIT verification suppresses duplicate callback output
when replaying a translated block in the interpreter.

### Release checks

Both Windows builds passed [DAC](test/dac.c), [volume and packet limits](test/volume.c),
[UART framing](test/uart_frame.cpp), [capture](test/dac_capture.cpp) and
[1,583 decoder wait comparisons](test/ms01_wait.c). Jitter tests showed zero
missing samples during seconds 21–36 of the first network song and 23–30
of Huarongdao. The two packaged headless executables produced matching
listening copies and matching raw files on the same test image. Timing can
vary with the RTC and NAND contents. SDL tests used a dummy audio device.

The following development history includes earlier measurements of register
writes and boot behaviour. Use the R2 modes above for new recordings.

### Upstream sync (2026-12-17)

Merged upstream through [321c8ff](https://github.com/wangyu-/NC2000/commit/321c8ffc946ab8afdee56717fcaca11adb69ad45).
The Windows and CMake builds use the upstream SPDS104A decoder, timers,
RTC and assembly file manager. NC3000 keeps its 9.65 MHz clock and drives
the 061 from the actual CPU cycles executed in each slice. The upstream
target cycle counter carries any overshoot into the next slice.

The NC3000 BIOS reads bit 7 of $1C before scanning the special keys.
During a scan, preserve the latch and report the key group on bit 5.
For battery reads, use the upstream detection threshold and BATAB flag.
A regression here lets the dictionary display a word while ignoring Page Up.

On the test NAND the 32-bit and 64-bit builds each produced two S600
streams for apple. The first network song ran at 31,958 Hz with no
underruns in the 16 full seconds measured after startup. Huarongdao
ran at 63,833 Hz. The file manager listed the root directory, and
saving and loading the main menu reproduced the same LCD bytes.
Self-test 9 returned 01 on the nc3000_dl image. Tests used emulated
audio and the SDL dummy driver. Keep a copy of older save files when
switching branches. A main-menu save from the December 16 build loaded
with identical screen data and played the first song after navigation.
Restoring a song in progress was not tested.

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
| `iv_uart.cpp` | `$3A-$3D` routing: 061 session vs host; `$3B`/`$3C` status bits |
| `nc2000.cpp` | `RunTimeSlice()` time-base carry + `49152000/CYCLES_SECOND` to the 061 |
| `headless/` | regression harness and rate-aware DAC capture (`--dump-061`, `--dump-061-raw`) |
| `dsp_new/` | upstream SPDS104A command interface and audio decoder |

## Build

The toolchain (mingw-w64 + SDL2) is not in this repo.  Resolution order:
`-Toolchain <dir>`, `$env:NC2K_TOOLCHAIN`, `./toolchain`, `../WQX_NC3K_SYS/toolchain`.

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1          # nc2000.exe   (x64)
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Headless # nc2000_headless.exe
powershell -ExecutionPolicy Bypass -File .\build.ps1 -XP      # nc2000_xp.exe (32-bit/WinXP)
powershell -ExecutionPolicy Bypass -File .\build.ps1 -XP -Headless
```

All four targets are verified to build with the (external) mingw-w64 + SDL2
toolchain; the 32-bit XP headless build reproduces the x64 acceptance numbers
exactly (it uses the interpreter - the x86-64 dynarec is compiled out).

`build.ps1` is the tested build path.  `CMakeLists.txt` (upstream's) now also
lists `dsp061_bridge.cpp` + the four `dsp061/*.c` files, but that path has not
been re-tested here (no cmake on this machine).

## Run

```powershell
# NC3000 (needs the FULL 69,172,224-byte nand dump, not a truncated one)
.\nc2000.exe --nc3000 --rom D:\roms\nc3000

# the 061 firmware: 64 KB factory dump (order: --dsp-fw, NC3_DSP_FW,
# roms/dsp/061.dat, <rom>.061)
$env:NC3_DSP_FW = 'C:\path\to\061.dat'
```

`roms/` is git-ignored. Copy the complete `app/roms` folder from the
portable package or use matching dumps from your own device. The 283D
factory dump contains 65,536 bytes. The emulator maps its first 64,512 bytes
to words `0x8200–0xFFFF`. Without the 061 firmware the NC3000 boots silently.

## Status / known issues

* NC3000 boots to the "闪存中有数据 清除吗" prompt with a full-size NAND dump.
  A **truncated** `.nand` (e.g. 53.7 MB from a 64 MB device) makes upstream pad
  to 69 MB with 0xFF; the firmware then believes the filesystem is damaged and
  powers off before drawing anything.  Use a complete dump.
* Boot → 2×6 main menu → 游戏 → 华容道 (level select and the board) all work
  with `NC3_AUTOKEYS`; the 061 is loaded and running.
* **The DSP link works.**  The old standalone tree's `spce061_bridge.cpp` was
  ported into `dsp061_bridge.cpp` and the `$3A-$3D` wiring was fixed (see
  below). See the [regression checklist](#regression-checklist) for commands.

### Early port measurements

The following reset and playback measurements were made before the 10-bit
timer-latched DAC. The historical dictionary and S600 captures contained
39,999 and 195,169 samples respectively. These counts describe the original
write trace and are retained for the investigation below.

Root cause of the old dead link (was: ~2000 `$3A` accesses, none at bank 0,
  `tx=0`): with `ENABLE_SERIAL_PORT` undefined, the stubbed host-serial backend
  returned `false` from `is_write_ready()`, so `$3B` bit5 (TxRDY) read as 0
  forever.  The BIOS waits for TxRDY before every protocol byte, gave up after
  ~12 polls and never sent the `0xBB` handshake.  Fixed in `iv_uart.cpp`:
  `is_write_ready()`/`is_read_ready()` now come from the 061 (`$3A` data is
  routed only during a 061 session and only while `TMR` bit5 enables the UART,
  as in the old tree).  `NC3_UART_OWNER=061|host` overrides the auto session.
* The remaining 2-sample delta is **not** a DSP issue.  Both trees feed the
  061 the identical instruction sequence; the difference is that the ported
  6502/BIOS flow performs **two extra** early DSP initialisations (5 × `$0E`
  /RESET pulses vs 3 in the old tree), and each boot-time `spce_init` runs the
  061 through its start-up, which writes one `DAC=0` sample.  Evidence:
  `new[n+2] == old[n]` for every sample of both the dictionary stream (39,997)
  and the S600 `--dsp-play` stream (195,167 → 195,169); only 2 leading zero
  samples differ.  The same extra init also adds the 6 handshake bytes
  (`BB 0A AA 00 AA 01`): `sent=3858` (old) vs `3864` (new) for the S600 run.
  Byte-level diff with the documented old baseline SHA
  `E0D5B5FE…AB67` therefore matches after dropping those 2 samples.

### Why the ported tree runs the 061 reset twice more

Traced with `NC3_TRACE_F97C=1` (new) and `--count/--stack-at F97C` (old source
build) over the 20 s dictionary run:

| tree | `$F97C` inits | when (ms) | return stack (top frame first) |
|---|---|---|---|
| old | 3 | 12055, 12190, 13536 | `$60F9 ← $B147 ← $442A ← $E9C6` (×3) |
| new | 5 | 426, 7312, 12071, 12206, 13552 | 12071/12206/13552 = **byte-identical** to old; 426 = `$60F9 ← $B547 ← $E9C6`, 7312 = `$60F9 ← $3047 ← …` |

So the pronunciation path is exactly the same; the two extra entries come from
**different call sites** (`$B547`, `$3047`) that the old tree never executes.
They enter the *full* pulse routine at `$F965` (`LDA $0435 / AND #$F7 /
STA $0E` → `JSR $FB73` delay → `ORA #$08 / STA $0E`), while the old tree at
~437 ms only runs the plain "set bit3" code at `$C2D0` (`LDA #$08 / STA $0E`,
a no-op because bit 3 is already high from the t=0 boot).

The trigger is a **sub-millisecond boot-phase offset**, not a 061/link
difference.  Evidence (CPU-visible 64 KB snapshots, `--snap-at`):
at 1 ms the stack/far-call shadow `$043C` already differs (`D2` vs `D3`);
at 8–15 ms only the top stack byte differs; at 20 ms the bank-switched page at
`$3000` differs (same physical page, different phase); at 40–300 ms the only
difference is the `$30CB` UART-init delay-loop counter.  By 420 ms the
far-call/bank shadows (`$0435/$0436/$0437/$043B/$043C`) diverge and the
firmware takes the "re-init the DSP" branch instead of the old tree's
"just set /RESET" branch.  The two trees' `nand.cpp` (boot-time NAND timing)
is the most likely source of that offset (not proven yet); it is **not**
fixable in the bridge.

* 061 self-test item 9 (`NC3` → 自测 → `SPCE061检测`) passes:
  ```powershell
  .\nc2000_headless.exe --nc3000 --rom <roms/nc3000> --ms 33000 --hold 150 `
    --press 4000 5 6 --cmd-at 30000 "call1 04 10" --dump-ram 0x3F0 1 out\r.bin
  # out\r.bin[0] = 01 ; [061] sent=12 recvd=16 hist=C0 BB 0B BB
  ```
  (`call1`/`call` are headless stubs that fire one `INT bank:idx` and store the
  returned carry in `$03F0`; the same commands exist in the old tree.)
* 061 firmware loading from the NAND (`/sysdir/升级061.bin`) is not implemented
  yet - for now the 64 KB dump must be supplied via `--dsp-fw` / `NC3_DSP_FW`.
* The Windows builds now use the upstream SPDS104A core. NC2000 ROM playback still needs a hardware comparison.
* NC3000 clock: 9.65 MHz (real device, measured from its own prompt tones).
* The old tree's remaining port work (self-test menu plumbing, IrDA host bridge,
  `--uart-passthrough`) is still not ported here.

### Audio playback (why the GUI used to sound choppy)

The 061 decodes a dictionary word **~3.4x faster than realtime**: it writes all
~20,000 DAC samples (~540 ms of audio) in ~130 ms of emulated time, then drops
TimerA back to its ~8 kHz idle rate and sends `0xAA 01` (sleep).  The host-side
queue has to play that out.  Two things used to get in the way:

* `nc3_dsp_run()` clocked the DAC FIQ **only while the firmware's decode-gate
  bit was high**, so the stream rate was active for only ~130 ms of the 540 ms;
* the gate/`0xAA 01` path **flushed the queue** at that point, dropping
  **14,651 of 20,000 samples (73 % of every word)**, and the resampler then
  replayed whatever was left at the 8 kHz idle ratio (4.6x slow).

Measured with the headless virtual sound card (`--mix-test`, 44.1 kHz
consumer): before, `produced=39999 consumed=8079`, 7,703 starves/s during the
word.  Fixes:

* `dsp061_bridge.cpp`: a stream is armed while **TimerA runs at a stream rate
  (>= 12 kHz)**, not only while the gate bit is set; end-of-stream no longer
  flushes the queue.
* `sound.cpp`: the resampler **latches the last stream rate** and keeps using
  it until the queue drains (the idle rate is never latched - that is the trap
  the old tree hit).
* `iv_uart.cpp`: `0xAA 01` only ends the UART session; it does not flush.

After: `produced=39999 consumed=39999` (nothing dropped), ~4 k starves/s left
(mostly the lead-in before the first decoded sample).  The decoded audio itself
is unchanged (same SHA as before the fix, and still identical to the old tree
after the 2-sample shift).

### Performance: where the CPU actually goes

The 061 and the 6502 run in the same thread; `dsp061_bridge.cpp` calls the 061
core **directly** (`$3A` write -> `n3_send` -> 061 UART peripheral), there is no
queue or serialisation between them.  Removing/merging the bridge layer would
save nothing measurable - the cost is the 061 interpreter itself:

| scenario | `[061] busy` | notes |
|---|---|---|
| 20 s dictionary run (mostly idle) | ~36 % of wall | idle slices are capped at 3000 061 insns |
| 30 s S600 `--dsp-play` | ~84 % of wall | chip decodes at full 49.152 MHz budget |
| same, `NC3_JIT=1` | ~84 % (no gain) | dynarec works (`blocks=620`) but the per-instruction host hooks dominate |

`nc3_dsp_stats()` now prints the glue breakdown, e.g. for the 20 s dictionary
run: `ready 295 calls, rx 235864 calls / 62.2M insns = 64.8 % of all 061
insns, write 726, read 28`.  The BIOS polls `$3C` ~11.8k times/s and each poll
advances the 061 by 64/512 instructions - that is the real "connection" cost,
but those are the firmware's own instructions consuming the slice budget, not
bridge overhead.  Actual savings would come from optimising the 061 core/hooks
(old tree's plan §36.7), not from removing the bridge.

### Upstream comparison and 061 optimisation (2026-11-30)

The `nc3000` branch and `origin/new_main` share base `bf30221` and have
13 and 137 commits of their own, respectively. Upstream is at `a60e114`.
A trial merge reported conflicts in `comm.cpp`, `io_new.cpp`, `key_new.cpp`,
`nc2000.cpp`, and `sound.cpp`. Upstream also rewrites the NAND, memory map,
reset and timer models. Those changes need a dedicated NC3000 timing and
save-state regression. The new `dsp_new/` code implements the SPDS104A
parallel register interface. This branch emulates the NC3000's SPCE061A
through its UART and retains the measured 9.65 MHz main clock.

| Ported change | Upstream commits |
|---|---|
| 65C02 zero-page indirect pointer wraps from `$FF` to `$00` | `f822b3c` |
| Correct LCD persistence branch and reuse the streaming texture | `001d63e`, `469def6` |
| NC3000 NOR ID `BF D8`, program/erase completion and recovery from an invalid unlock | `dea97e2`, `46618d2`, `8a63861` |
| NAND command, address, data and erase-bound validation | `38505fd`, `f41d196` |
| RTC 10-bit day counter, read-only `TR_ms` and `MSR`, NC3000 baud codes | `e4e1943`, `e39ee95` |

The checked-in `dsp061/` core now checks the UART IRQ condition inline, caches
the resolved Timer A/B increments per device, and fetches ordinary ROM
instructions directly. The timer cache is refreshed when a source, crystal
or divider changes. UART polling, timer overflow and DAC clocking still
happen in the same order. `build.ps1` rebuilds the C objects when a 061
header changes so both the x64 and XP targets use the same device layout.

Windows x64 headless benchmark on an i9-12900H, with JIT off and full DAC
capture. Both builds include the upstream fixes. Three paired runs used
the same logical CPU and inputs. Process time is Windows
`TotalProcessorTime` and 061 time is the `[061] busy` log, which measures
scheduled slices.

| Workload | Median process CPU time | Median 061 slice time |
|---|---:|---:|
| 20 s dictionary run, including the boot tune | 10.219 → 9.172 s (−10.2%) | 4.515 → 3.543 s (−21.5%) |
| 20.5 s run with a 200-frame S600 stream | 7.453 → 6.047 s (−18.9%) | 7.079 → 5.573 s (−21.3%) |

The dictionary runs produced byte-identical WAVs before and after the 061
change. Compared with the branch before the upstream fixes, the same boot
tune and dictionary samples are present with 13 fewer samples between
them. The S600 test used the complete `lee2` dump and completed all 200
frames with zero timeouts. Its 195,169 samples at 36,790 Hz matched across
the x64 builds and the rebuilt XP headless binary.

The main-menu LCD matched the initial checkout. The Huarongdao level
selection produced the same LCD and 515,978 DAC samples at 63,833 Hz with
both 061 builds. Self-test item 9 returned `$03F0=01` on the complete
`nc3000_dl` dump. The timer comparison matched over 150,000 updates and
an interrupt-time timer control write. The x64 JIT differential boot
smoke and a NOR ID/program/erase smoke test passed.

All four Windows targets were rebuilt. The x64 SDL software-renderer
startup was exercised on Windows. Benchmark and regression output is in
`out/nc3000-upstream-20261130/`.

### Regression checklist

Run `.\nc2000_headless.exe --nc3000 --rom roms/nc3000 --dsp-fw roms/dsp/061.dat`
with the options below. Create `out` before writing into it. The 200-frame
fixture is a separate raw speech sample. Direct injection requires an idle
DSP that can accept a new handshake, so adjust the timestamp to the image.

| Item | Headless options | Expected result |
|---|---|---|
| Dictionary pronunciation | `--ms 24500 --hold 120 --press 6500 5 6 --press 12000 5 1 --press 13500 5 0 --press 15000 0 5 --press 15500 4 1 --press 16000 4 1 --press 16500 1 1 --press 17000 2 4 --press 18000 5 1 --press 19000 2 3 --press 21500 2 3 --dump-061 out\apple.wav` | Two pronunciations of apple. The source rate during speech is 36,790 Hz. |
| S600 direct feed | `--ms 20500 --hold 120 --press 6500 5 6 --dsp-play 12000 vnt200.bin --dump-061 out\s600.wav` | On the direct-feed test image, 195,263 samples at 36,790 Hz. The raw capture included 311,550 samples with terminal holds. |
| 061 self-test item 9 | `--ms 33000 --hold 150 --press 4000 5 6 --cmd-at 30000 "call1 04 10" --dump-ram 0x3F0 1 out\r.bin` | `out\r.bin[0] == 01` |
| boot to prompt | `--ms 15000 --dump-lcd out\lcd.bin` | LCD buffer has non-zero pixels (272 bytes at 15 s) |
| NC2000 regression | `--nc2000 --rom <roms/nc2000> --ms 3000` | boots, `cycles≈14,745,600`, no 061 activity |

### NC3000 audio and decoder wait loop (updated 2026-12-18)

On the shared UART, AA 01 releases the 061 only at command boundaries.
The first song under Network sends this pair inside a 0x33 data block
about 0.95 s into playback. See [test/uart_frame.cpp](test/uart_frame.cpp).
Replay it with `NC3_AUTOKEYS=6000:N,12000:ENTER,13000:F11,14000:DOWN,15000:DOWN,16000:DOWN,17000:DOWN,18000:ENTER,19000:ENTER`.
For the full test NAND, watch for continuing UART writes and audio at
31958 Hz after the first second.

Use `--mix-jitter` in place of `--mix-test` to exercise the SDL block size.
The virtual device requests 1024 frames, varies the callback time by ±9 ms
and runs 0.1% fast. The mixer primes about 60 ms of audio. When the queue
falls below 45 ms the bridge allows up to 1% extra DSP steps without changing
the output sample rate. The following test should report zero `starv+`
and continuous consumption from seconds 21 through 36. Idle time before
the song starts also increments the cumulative starvation counter.

```powershell
.\nc2000_headless.exe --nc3000 --rom roms/nc3000 --hold 150 --press 6000 5 6 --press 12000 5 1 --press 13000 0 0 --press 14000 3 1 --press 15000 3 1 --press 16000 3 1 --press 17000 3 1 --press 18000 5 1 --press 19000 5 1 --ms 36000 --mix-jitter
```

The 283D dictionary requests level 11 under normal battery conditions.
The emulator leaves the firmware gain alone, including its limiter at
$C769. P_DAC2 and P_DAC1 buffer bits 15..6. The NC3000 speaker follows
DAC2, latched on Timer A overflow before the FIQ under control word $00A8.
Timer A advances during UART polling and normal execution. Additional
host interrupts at the end of a slice would duplicate samples.
See [test/dac.c](test/dac.c) for quantization and timer checks.
Replay apple with `NC3_AUTOKEYS=6500:N,12000:ENTER,13500:F5,15000:A,15500:P,16000:P,16500:L,17000:E,18000:ENTER,19000:PAGEUP,21500:PAGEUP`.

The interpreter now batches complete iterations of the 283D A1600, MS01 and S600 wait loop
at $8232. It runs the first iteration normally, then advances the watchdog,
CPU cycles, instruction count and timers for the repeats before Timer A
overflows. A pending UART byte, a queued command, a decode request, tracing,
an active JIT or a different ROM disables this shortcut. The bridge still
uses the original CPU and DAC clocks. The headless log reports the number of
instructions skipped since the most recent DSP reset.

The [performance report](docs/nc3000-wqx-web-061.md) includes the input
sequence. Run [test/ms01_wait.c](test/ms01_wait.c) with the 283D dump to
compare the full peripheral and CPU state with ordinary interpretation.

## Debug switches

| variable / option | effect |
|---|---|
| `--dsp-fw <file>` | 061 firmware image (also `NC3_DSP_FW`; overrides the auto search) |
| `NC3_DBG` | once a second: 6502/061 PC, link counters, busy line, DAC |
| `NC3_DBG_IO` | first 4000 writes to `$3A-$3D` with bank/TMR |
| `NC3_DSP_POLARITY` | invert the `$0E` bit4 ready-line experiment |
| `NC3_TRACE_F97C` | log every `$F972/$F97C` DSP-reset pulse with the 6502 stack |
| `NC3_TRACE_READY` | log the first 40 `$0E` ready-line polls (061 busy/steps) |
| `--dump-061 <file>` | duration-correct mono WAV for listening |
| `--dump-061-raw <file>` | one PCM value per DAC2 latch for regression tests |
| `--mix-jitter` | virtual 1,024-frame callbacks with ±9 ms jitter and a 0.1% faster clock |
| `--mix-test` | headless: drive the 061 resampler with a virtual 44.1 kHz card (`[mix-test] produced/consumed/starves`) |
| `NC3_SND_DEBUG` | GUI: print `[mix] ratio/q/push/cons/starv/ovr` a few times a second |
| `--snap-at <ms> <file>` | headless: dump the CPU-visible 64 KB at that ms |
| `NC3_UART_OWNER=061\|host` | force the UART owner (default auto/session) |
| `NC3_DSP_NO_CAP` | do not cap the 061 to 3000 insns per slice while idle |
| `NC3_FAST_WAIT=0` | turn off the 283D decoder wait optimization for comparison (default on) |
| `NC3_RESET_BUSY_MS` | report `$0E` busy for N ms after a 061 reset (default 0) |
| `NC3_JIT=1` | x86-64 dynarec for the 061 (default off) |
| `NC3_JIT_HIST=1` | unSP opcode histogram at exit |
