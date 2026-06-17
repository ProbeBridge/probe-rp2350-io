param(
    [string]$Board = "pico2",
    [ValidateSet("auto", "rp2040", "rp2350-arm-s", "rp2350-riscv")]
    [string]$Uf2Family = "auto",
    [switch]$SkipBuild,
    [switch]$SkipBoot,
    [switch]$DebugMarker,
    [switch]$Read5Cyc,
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$script = Join-Path $root "scripts/build_flash.py"
$argsList = @($script, "rp2350", "--board", $Board, "--uf2-family", $Uf2Family)

if ($SkipBuild) {
    $argsList += "--skip-build"
}
if ($SkipBoot) {
    $argsList += "--skip-boot"
}
if ($DebugMarker) {
    $argsList += "--debug-marker"
}
if ($Read5Cyc) {
    $argsList += "--read5cyc"
}
if ($DryRun) {
    $argsList += "--dry-run"
}

& python @argsList
if ($LASTEXITCODE -ne 0) {
    throw "build_flash.py failed with exit code $LASTEXITCODE"
}
