param(
    [switch]$Clean,
    [switch]$StopRunning
)
# SbulkLens build script for Windows + MinGW-w64 g++.
# Works with both old GCC (C++11 fallback) and modern GCC (C++20 mode).
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$toolBin = $null

# Prefer the Dev-Cpp / MinGW toolchain bundled with this workspace if g++ is not on PATH.
$gppCmd = Get-Command g++.exe -ErrorAction SilentlyContinue
if ($gppCmd) { $toolBin = Split-Path -Parent $gppCmd.Source }
elseif (Test-Path 'E:\Program Files (x86)\Dev-Cpp\MinGW64\bin\g++.exe') { $toolBin = 'E:\Program Files (x86)\Dev-Cpp\MinGW64\bin' }
if (-not $toolBin) { Write-Host 'ERROR: g++ not found. Install MinGW-w64 or pass a toolchain on PATH.'; exit 1 }
$env:Path = "$toolBin;$env:Path"
$gpp = Join-Path $toolBin 'g++.exe'
$windres = Join-Path $toolBin 'windres.exe'
if (-not (Test-Path $windres)) { $windres = (Get-Command windres.exe -ErrorAction SilentlyContinue).Source }
if (-not (Test-Path $windres)) { Write-Host 'ERROR: windres.exe not found.'; exit 1 }

$version = (& $gpp -dumpversion 2>$null | Select-Object -First 1)
$major = 0
if ($version -match '^(\d+)') { $major = [int]$Matches[1] }
$std = if ($major -ge 10) { 'c++20' } else { 'c++11' }
$versionFull = (& $gpp --version 2>$null | Select-Object -First 1)
Write-Host "Toolchain: $versionFull"
Write-Host "Language standard: $std"

$build = Join-Path $root 'build'
$objUi = Join-Path $build 'objui'
$objTest = Join-Path $build 'testobj'
$dist = Join-Path $root 'dist'
$exeOut = Join-Path $dist 'SbulkLens.exe'
$testsOut = Join-Path $build 'sbulklens_tests.exe'

if ($Clean) {
    foreach ($d in @($objUi, $objTest)) { if (Test-Path $d) { Remove-Item -Recurse -Force $d } }
    if (Test-Path $exeOut) { Remove-Item -Force $exeOut }
    if (Test-Path $testsOut) { Remove-Item -Force $testsOut }
}
New-Item -ItemType Directory -Force -Path $objUi, $objTest, $dist | Out-Null

$running = Get-Process -Name SbulkLens -ErrorAction SilentlyContinue
if ($running) {
    if ($StopRunning) { $running | Stop-Process -Force; Start-Sleep -Milliseconds 300 }
    else { Write-Host 'ERROR: SbulkLens.exe is running. Close it or pass -StopRunning.'; exit 1 }
}

$defs = @('-DUNICODE', '-D_UNICODE', '-DWINVER=0x0601', '-D_WIN32_WINNT=0x0601', '-DNDEBUG')
$common = @("-std=$std", '-O2') + $defs

function Compile-One([string]$src, [string]$obj, [string]$log) {
    & $gpp @common -c $src -o $obj 2>&1 | Out-File -LiteralPath $log -Encoding utf8
    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAILED: $src"
        Select-String -LiteralPath $log -Pattern 'error:' | Select-Object -First 12 | ForEach-Object { $_.Line }
        return $false
    }
    return $true
}

$coreFiles = @('util','model','scanner','filter','treemap','render','snapshot','export')
$uiFiles = @('toolbar','treemap_window','filter_dialog','main_window','main_window_ui','main')
$allSources = $coreFiles + $uiFiles

Write-Host 'Compiling application...'
$ok = $true
foreach ($f in $allSources) {
    $src = Join-Path $root "src\$f.cpp"
    $obj = Join-Path $objUi "$f.o"
    if (-not (Compile-One $src $obj (Join-Path $objUi "$f.cpp.log"))) { $ok = $false; break }
}
if (-not $ok) { exit 1 }

