param(
    [switch]$Clean,
    [switch]$StopRunning,
    [string]$ClangBin = '',
    [string]$MingwSysroot = '',
    [string]$Windres = '',
    [string]$WindresCpp = ''
)
# SbulkLens official build script: Clang + Full LTO (-O3 -flto -fuse-ld=lld), C++20, MinGW-w64 sysroot.
# By default Clang uses its own sysroot. Pass -MingwSysroot (or set env SBULKLENS_MINGW_SYSROOT) when
# Clang and the MinGW headers/libraries live in separate prefixes and must be paired explicitly.
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot

if (-not $ClangBin) { $ClangBin = $env:SBULKLENS_CLANGXX }
if (-not $MingwSysroot) { $MingwSysroot = $env:SBULKLENS_MINGW_SYSROOT }
if (-not $Windres) { $Windres = $env:SBULKLENS_WINDRES }
if (-not $WindresCpp) { $WindresCpp = $env:SBULKLENS_WINDRES_CPP }

# ------------------------- locate Clang + LLD -------------------------
$clangxx = ''
if ($ClangBin) {
    if (Test-Path $ClangBin -PathType Container) { $clangxx = Join-Path $ClangBin 'clang++.exe' }
    else { $clangxx = $ClangBin }
} else {
    $cmd = Get-Command clang++.exe -ErrorAction SilentlyContinue
    if ($cmd) { $clangxx = $cmd.Source }
    else {
        foreach ($p in @('C:\Program Files\LLVM\bin\clang++.exe', 'C:\msys64\ucrt64\bin\clang++.exe', 'C:\msys64\mingw64\bin\clang++.exe')) {
            if (Test-Path $p) { $clangxx = $p; break }
        }
    }
}
if (-not $clangxx -or -not (Test-Path $clangxx)) {
    Write-Host 'ERROR: clang++.exe not found. Install LLVM/Clang (MSYS2 mingw-w64-clang or official LLVM) or pass -ClangBin.'
    exit 1
}
$clangxx = (Resolve-Path $clangxx).Path
$clangDir = Split-Path -Parent $clangxx
$env:Path = "$clangDir;$env:Path"
$ldLld = Join-Path $clangDir 'ld.lld.exe'
if (-not (Test-Path $ldLld)) { $ldLld = (Get-Command ld.lld.exe -ErrorAction SilentlyContinue).Source }
if (-not $ldLld) { Write-Host "ERROR: ld.lld.exe (LLD linker) not found next to clang++ or on PATH. Clang LTO requires LLD."; exit 1 }

# ------------------------- locate windres + preprocessor -------------------------
if (-not $Windres -and $MingwSysroot -and (Test-Path (Join-Path $MingwSysroot 'bin\windres.exe'))) {
    $Windres = Join-Path $MingwSysroot 'bin\windres.exe'
}
if (-not $Windres) { $wrCmd = Get-Command windres.exe -ErrorAction SilentlyContinue; if ($wrCmd) { $Windres = $wrCmd.Source } }
if (-not $Windres) { Write-Host 'ERROR: windres.exe not found (from MinGW-w64). Pass -Windres or add it to PATH.'; exit 1 }
if (-not $WindresCpp) {
    if ($MingwSysroot -and (Test-Path (Join-Path $MingwSysroot 'bin\gcc.exe'))) { $WindresCpp = Join-Path $MingwSysroot 'bin\gcc.exe' }
    else { $WindresCpp = 'gcc' }
}
$wrBinDir = Split-Path -Parent $Windres
if ($wrBinDir -and $wrBinDir -ne '.') { $env:Path = "$wrBinDir;$env:Path" }

$versionFull = (& $clangxx --version 2>$null | Select-Object -First 1)
Write-Host "Toolchain: $versionFull"
Write-Host "Linker: ld.lld (Full LTO, -O3 -flto)"
Write-Host "Language standard: C++20"
if ($MingwSysroot) { Write-Host "Explicit MinGW sysroot: $MingwSysroot" }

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
$common = @('-std=c++20', '-O3', '-flto') + $defs
$guiLibs = @('-lgdiplus','-lgdi32','-lcomctl32','-lole32','-loleaut32','-luuid','-lshell32','-lshlwapi','-luxtheme','-lcomdlg32','-ladvapi32','-lmsimg32')
$testLibs = @('-lgdiplus', '-lgdi32', '-lole32', '-luuid', '-ladvapi32')

