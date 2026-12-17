# Builds the emulator with the portable mingw-w64 toolchain.
#
#   .\build.ps1                 -> nc2000.exe        (x64, GUI)
#   .\build.ps1 -XP             -> nc2000_xp.exe     (32-bit / WinXP, SDL2 2.0.22)
#   .\build.ps1 -Debug          -> -O0 -g3
#
# The toolchain is NOT part of this repo.  Resolution order:
#   1. -Toolchain <dir>
#   2. $env:NC2K_TOOLCHAIN
#   3. <repo>\toolchain
#   4. ..\WQX_NC3K_SYS\toolchain        (local dev fallback, the old NC3000 tree)
#
# Expected layout (same as the old NC3000 tree):
#   toolchain\mingw64\mingw64\bin\g++.exe        + sdl2\SDL2-2.32.10\x86_64-w64-mingw32
#   toolchain\mingw32\bin\g++.exe                + sdl2_xp\i686-w64-mingw32   (SDL2 2.0.22)
param(
    [string]$Target = '',
    [switch]$Debug,
    [switch]$Headless,
    [switch]$XP,
    [string]$Toolchain = '',
    [string[]]$Extra
)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
function Find-Toolchain {
    param([string]$explicit)
    $cands = @()
    if ($explicit) { $cands += $explicit }
    if ($env:NC2K_TOOLCHAIN) { $cands += $env:NC2K_TOOLCHAIN }
    $cands += (Join-Path $root 'toolchain')
    $cands += (Join-Path (Split-Path -Parent $root) 'WQX_NC3K_SYS\toolchain')
    foreach ($c in $cands) {
        if ($c -and (Test-Path (Join-Path $c 'mingw64\mingw64\bin\g++.exe'))) { return (Resolve-Path $c).Path }
    }
    throw "toolchain not found. pass -Toolchain <dir> (expected <dir>\mingw64\mingw64\bin\g++.exe)"
}
$tc = Find-Toolchain $Toolchain
Write-Host "toolchain: $tc"

if ($XP) {
    $gxx = Join-Path $tc 'mingw32\bin\g++.exe'
    $gcc = Join-Path $tc 'mingw32\bin\gcc.exe'
    $sdl = Join-Path $tc 'sdl2_xp\i686-w64-mingw32'
    $objDir = Join-Path $root 'obj_xp32'
    $osFlags = @('-D_WIN32_WINNT=0x0501', '-DWINVER=0x0501', '-DNTDDI_VERSION=0x05010000')
    $defaultTarget = if ($Headless) { 'nc2000_xp_headless.exe' } else { 'nc2000_xp.exe' }
} else {
    $gxx = Join-Path $tc 'mingw64\mingw64\bin\g++.exe'
    $gcc = Join-Path $tc 'mingw64\mingw64\bin\gcc.exe'
    $sdl = Join-Path $tc 'sdl2\SDL2-2.32.10\x86_64-w64-mingw32'
    $objDir = Join-Path $root 'obj'
    $osFlags = @()
    $defaultTarget = if ($Headless) { 'nc2000_headless.exe' } else { 'nc2000.exe' }
}
if ($Target -eq '') { $Target = $defaultTarget }

if (!(Test-Path $gxx)) { throw "compiler not found: $gxx" }
if (!(Test-Path (Join-Path $sdl 'include\SDL2\SDL.h'))) { throw "SDL2 not found in $sdl" }

# ---- C++ sources (upstream list + our additions) -------------------------
$coreSources = @(
    'nc2000.cpp', 'main.cpp', 'display.cpp',
    'cpu_loop.cpp', 'cpu_loop_new.cpp', 'cpu.cpp', 'comm.cpp',
    'mem.cpp', 'io_new.cpp', 'rom.cpp', 'nor.cpp', 'nand.cpp', 'ram.cpp',
    'dsp_new/dsp_cmd.cpp', 'dsp_new/dsp_core.cpp', 'sound.cpp', 'cmd.cpp', 'console.cpp',
    'ansi/w65c02cpu.cpp', 'ansi/w65c02op.cpp',
    'NekoDriverIO.cpp', 'key_new.cpp', 'rtc.cpp', 'timer_ab.cpp',
    'compare/c6502.cpp', 'misc/experiment.cpp',
    'settings.cpp', 'iv_uart.cpp',
    'dsp061_bridge.cpp',
    'lcdstripe/json.cpp', 'lcdstripe/lcdpainter.cpp',
    'misc/disassembler.cpp', 'misc/disassembler_new.cpp',
    'misc/udp_server.cpp', 'misc/convert.cpp'
)
if ($Headless) {
    $coreSources = @('headless/main_headless.cpp') + ($coreSources | Where-Object { $_ -ne 'main.cpp' -and $_ -ne 'display.cpp' })
}

# ---- C sources: the SPCE061A coprocessor (plain C99) ---------------------
$cSources = @(
    'dsp061/unsp.c',
    'dsp061/spce061a.c',
    'dsp061/nc3000_dsp.c',
    'dsp061/unsp_jit_x64.c'
)
$cFlags = @('-std=c99', '-O2', '-Werror=array-bounds', "-I$root\dsp061", "-I$root") + $osFlags

New-Item -ItemType Directory -Force -Path $objDir | Out-Null
$newestDspHeader = Get-ChildItem -LiteralPath (Join-Path $root 'dsp061') -Filter '*.h' -File |
    Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
$cObjects = @()
foreach ($c in $cSources) {
    $full = Join-Path $root $c
    if (!(Test-Path $full)) { throw "missing source: $full" }
    $o = Join-Path $objDir ((Split-Path -Leaf $c) + '.o')
    $cObjects += $o
    if (Test-Path $o) {
        $builtAt = (Get-Item $o).LastWriteTimeUtc
        if ($builtAt -gt (Get-Item $full).LastWriteTimeUtc -and
            $builtAt -gt $newestDspHeader.LastWriteTimeUtc) { continue }
    }
    & $gcc @cFlags -c $full -o $o
    if ($LASTEXITCODE -ne 0) { throw "failed to compile $c" }
}

$opt = if ($Debug) { @('-O0', '-g3') } else { @('-O2', '-g3') }
$cxxArgs = @(
    '-std=c++11', '-DHANDYPSP', '-pthread',
    '-Wno-deprecated-declarations', '-Wno-write-strings',
    '-Wno-narrowing', '-Wno-unused-variable', '-Wno-unused-but-set-variable',
    "-I$root", "-I$sdl/include", "-I$sdl/include/SDL2", "-I$root\dsp061"
) + $osFlags + $opt + @(
    '-static', '-static-libgcc', '-static-libstdc++'
) + $Extra + $coreSources + $cObjects + @(
    '-o', (Join-Path $root $Target),
    "-L$sdl/lib", '-lmingw32', '-lSDL2main', '-lSDL2',
    '-luser32', '-lgdi32', '-lwinmm', '-limm32', '-lole32', '-loleaut32',
    '-luuid', '-lversion', '-ladvapi32', '-lsetupapi', '-lshell32', '-lhid', '-lws2_32'
)

Push-Location $root
try {
    & $gxx @cxxArgs
    if ($LASTEXITCODE -ne 0) { throw "build failed (exit $LASTEXITCODE)" }
    Write-Host "built $Target"
} finally {
    Pop-Location
}
