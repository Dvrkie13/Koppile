# Builds the Koppile runtime on Windows into build\ (git-ignored).
#   .\tools\build.ps1                      # Release, fetches SDL3 on first configure
#   .\tools\build.ps1 -Config Debug
#   .\tools\build.ps1 -Sdl3Source D:\path\to\SDL   # use a local SDL3 checkout, no download
param(
    [string]$Config = "Release",
    [string]$Sdl3Source = ""
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$build = Join-Path $repo "build"

# Load the MSVC x64 environment if cl.exe isn't already on PATH.
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "Visual Studio (or its Build Tools) with the C++ workload is required." }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw "No Visual Studio install with the C++ x64 tools was found." }
    $devcmd = Join-Path $vs "Common7\Tools\VsDevCmd.bat"
    # VsDevCmd's harmless stderr notes would stop this script, so they go to nul.
    cmd /c "`"$devcmd`" -arch=amd64 -host_arch=amd64 -no_logo 2>nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
    }
}

$cmakeArgs = @("-S", $repo, "-B", $build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=$Config")
if ($Sdl3Source) { $cmakeArgs += "-DKOPPILE_SDL3_SOURCE=$Sdl3Source" }
cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }
cmake --build $build
if ($LASTEXITCODE -ne 0) { throw "Build failed." }
Write-Host "Built: $(Join-Path $build 'bin\Koppile.exe')"