$linkStart = @()
$linkTail = @()
if ($MingwSysroot) {
    # Pair an external Clang with an explicit MinGW sysroot deterministically (static C++ runtime).
    $tripletDir = Join-Path $MingwSysroot 'lib\gcc\x86_64-w64-mingw32'
    $gccVer = (Get-ChildItem $tripletDir -Directory | Where-Object { $_.Name -match '^\d+(\.\d+)*$' } | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).Name
    if (-not $gccVer) { Write-Host "ERROR: GCC runtime headers/libs not found under $tripletDir"; exit 1 }
    $gccLib = Join-Path $MingwSysroot "lib\gcc\x86_64-w64-mingw32\$gccVer"
    $resInc = Join-Path ((& $clangxx -print-resource-dir 2>$null | Select-Object -First 1).Trim()) 'include'
    $winInc = Join-Path $MingwSysroot 'x86_64-w64-mingw32\include'
    $mingwLib = Join-Path $MingwSysroot 'x86_64-w64-mingw32\lib'
    $mingwRootLib = Join-Path $MingwSysroot 'lib'
    foreach ($inc in @($resInc, (Join-Path $gccLib 'include\c++'), (Join-Path $gccLib 'include\c++\x86_64-w64-mingw32'), (Join-Path $gccLib 'include\c++\backward'), $winInc)) {
        if (Test-Path $inc) { $common += @('-isystem', $inc) }
    }
    $common = @('-nostdinc', '-nostdinc++') + $common
    $linkStart = @('-fuse-ld=lld', '-nostdlib', (Join-Path $mingwLib 'crt2u.o'), (Join-Path $gccLib 'crtbegin.o'))
    $linkTestStart = @('-fuse-ld=lld', '-nostdlib', (Join-Path $mingwLib 'crt2.o'), (Join-Path $gccLib 'crtbegin.o'))
    $linkTail = @('-Wl,--start-group') +
        @((Join-Path $gccLib 'libstdc++.a'), (Join-Path $gccLib 'libgcc.a'), (Join-Path $gccLib 'libgcc_eh.a')) +
        @('-lmingw32', '-lmoldname', '-lmingwex', '-lmsvcrt', '-lkernel32', '-luser32') +
        $guiLibs +
        @('-Wl,--end-group', "-L$gccLib", "-L$mingwLib", "-L$mingwRootLib", (Join-Path $gccLib 'crtend.o'))
    $linkTestTail = @('-Wl,--start-group') + $testLibs +
        @((Join-Path $gccLib 'libstdc++.a'), (Join-Path $gccLib 'libgcc.a'), (Join-Path $gccLib 'libgcc_eh.a')) +
        @('-lmingw32', '-lmoldname', '-lmingwex', '-lmsvcrt', '-lkernel32', '-luser32', '-Wl,--end-group', "-L$gccLib", "-L$mingwLib", "-L$mingwRootLib", (Join-Path $gccLib 'crtend.o'))
}

function Compile-One([string]$src, [string]$obj, [string]$log) {
    & $clangxx @common -c $src -o $obj 2>&1 | Out-File -LiteralPath $log -Encoding utf8
    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAILED: $src"
        Select-String -LiteralPath $log -Pattern 'error:' | Select-Object -First 12 | ForEach-Object { Write-Host $_.Line }
        return $false
    }
    return $true
}

$coreFiles = @('util','model','scanner','filter','treemap','render','snapshot','export')
$uiFiles = @('toolbar','treemap_window','filter_dialog','main_window','main_window_ui','main')
$allSources = $coreFiles + $uiFiles

Write-Host 'Compiling application (Clang -O3 -flto)...'
foreach ($f in $allSources) {
    $src = Join-Path $root "src\$f.cpp"
    $obj = Join-Path $objUi "$f.o"
    if (-not (Compile-One $src $obj (Join-Path $objUi "$f.cpp.log"))) { exit 1 }
}

