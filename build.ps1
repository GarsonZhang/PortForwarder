$ErrorActionPreference = "Stop"

$root = $PSScriptRoot
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found. Visual Studio C++ tools are required."
}

$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw "Visual Studio with C++ tools was not found."
}
$vsPath = @($vsPath)[0]

$cmake = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $cmake)) {
    $cmake = (Get-Command cmake -ErrorAction Stop).Source
}

$build = Join-Path $root "build"
& $cmake -S $root -B $build -G "Visual Studio 18 2026" -A x64
if ($LASTEXITCODE -ne 0) {
    & $cmake -S $root -B $build -G "Visual Studio 17 2022" -A x64
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
}

& $cmake --build $build --config Release
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

Write-Host ""
Write-Host "Build succeeded: $(Join-Path $root 'bin\PortForwarder.exe')"
