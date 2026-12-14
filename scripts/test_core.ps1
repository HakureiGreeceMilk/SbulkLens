$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'build\sbulklens_tests.exe'
if (-not (Test-Path $exe)) {
    Write-Host "Tests executable not found: $exe"
    Write-Host 'Run scripts\build.ps1 first.'
    exit 1
}
$scratch = Join-Path $root 'tests\tmp'
New-Item -ItemType Directory -Force -Path $scratch | Out-Null
& $exe $scratch
$code = $LASTEXITCODE
Write-Host "sbulklens_tests exit code: $code"
exit $code