Write-Host 'Compiling resources...'
$resOut = Join-Path $objUi 'app.res'
Push-Location (Join-Path $root 'resources')
& $Windres "--preprocessor=$WindresCpp" --preprocessor-arg=-x --preprocessor-arg=c++ --preprocessor-arg=-E --preprocessor-arg=-DRC_INVOKED -i sbulklens.rc -O coff -o $resOut 2>&1 | Out-File -LiteralPath (Join-Path $objUi 'windres.log') -Encoding utf8
$resCode = $LASTEXITCODE
if ($resCode -ne 0) {
    & $Windres -i sbulklens.rc -O coff -o $resOut 2>&1 | Out-File -LiteralPath (Join-Path $objUi 'windres.log') -Encoding utf8
    $resCode = $LASTEXITCODE
}
Pop-Location
if ($resCode -ne 0) { Write-Host 'FAILED: resource compilation'; Get-Content -LiteralPath (Join-Path $objUi 'windres.log') -ErrorAction SilentlyContinue | Select-Object -Last 8; exit 1 }

Write-Host 'Linking SbulkLens.exe with ld.lld (Full LTO)...'
$objs = @()
foreach ($f in $allSources) { $objs += (Join-Path $objUi "$f.o") }
if ($MingwSysroot) {
    & $clangxx -O3 -flto -municode -mwindows @linkStart -o $exeOut @objs $resOut @linkTail 2>&1 | Out-File -LiteralPath (Join-Path $objUi 'link.log') -Encoding utf8
} else {
    & $clangxx @common -fuse-ld=lld -municode -mwindows -static-libgcc -static-libstdc++ -o $exeOut @objs $resOut @guiLibs 2>&1 | Out-File -LiteralPath (Join-Path $objUi 'link.log') -Encoding utf8
}
if ($LASTEXITCODE -ne 0) { Write-Host 'FAILED: linking SbulkLens.exe'; Get-Content -LiteralPath (Join-Path $objUi 'link.log') -Encoding UTF8 | Select-Object -Last 20; exit 1 }

# Best-effort Medium integrity label (may fail inside a restricted sandbox; normal Explorer runs are unaffected).
$icacls = Get-Command icacls.exe -ErrorAction SilentlyContinue
if ($icacls) {
    & $icacls.Source $dist /setintegritylevel '(OI)(CI)Medium' 2>&1 | Out-Null
    $dirLabelOk = ($LASTEXITCODE -eq 0)
    & $icacls.Source $exeOut /setintegritylevel Medium 2>&1 | Out-Null
    if ($LASTEXITCODE -eq 0 -and $dirLabelOk) { Write-Host 'Integrity label: Medium (Shell/Explorer opening and drag enabled)' }
    else { Write-Host 'NOTE: skipped Medium integrity label in sandbox; double-clicking from Explorer runs normally.' }
}
Remove-Item -LiteralPath $exeOut -Stream Zone.Identifier -ErrorAction SilentlyContinue

# Keep the tracked prebuilt executable at repository root in sync with the official Clang-LTO build.
Copy-Item -LiteralPath $exeOut -Destination (Join-Path $root 'SbulkLens.exe') -Force

Write-Host 'Compiling core tests (Clang -O3 -flto)...'
$testObjs = @()
foreach ($f in $coreFiles + @('tests')) {
    if ($f -eq 'tests') {
        $src = Join-Path $root 'tests\test_core.cpp'
        $obj = Join-Path $objTest 'test_core.o'
    } else {
        $src = Join-Path $root "src\$f.cpp"
        $obj = Join-Path $objTest "$f.o"
    }
    $log = Join-Path $objTest "$($f)_test.cpp.log"
    if (-not (Compile-One $src $obj $log)) { exit 1 }
    $testObjs += $obj
}
if ($MingwSysroot) {
    & $clangxx -O3 -flto @linkTestStart -o $testsOut @testObjs @linkTestTail 2>&1 | Out-File -LiteralPath (Join-Path $objTest 'link.log') -Encoding utf8
} else {
    & $clangxx @common -fuse-ld=lld -static-libgcc -static-libstdc++ -o $testsOut @testObjs @testLibs 2>&1 | Out-File -LiteralPath (Join-Path $objTest 'link.log') -Encoding utf8
}
if ($LASTEXITCODE -ne 0) { Write-Host 'FAILED: linking tests'; Get-Content -LiteralPath (Join-Path $objTest 'link.log') -Encoding UTF8 | Select-Object -Last 20; exit 1 }

Write-Host ''
Write-Host "BUILD OK (Clang + LTO)"
Write-Host "  $exeOut ($((Get-Item $exeOut).Length) bytes)"
Write-Host "  $testsOut"
Write-Host "  同步已更新根目录预编译 SbulkLens.exe"
Write-Host "Run tests with: powershell -ExecutionPolicy Bypass -File `"$PSScriptRoot\test_core.ps1`""
