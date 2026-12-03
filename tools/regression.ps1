param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [switch]$Sanitize,
    [string]$MSBuild = ""
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not $MSBuild) {
    $known = @(
        "D:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe"
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($known) { $MSBuild = $known }
    else { $MSBuild = "MSBuild.exe" }
}

# Debug is the interesting run: the checked STL asserts on bad iterators, /RTC1 catches
# uninitialised locals, and -Sanitize adds AddressSanitizer for the rest.
if ($Sanitize -and $Configuration -ne "Debug") {
    Write-Output "-Sanitize needs -Configuration Debug"
    exit 2
}

$buildArgs = @((Join-Path $here "..\tests\regression.vcxproj"),
    "/p:Configuration=$Configuration", "/p:Platform=x64", "/v:minimal", "/nologo")
if ($Sanitize) { $buildArgs += @("/p:EnableASAN=true", "/p:LinkIncremental=false") }

Write-Output "building $Configuration with $MSBuild$(if ($Sanitize) { ' (AddressSanitizer)' })"
& $MSBuild @buildArgs
if ($LASTEXITCODE -ne 0) {
    Write-Output "build failed"
    exit $LASTEXITCODE
}

$exe = if ($Configuration -eq "Debug") {
    Join-Path $here "..\bin\tests\Debug\regression.exe"
} else {
    Join-Path $here "..\bin\tests\regression.exe"
}
if (-not (Test-Path $exe)) {
    Write-Output "no $exe"
    exit 1
}

$savedPath = $env:PATH
if ($Sanitize) {
    # the ASan runtime is a DLL beside the toolset, not next to the test binary
    $vs = (Get-Item $MSBuild).Directory.Parent.Parent.Parent.FullName
    $asan = Get-ChildItem -Path (Join-Path $vs "VC\Tools\MSVC") -Filter "clang_rt.asan_dynamic-x86_64.dll" -Recurse -ErrorAction SilentlyContinue |
        Sort-Object FullName | Select-Object -Last 1
    if ($asan) { $env:PATH = $asan.Directory.FullName + ";" + $env:PATH }
    else { Write-Output "warning: no ASan runtime next to the toolset; the test may not start" }
    $env:ASAN_OPTIONS = "halt_on_error=1"
}

Push-Location $here
try {
    & $exe
    $code = $LASTEXITCODE
} finally {
    Pop-Location
    $env:PATH = $savedPath
}
if ($code -ne 0 -and $Sanitize) { Write-Output "a sanitizer report counts as a failure" }
exit $code
