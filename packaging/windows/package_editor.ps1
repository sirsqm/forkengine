param(
    [Parameter(Mandatory=$true)][string]$Build,
    [Parameter(Mandatory=$true)][string]$Output,
    [Parameter(Mandatory=$true)][string]$MakeNsis,
    [string]$Config = "Release"
)
$ErrorActionPreference = "Stop"
$buildPath = (Resolve-Path -LiteralPath $Build).Path
$null = New-Item -ItemType Directory -Force -Path $Output
$outPath = (Resolve-Path -LiteralPath $Output).Path
$versionLine = Get-Content -LiteralPath (Join-Path $buildPath "CMakeCache.txt") |
    Where-Object { $_ -match '^CMAKE_PROJECT_VERSION:STATIC=' } | Select-Object -First 1
if ($versionLine -notmatch '=([0-9.]+)$') { throw "Cannot determine engine version" }
$version = $Matches[1]
$stage = Join-Path $buildPath ("editor-package-" + [guid]::NewGuid().ToString("N"))
& cmake --install $buildPath --config $Config --prefix $stage
if ($LASTEXITCODE -ne 0) { throw "Install failed" }
$bin = Join-Path $stage "bin"
# CMake's Windows MSVC install bundles its redistributable DLLs. MinGW
# builds also need the compiler runtime beside the executables.
$compilerLine = Get-Content -LiteralPath (Join-Path $buildPath "CMakeCache.txt") |
    Where-Object { $_ -match '^CMAKE_CXX_COMPILER:FILEPATH=' } | Select-Object -First 1
if ($compilerLine -match '^CMAKE_CXX_COMPILER:FILEPATH=(.+)$' -and $compilerLine -match 'mingw') {
    $compilerBin = Split-Path -Parent ($compilerLine -replace '^CMAKE_CXX_COMPILER:FILEPATH=', '')
    foreach ($dll in @("libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll")) {
        $path = Join-Path $compilerBin $dll
        if (!(Test-Path -LiteralPath $path)) { throw "Missing MinGW runtime $dll" }
        Copy-Item -LiteralPath $path -Destination $bin
    }
}

foreach ($name in @("fork_editor_shell.exe", "fork_export.exe", "fork_player.exe", "templates")) {
    if (!(Test-Path -LiteralPath (Join-Path $bin $name))) { throw "Missing $name in installed payload" }
}
& (Join-Path $bin "fork_editor_shell.exe") --help
if ($LASTEXITCODE -ne 0) { throw "Installed editor smoke test failed" }
& (Join-Path $bin "fork_export.exe") --help
if ($LASTEXITCODE -ne 0) { throw "Installed exporter smoke test failed" }
$installer = Join-Path $outPath "fork-engine-$version-windows-x86_64-editor-setup.exe"
& $MakeNsis "/DFE_STAGE=$bin" "/DFE_OUTPUT=$installer" "/DFE_VERSION=$version" (Join-Path $PSScriptRoot "editor.nsi")
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $installer)) { throw "Installer compilation failed" }
Write-Output "Created $installer"
