param(
    [string]$Board = "pico2",
    [ValidateSet("auto", "rp2040", "rp2350-arm-s", "rp2350-riscv")]
    [string]$Uf2Family = "auto",
    [switch]$DebugMarker,
    [switch]$Read5Cyc,
    [switch]$NoVsEnv
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root "build/$Board"
$sdkRoot = "G:/agent_test_project/rpi_pico/pico-sdk"
$uf2Tool = "G:/agent_test_project/rpi_pico/tools/bin2uf2.py"
$target = "rp2350_swd_bench"

function Find-VsDevCmd {
    $candidates = @(
        "C:/Program Files (x86)/Microsoft Visual Studio/2019/BuildTools/Common7/Tools/VsDevCmd.bat",
        "C:/Program Files (x86)/Microsoft Visual Studio/2019/Community/Common7/Tools/VsDevCmd.bat",
        "C:/Program Files/Microsoft Visual Studio/2022/BuildTools/Common7/Tools/VsDevCmd.bat",
        "C:/Program Files/Microsoft Visual Studio/2022/Community/Common7/Tools/VsDevCmd.bat"
    )

    foreach ($candidate in $candidates) {
        if (Test-Path $candidate) {
            return $candidate
        }
    }

    return $null
}

function Invoke-Checked {
    param([string[]]$CommandLine)
    & $CommandLine[0] @($CommandLine[1..($CommandLine.Length - 1)])
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code $LASTEXITCODE`: $($CommandLine -join ' ')"
    }
}

if (-not $NoVsEnv -and -not $env:VSCMD_VER) {
    $vsDevCmd = Find-VsDevCmd
    if ($vsDevCmd) {
        $script = $PSCommandPath
        $argsLine = @(
            "-NoProfile",
            "-ExecutionPolicy", "Bypass",
            "-File", "`"$script`"",
            "-Board", "`"$Board`"",
            "-Uf2Family", "`"$Uf2Family`"",
            $(if ($DebugMarker) { "-DebugMarker" } else { "" }),
            $(if ($Read5Cyc) { "-Read5Cyc" } else { "" }),
            "-NoVsEnv"
        ) | Where-Object { $_ }
        $argsLine = $argsLine -join " "

        & cmd.exe /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 && powershell $argsLine"
        if ($LASTEXITCODE -ne 0) {
            throw "VS developer build environment command failed with exit code $LASTEXITCODE"
        }
        exit 0
    }
}

if ($Uf2Family -eq "auto") {
    if ($Board -like "*pico2*" -or $Board -like "*rp2350*") {
        $Uf2Family = "rp2350-arm-s"
    } else {
        $Uf2Family = "rp2040"
    }
}

$debugMarkerValue = if ($DebugMarker) { "ON" } else { "OFF" }
$read5CycValue = if ($Read5Cyc) { "ON" } else { "OFF" }
Invoke-Checked @("cmake", "-S", $root, "-B", $buildDir, "-G", "Ninja", "-DPICO_SDK_PATH=$sdkRoot", "-DPICO_BOARD=$Board", "-DPICO_NO_PICOTOOL=1", "-DSWD_DEBUG_MARKER=$debugMarkerValue", "-DSWD_READ_TXN_5CYC=$read5CycValue")
Invoke-Checked @("cmake", "--build", $buildDir)
Invoke-Checked @("python", $uf2Tool, "--family", $Uf2Family, "$buildDir/$target.bin", "$buildDir/$target.uf2")

Write-Host ""
Write-Host "Build complete:"
Write-Host "  $buildDir/$target.uf2"
Write-Host "Board: $Board"
Write-Host "UF2 family: $Uf2Family"
