# Builds nfsrl.asi (32-bit) and runs the offline tests.
# Usage (from anywhere):  powershell -ExecutionPolicy Bypass -File plugin\build.ps1 [-Install]
#   -Install  also copies build\nfsrl.asi to ..\game\scripts\ after all tests pass.
# Needs the i686 MinGW toolchain (g++, cmake, ninja) in C:\mw\x32\mingw32\bin.
param([switch]$Install)
$ErrorActionPreference = 'Stop'
$env:PATH = "C:\mw\x32\mingw32\bin;$env:PATH"
$src = $PSScriptRoot
$bld = Join-Path $src 'build'

cmake -S $src -B $bld -G Ninja -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed' }
cmake --build $bld
if ($LASTEXITCODE -ne 0) { throw 'build failed' }
ctest --test-dir $bld --output-on-failure
if ($LASTEXITCODE -ne 0) { throw 'tests failed' }

if ($Install) {
    $dst = Join-Path $src '..\game\scripts'
    Copy-Item (Join-Path $bld 'nfsrl.asi') $dst -Force
    Write-Host "installed nfsrl.asi -> $dst"
}