Write-Host 'Compiling resources...'
$resOut = Join-Path $objUi 'app.res'
Push-Location (Join-Path $root 'resources')
& $windres --preprocessor=gcc --preprocessor-arg=-x --preprocessor-arg=c++ --preprocessor-arg=-E --preprocessor-arg=-DRC_INVOKED -i sbulklens.rc -O coff -o $resOut 2>&1 | Out-File -LiteralPath (Join-Path $objUi 'windres.log') -Encoding utf8
$resCode = $LASTEXITCODE
if ($resCode -ne 0) {
    # Some newer windres versions handle the preprocessor themselves.
    & $windres -i sbulklens.rc -O coff -o $resOut 2>&1 | Out-File -LiteralPath (Join-Path $objUi 'windres.log') -Encoding utf8
    $resCode = $LASTEXITCODE
}
Pop-Location
if ($resCode -ne 0) { Write-Host 'FAILED: resource compilation'; Get-Content -LiteralPath (Join-Path $objUi 'windres.log') -ErrorAction SilentlyContinue | Select-Object -Last 8; exit 1 }

Write-Host 'Linking SbulkLens.exe...'
$objs = @()
foreach ($f in $allSources) { $objs += (Join-Path $objUi "$f.o") }
$libs = @('-lgdiplus','-lgdi32','-lcomctl32','-lole32','-loleaut32','-luuid','-lshell32','-lshlwapi','-luxtheme','-lcomdlg32','-ladvapi32','-lmsimg32')
& $gpp @common -municode -mwindows -static -static-libgcc -static-libstdc++ -o $exeOut @objs $resOut @libs 2>&1 | Out-File -LiteralPath (Join-Path $objUi 'link.log') -Encoding utf8
if ($LASTEXITCODE -ne 0) { Write-Host 'FAILED: linking SbulkLens.exe'; Get-Content -LiteralPath (Join-Path $objUi 'link.log') -Encoding UTF8 | Select-Object -First 16; exit 1 }

# A sandboxed workspace may carry a Low Mandatory Level label. Newly linked executables then
# inherit Low integrity, and Windows denies ShellExecute/Explorer activation (explorer.exe
# crashes with 0xC0000142 when started from a Low-integrity process). The release exe must
# be Medium integrity so right-click "打开/打开所在文件夹" works.
$icacls = Get-Command icacls.exe -ErrorAction SilentlyContinue
if ($icacls) {
    # 目录本身也必须是 Medium：源目录若继承 Low，拖文件到桌面时 Explorer 仍会弹“这些文件可能对你的计算机有害”。
    & $icacls.Source $dist /setintegritylevel '(OI)(CI)Medium' 2>&1 | Out-Null
    $dirLabelOk = ($LASTEXITCODE -eq 0)
    & $icacls.Source $exeOut /setintegritylevel Medium 2>&1 | Out-Null
    if ($LASTEXITCODE -eq 0 -and $dirLabelOk) { Write-Host 'Integrity label: Medium (Shell/Explorer opening and drag enabled)' }
    else { Write-Host 'WARNING: failed to set Medium integrity label; Shell/Explorer opening or dragging may be restricted' }
} else {
    Write-Host 'WARNING: icacls.exe not found; Shell/Explorer opening may be restricted if the workspace is Low integrity'
}

# 发布文件保持无下载区域标记；从网上下载的副本由程序首次运行后自行清除。
Remove-Item -LiteralPath $exeOut -Stream Zone.Identifier -ErrorAction SilentlyContinue

Write-Host 'Compiling core tests...'
$testObjs = @()
foreach ($f in $coreFiles + @('tests')) {
    if ($f -eq 'tests') {
        $src = Join-Path $root 'tests\test_core.cpp'
        $obj = Join-Path $objTest 'test_core.o'
        $log = Join-Path $objTest 'test_core.cpp.log'
    } else {
        $src = Join-Path $root "src\$f.cpp"
        $obj = Join-Path $objTest "$f.o"
        $log = Join-Path $objTest "$f.cpp.log"
    }
    if (-not (Compile-One $src $obj $log)) { exit 1 }
    $testObjs += $obj
}
& $gpp "-std=$std" -O2 -static -static-libgcc -static-libstdc++ -o $testsOut @testObjs -lgdiplus -lgdi32 -lole32 -luuid -ladvapi32 2>&1 | Out-File -LiteralPath (Join-Path $objTest 'link.log') -Encoding utf8
if ($LASTEXITCODE -ne 0) { Write-Host 'FAILED: linking tests'; Get-Content -LiteralPath (Join-Path $objTest 'link.log') -Encoding UTF8 | Select-Object -First 12; exit 1 }

Write-Host ''
Write-Host "BUILD OK"
Write-Host "  $exeOut ($((Get-Item $exeOut).Length) bytes)"
Write-Host "  $testsOut"
Write-Host "Run tests with: powershell -ExecutionPolicy Bypass -File `"$PSScriptRoot\test_core.ps1`""
