#Requires -Version 7.2
# Build the 0.5.0 SDK, validate, install and relocate.
# Long, whole-planet measurements are separate (runtime-bench.ps1).
[CmdletBinding()]
param(
    [string]$Build='out/runtime',
    [string]$OutputDir='',
    [ValidateRange(1,64)][int]$Jobs=6,
    [switch]$Window,
    [switch]$WithDebug,
    [switch]$RuleChange
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Resolve-Path -LiteralPath "$PSScriptRoot/..").Path
if (!$OutputDir) {$OutputDir=Join-Path ([IO.Path]::GetTempPath()) ('meridian-runtime-'+[guid]::NewGuid())}
$work=[IO.Path]::GetFullPath($OutputDir)
if ((Test-Path -LiteralPath $work) -or $work.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Choose a fresh directory outside the engine'
}
$null=New-Item -ItemType Directory -Path $work
Push-Location $root
try {
    $buildPath=[IO.Path]::GetFullPath($Build,$root)
    cmake -S . -B $buildPath -G 'Visual Studio 17 2022' -A x64 -DBUILD_TESTING=ON -DMERIDIAN_BUILD_LABS=ON -DMERIDIAN_STRICT=ON |
        Tee-Object -FilePath "$work/configure.txt"
    if ($LASTEXITCODE) {throw 'CMake configuration failed'}
    cmake --build $buildPath --config Release --parallel $Jobs 2>&1 |
        Tee-Object -FilePath "$work/build.txt" | Select-Object -Last 12
    if ($LASTEXITCODE) {throw "Strict build failed, inspect $work/build.txt"}
    if ($WithDebug) {
        cmake --build $buildPath --config Debug --parallel $Jobs --target meridian_core meridian_planet meridian_pixels meridian_d3d11 2>&1 |
            Tee-Object -FilePath "$work/debug-libs.txt" | Select-Object -Last 6
        if ($LASTEXITCODE) {throw 'Debug SDK build failed'}
    }
    ctest --test-dir $buildPath -C Release --output-on-failure --no-tests=error -j 4 |
        Tee-Object -FilePath "$work/tests.txt" | Select-Object -Last 10
    if ($LASTEXITCODE) {throw "CTest failed, inspect $work/tests.txt"}
    node --test tools/check-results.test.cjs tools/check-ss.test.cjs tools/check-runtime.test.cjs tools/test-temporal.cjs 2>&1 |
        Tee-Object -FilePath "$work/node.txt" | Select-Object -Last 10
    if ($LASTEXITCODE) {throw "Node tests failed, inspect $work/node.txt"}
    node tools/check-ss.cjs docs/benchmarks/SS/raw --json > "$work/history.json"
    if ($LASTEXITCODE) {throw 'Historical SS records failed'}
    if (Test-Path docs/benchmarks/Runtime/raw) {
        node tools/check-ss.cjs docs/benchmarks/Runtime/raw --json > "$work/runtime.json"
        if ($LASTEXITCODE) {throw 'Runtime records failed'}
    }
    & ./tools/check-runtime.ps1 -Build $buildPath -OutputDir "$work/acceptance" -Diagnostics -Window:$Window -RuleChange:$RuleChange -WithDebug:$WithDebug |
        Tee-Object -FilePath "$work/acceptance.txt"
    if (!$? -or $LASTEXITCODE) {throw 'External build validation failed'}
    "sdk=$work/acceptance/relocated sdk"
    "bin=$work/acceptance/relocated/Release"
    "evidence=$work/acceptance/relocated/evidence"
    "result=PASS"
} finally {Pop-Location}
