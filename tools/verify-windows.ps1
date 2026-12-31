#Requires -Version 7.2
# No repository, Node, network or preconfigured build tree is required.
[CmdletBinding()]
param([string]$Kit=$PSScriptRoot,[string]$OutputDir='',[switch]$ReleaseOnly)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Resolve-Path -LiteralPath $Kit).Path
$prefix=(Resolve-Path -LiteralPath "$root/sdk").Path
$app=(Resolve-Path -LiteralPath "$root/exact_windows").Path
if (!$OutputDir) {$OutputDir=Join-Path ([IO.Path]::GetTempPath()) ('meridian-window-'+[guid]::NewGuid())}
$requested=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)
if (Test-Path -LiteralPath $requested) {throw 'Use a fresh output directory'}
if ($requested.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Place the build outside the kit'
}
$work=(New-Item -Type Directory -Path $requested).FullName
Write-Host "Logs and build output in $work"
function Get-SdkInventory([string]$Directory) {
    foreach ($item in Get-ChildItem -Recurse -File -LiteralPath $Directory | Sort-Object FullName) {
        $item.FullName.Substring($Directory.Length)+' '+(Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash
    }
}
$before=@(Get-SdkInventory $prefix)
# Exercise the SDK at a second location, including paths with spaces.
$relocated=Join-Path $work 'installed sdk'
Copy-Item -LiteralPath $prefix -Destination $relocated -Recurse
Copy-Item -LiteralPath $app -Destination "$work/client" -Recurse
$package=(Resolve-Path -LiteralPath "$relocated/lib/cmake/MeridianEngine").Path.Replace('\','/')
$build=Join-Path $work 'build'
cmake -S "$work/client" -B $build -G 'Visual Studio 17 2022' -A x64 `
    "-DMeridianEngine_DIR:PATH=$package" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF `
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF *> "$work/configure.txt"
if ($LASTEXITCODE -or (Get-Content -LiteralPath "$build/CMakeCache.txt") -notcontains "MeridianEngine_DIR:PATH=$package") {
    throw "Expected the relocated SDK. See $work/configure.txt"
}
$configs=@('Release')
if (!$ReleaseOnly) {$configs+='Debug'}
foreach ($config in $configs) {
    cmake --build $build --config $config --parallel 4 *> "$work/$config-build.txt"
    if ($LASTEXITCODE) {throw "See $work/$config-build.txt"}
    $log="$work/$config-tests.txt"
    ctest --test-dir $build -C $config --no-tests=error -V --output-on-failure *> $log
    if ($LASTEXITCODE) {throw "See $log"}
    $records=@(Select-String -LiteralPath $log -SimpleMatch 'result=PASS' | ForEach-Object Line)
    if ($records.Count -ne 2 -or
        !($records -match 'boundary=250 events=4 calls=4 undeclared_calls=250 result=PASS$') -or
        !($records -match 'boundary=513 commits=5 events=1026 checkpoint=97 reset=151 byte_equal=1 result=PASS$') -or
        !(Select-String -LiteralPath $log -SimpleMatch 'before_input=37 due=90')) {
        throw "Unexpected output from the two sample programs. See $log"
    }
    Write-Output "configuration=$config"
    $records
}
foreach ($path in $prefix,$relocated) {
    if (Compare-Object $before @(Get-SdkInventory $path)) {throw "SDK contents changed in $path"}
}
Write-Output "relocated=1 unchanged=1 configurations=$($configs.Count) result=PASS"
