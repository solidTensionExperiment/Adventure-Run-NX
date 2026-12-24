# build-switch.ps1 - builds the Nintendo Switch .nro (port/switch/) on Windows.
#
# Runs scripts/build-switch.sh's steps with devkitPro's own MSYS2 tools: the devkitPro CMake
# toolchain only runs under devkitPro's MSYS2 CMake, not a native Windows one.
#
# Usage (from the repository root):
#   powershell -ExecutionPolicy Bypass -File scripts\build-switch.ps1 [-Clean] [-Jobs N]
#
# Needs: devkitPro (https://devkitpro.org/wiki/Getting_Started) with switch-dev, switch-sdl2,
# switch-mesa (with switch-libdrm_nouveau) installed, git, and RecompiledFuncs/ generated as for the PC build
# (BUILDING.md: N64Recomp + scripts/fix-recompiled.sh).
#
# Output: dist\switch\adventurerunnx\BeetleAdventureRacing.nro and dist\switch\AdventureRunNX-Installer.nro (needs Python 3)

param(
    [switch]$Clean,
    [int]$Jobs = 0
)

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Build = Join-Path $Root 'build\switch'
$Installer = Join-Path $Root 'build\installer'
$Dist = Join-Path $Root 'dist\switch\adventurerunnx'
$GlideN64 = Join-Path $Root 'lib\GLideN64'
$GlideN64Rev = '41c7ba273a6c9afb43c0574cf3cf5d139182d070'
$Patch = Join-Path $Root 'port\switch\patches\gliden64-switch.patch'

function Stop-Build([string]$Message) {
    Write-Host $Message -ForegroundColor Red
    exit 1
}

# devkitPro's install folder (C:\devkitPro by default).
$Dkp = $null
foreach ($candidate in @($env:DEVKITPRO, 'C:\devkitPro', 'D:\devkitPro')) {
    if ($candidate -and (Test-Path (Join-Path $candidate 'msys2\usr\bin\cmake.exe'))) {
        $Dkp = $candidate
        break
    }
}
if (-not $Dkp) {
    Stop-Build 'devkitPro not found (looked in $env:DEVKITPRO, C:\devkitPro, D:\devkitPro). Install it with switch-dev, switch-sdl2, switch-mesa and cmake.'
}
$Msys = Join-Path $Dkp 'msys2\usr\bin'
foreach ($tool in @('cmake.exe', 'ninja.exe')) {
    if (-not (Test-Path (Join-Path $Msys $tool))) {
        Stop-Build ("$tool not found in $Msys. From devkitPro's MSYS2 shell: pacman -S cmake ninja")
    }
}

if (-not (Test-Path (Join-Path $Root 'RecompiledFuncs\funcs.h'))) {
    Stop-Build 'RecompiledFuncs\ is missing. Generate it as for the PC build (BUILDING.md): N64Recomp beetle-adventure-racing-recomp.toml, then bash scripts/fix-recompiled.sh.'
}

# From here on every program's exit code is checked. Windows PowerShell turns what a program writes to a redirected
# stderr into an error, which 'Stop' would make fatal.
$ErrorActionPreference = 'Continue'

# GLideN64 at the revision DK64Recomp-NX ships, plus this port's patch.
if (-not (Test-Path (Join-Path $GlideN64 '.git'))) {
    Write-Host "== fetching GLideN64 $GlideN64Rev ==" -ForegroundColor Cyan
    git clone --filter=blob:none https://github.com/gonetz/GLideN64.git $GlideN64
    if ($LASTEXITCODE -ne 0) { Stop-Build 'git clone of GLideN64 failed.' }
    git -C $GlideN64 checkout --quiet $GlideN64Rev
    if ($LASTEXITCODE -ne 0) { Stop-Build 'git checkout of GLideN64 failed.' }
}
git -C $GlideN64 apply --reverse --check --ignore-whitespace $Patch 2>$null
if ($LASTEXITCODE -eq 0) {
    Write-Host '== GLideN64 patch already applied ==' -ForegroundColor Cyan
} else {
    Write-Host '== applying port\switch\patches\gliden64-switch.patch ==' -ForegroundColor Cyan
    git -C $GlideN64 apply --ignore-whitespace $Patch
    if ($LASTEXITCODE -ne 0) { Stop-Build 'The GLideN64 patch does not apply. Is lib\GLideN64 at the pinned revision?' }
}

# devkitPro's MSYS2 tools expect DEVKITPRO as an MSYS path; its installer mounts the install
# folder at /opt/devkitpro.
$env:DEVKITPRO = '/opt/devkitpro'
$env:PATH = "$Msys;" + (Join-Path $Dkp 'devkitA64\bin') + ';' + (Join-Path $Dkp 'tools\bin') + ';' + $env:PATH
$cmake = Join-Path $Msys 'cmake.exe'
# The compiler needs a folder for its temporary files under a name that MSYS2 passes on.
$env:TMP = $env:TEMP = $env:TMPDIR = [IO.Path]::GetTempPath().TrimEnd('\')

if ($Clean -and (Test-Path $Build)) {
    Remove-Item -Recurse -Force $Build
}
Push-Location $Root
try {
    if (-not (Test-Path (Join-Path $Build 'build.ninja'))) {
        & $cmake -S port/switch -B build/switch -G Ninja '-DCMAKE_BUILD_TYPE=Release' '-DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake'
        if ($LASTEXITCODE -ne 0) { Stop-Build 'CMake configuration failed.' }
    }
    if ($Jobs -le 0) { $Jobs = [Environment]::ProcessorCount }
    & $cmake --build build/switch -j $Jobs
    if ($LASTEXITCODE -ne 0) { Stop-Build 'Build failed.' }

    # The installer for the first time, with that .nro inside (port\switch\installer).
    if (-not (Test-Path (Join-Path $Installer 'build.ninja'))) {
        & $cmake -S port/switch/installer -B build/installer -G Ninja '-DCMAKE_BUILD_TYPE=Release' '-DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake'
        if ($LASTEXITCODE -ne 0) { Stop-Build 'CMake configuration of the installer failed.' }
    }
    & $cmake --build build/installer -j $Jobs
    if ($LASTEXITCODE -ne 0) { Stop-Build 'Build of the installer failed.' }
} finally {
    Pop-Location
}

New-Item -ItemType Directory -Force -Path $Dist -ErrorAction Stop | Out-Null
Copy-Item (Join-Path $Build 'BeetleAdventureRacing.nro') $Dist -Force -ErrorAction Stop
Copy-Item (Join-Path $Installer 'AdventureRunNX-Installer.nro') (Split-Path $Dist) -Force -ErrorAction Stop
Write-Host ''
Write-Host "Built $Dist\BeetleAdventureRacing.nro" -ForegroundColor Green
Write-Host "and $(Split-Path $Dist)\AdventureRunNX-Installer.nro, which sets everything up on the console." -ForegroundColor Green
Write-Host 'By hand: copy the adventurerunnx folder to sdmc:/switch/ and add your USA ROM (.z64/.n64/.v64) to it.'
