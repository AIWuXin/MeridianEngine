#Requires -Version 7.2
# No repository, Node, network or preconfigured build tree is required.
[CmdletBinding()]
param([string]$Kit=$PSScriptRoot,[string]$OutputDir='',[switch]$ReleaseOnly,[switch]$WithManual)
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
$workspace=$work
# Some MSVC generators fail while writing a cache under non-ASCII
# paths. Keep the logs where requested and use a fresh compiler tree.
if ($work -match '[^\x00-\x7F]') {
    $workspace=(New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ('meridian-client-'+[guid]::NewGuid()))).FullName
}
$workspace | Set-Content -LiteralPath "$work/workspace.txt"
Write-Host "Logs in $work"
Write-Host "Compiler inputs and build output in $workspace"
function Get-SdkInventory([string]$Directory) {
    foreach ($item in Get-ChildItem -Recurse -File -LiteralPath $Directory | Sort-Object FullName) {
        $item.FullName.Substring($Directory.Length)+' '+(Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash
    }
}
$before=@(Get-SdkInventory $prefix)
# Exercise the SDK at a second location, including paths with spaces.
$relocated=Join-Path $workspace 'installed sdk'
Copy-Item -LiteralPath $prefix -Destination $relocated -Recurse
Copy-Item -LiteralPath $app -Destination "$workspace/client" -Recurse
$project="$workspace/client"
if ($WithManual) {
    # Combine the two independent projects in a temporary parent project.
    Copy-Item -LiteralPath "$root/manual" -Destination "$workspace/manual" -Recurse
    $project=$workspace
    @'
cmake_minimum_required(VERSION 3.22)
project(Clients LANGUAGES CXX)
enable_testing()
add_subdirectory(client)
add_subdirectory(manual)
'@ | Set-Content -LiteralPath "$project/CMakeLists.txt" -Encoding utf8
}
$package=(Resolve-Path -LiteralPath "$relocated/lib/cmake/MeridianEngine").Path.Replace('\','/')
$build=Join-Path $workspace 'build'
cmake -S $project -B $build -G 'Visual Studio 17 2022' -A x64 `
    "-DMeridianEngine_DIR:PATH=$package" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF `
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF *> "$work/configure.txt"
if ($LASTEXITCODE -or !(Test-Path -LiteralPath "$build/CMakeCache.txt") -or
    (Get-Content -LiteralPath "$build/CMakeCache.txt") -notcontains "MeridianEngine_DIR:PATH=$package") {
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
    if ($WithManual -and !($records -match 'checkpoint=37 restored_steps=213 events=4 fallback=0\.988 commits=9 result=PASS$')) {
        throw "Unexpected output from the manual example. See $log"
    }
    if ($records.Count -ne (3+[int][bool]$WithManual) -or
        !($records -match 'boundary=250 events=4 calls=4 undeclared_calls=250 result=PASS$') -or
        !($records -match 'boundary=513 commits=5 events=1026 checkpoint=97 reset=151 byte_equal=1 result=PASS$') -or
        !($records -match 'boundary=181 amount=567 events=2 paused_debt=40 delivery=120 stopped_debt=1 result=PASS$') -or
        !(Select-String -LiteralPath $log -SimpleMatch 'before_input=37 due=90')) {
        throw "Unexpected output from the sample programs. See $log"
    }
    Write-Output "configuration=$config"
    $records
}
foreach ($path in $prefix,$relocated) {
    if (Compare-Object $before @(Get-SdkInventory $path)) {throw "SDK contents changed in $path"}
}
Write-Output "relocated=1 unchanged=1 configurations=$($configs.Count) result=PASS"
