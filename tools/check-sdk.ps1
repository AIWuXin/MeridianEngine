#Requires -Version 7.2
# Consume an installed MSVC x64 SDK from a fresh copy of the public examples.
# All generated files go outside the installed SDK and the example source.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$SdkDirectory,
    [string]$OutputDir='',
    [ValidateSet('Release','Debug')][string[]]$Configuration=@('Release','Debug'),
    [ValidateRange(1,64)][int]$Jobs=4
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=(Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$sdk=(Resolve-Path -LiteralPath $SdkDirectory).Path
if (!$OutputDir) {$OutputDir=Join-Path ([IO.Path]::GetTempPath()) ('meridian-sdk-'+[Guid]::NewGuid().ToString('N'))}
if (Test-Path -LiteralPath $OutputDir) {throw "Use a new test directory ($OutputDir)"}
& node (Join-Path $PSScriptRoot 'check-boundaries.cjs') $sdk
if ($LASTEXITCODE) {throw 'SDK boundary check failed'}
$package=(Resolve-Path -LiteralPath "$sdk/lib/cmake/MeridianEngine").Path.Replace('\','/')
$graphics=Select-String -LiteralPath "$package/MeridianTargets.cmake" -Pattern 'add_library\(Meridian::D3D11 ' -Quiet
foreach ($cfg in $Configuration) {
    if (!(Test-Path -LiteralPath "$package/MeridianTargets-$($cfg.ToLowerInvariant()).cmake" -PathType Leaf)) {
        throw "SDK lacks $cfg targets"
    }
}
$work=(New-Item -ItemType Directory -Path $OutputDir).FullName
$source=Join-Path $work 'example'
$build=Join-Path $work 'build'
Write-Output "sdk_check=$work"
Copy-Item -LiteralPath (Join-Path $root 'examples/consumer') -Destination $source -Recurse
$apps=@(Get-ChildItem -LiteralPath $source -Filter '*.cpp' -File)
$headers=@(Get-ChildItem -LiteralPath "$sdk/include/meridian" -Filter '*.hpp' -File)
if (!$apps.Count -or !$headers.Count) {throw 'No public examples or headers'}
& cmake -S $source -B $build -G 'Visual Studio 17 2022' -A x64 "-DMeridianEngine_DIR:PATH=$package" `
    -DCHECK_PUBLIC_HEADERS=ON -DCONSUMER_STRICT=ON "-DWITH_D3D11=$graphics" 2>&1 |
    Tee-Object -FilePath "$work/config.txt" | Select-Object -Last 8
if ($LASTEXITCODE) {throw "Independent SDK configuration failed ($work/config.txt)"}
$actual=@(Get-Content -LiteralPath "$build/CMakeCache.txt" | Where-Object {$_ -match '^MeridianEngine_DIR:PATH='})
if ($actual.Count -ne 1 -or $actual[0] -ne "MeridianEngine_DIR:PATH=$package") {throw "Unexpected SDK ($actual)"}
foreach ($header in $headers) {
    if (!(Test-Path -LiteralPath "$build/check_$($header.Name).cpp" -PathType Leaf)) {
        throw "Missing standalone header check for $($header.Name)"
    }
}
foreach ($cfg in $Configuration) {
    & cmake --build $build --config $cfg --parallel $Jobs 2>&1 |
        Tee-Object -FilePath "$work/build-$cfg.txt" | Select-Object -Last 4
    if ($LASTEXITCODE) {throw "Independent SDK build failed ($work/build-$cfg.txt)"}
    $list=& ctest --test-dir $build -C $cfg --show-only=json-v1
    if ($LASTEXITCODE) {throw "Cannot enumerate tests ($cfg)"}
    $tests=($list -join [Environment]::NewLine | ConvertFrom-Json).tests
    if ($tests.Count -ne $apps.Count) {throw "Expected one test per application ($cfg)"}
    foreach ($app in $apps) {
        $name=if ($app.BaseName -eq 'main') {'example'} else {$app.BaseName}
        if ($tests.name -cnotcontains "Installed.$name") {throw "Missing test for $name"}
    }
    & ctest --test-dir $build -C $cfg --no-tests=error --output-on-failure --output-junit "$work/results-$cfg.xml" 2>&1 |
        Tee-Object -FilePath "$work/ctest-$cfg.txt" | Select-Object -Last 4
    if ($LASTEXITCODE) {throw "SDK tests failed ($work/ctest-$cfg.txt)"}
    [xml]$results=Get-Content -LiteralPath "$work/results-$cfg.xml" -Raw
    $passed=@($results.testsuite.testcase | Where-Object {$_.status -eq 'run' -and !$_.SelectSingleNode('failure|skipped|error')})
    if ($passed.Count -ne $apps.Count) {throw "Incomplete test run ($cfg)"}
    Write-Output "configuration=$cfg d3d11=$graphics headers=$($headers.Count) applications=$($passed.Count) result=PASS"
}
