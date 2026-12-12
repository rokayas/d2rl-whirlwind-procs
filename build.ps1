# Builds d2rl-whirlwind-procs.dll from src\ with a MinGW-w64 GCC (w64devkit: https://github.com/skeeto/w64devkit,
# unpack it anywhere and give its bin folder).
#
#   build.ps1 -Compiler "<...>\w64devkit\bin"
#
# The result is build\d2rl-whirlwind-procs.dll. The same sources and compiler give the same file, byte for byte.
param([Parameter(Mandatory = $true)][string]$Compiler)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$gxx = Join-Path $Compiler 'g++.exe'; $windres = Join-Path $Compiler 'windres.exe'
foreach ($tool in $gxx, $windres) { if (-not (Test-Path -LiteralPath $tool)) { Write-Host "Not found: $tool" -ForegroundColor Yellow; exit 1 } }
$env:PATH = "$Compiler;$env:PATH"
$build = Join-Path $here 'build'
New-Item -ItemType Directory -Force -Path $build | Out-Null
# Every path given to the tools is relative to this folder: windres does not cope with a space in an include path,
# and no path of this PC gets into the DLL.
$sdk = 'sdk/include'
Push-Location $here
try {
  & $windres -I $sdk 'src/whirlwind-procs.rc' -O coff -o 'build/whirlwind-procs.res.o'
  if ($LASTEXITCODE) { throw "windres failed ($LASTEXITCODE)" }
  & $gxx -std=c++20 -O2 -Wall -Wextra -Wno-cast-function-type -Wno-missing-field-initializers -DWIN32_LEAN_AND_MEAN -DNOMINMAX `
    -ffunction-sections -fdata-sections -I $sdk `
    -shared -static -static-libgcc -static-libstdc++ '-Wl,--gc-sections' '-Wl,--exclude-all-symbols' '-Wl,--no-insert-timestamp' `
    -o 'build/d2rl-whirlwind-procs.dll' 'src/whirlwind-procs.cpp' 'build/whirlwind-procs.res.o'
  if ($LASTEXITCODE) { throw "g++ failed ($LASTEXITCODE)" }
} finally { Pop-Location }
$dll = Get-Item -LiteralPath (Join-Path $build 'd2rl-whirlwind-procs.dll')
Write-Host ("Built {0} ({1:N0} bytes), SHA-256 {2}" -f $dll.FullName, $dll.Length, (Get-FileHash -LiteralPath $dll.FullName -Algorithm SHA256).Hash)
