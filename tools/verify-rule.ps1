#Requires -Version 7.2
# This script uses only sdk/ and Rivergate/ beside it, MSVC and CMake.
# It is also usable from tools/ with -Kit pointing at the unzipped kit.
[CmdletBinding()]
param([string]$Kit=$PSScriptRoot,[string]$OutputDir='')
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$kitRoot=(Resolve-Path -LiteralPath $Kit).Path
$sdk=(Resolve-Path -LiteralPath "$kitRoot/sdk").Path
$example=(Resolve-Path -LiteralPath "$kitRoot/Rivergate").Path
if (!$OutputDir) {$OutputDir=Join-Path ([IO.Path]::GetTempPath()) ('meridian-rule-'+[guid]::NewGuid())}
if (Test-Path -LiteralPath $OutputDir) {throw 'Please use a fresh output directory'}
$requested=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)
foreach ($protected in $sdk,$example) {
    if ($requested.StartsWith($protected+'\',[StringComparison]::OrdinalIgnoreCase)) {
        throw 'Choose a work directory outside sdk/ and Rivergate/'
    }
}
$work=(New-Item -ItemType Directory -Path $requested).FullName
$workspace=$work
# CMake 4.2 on Windows can abort before writing CMakeCache.txt for
# certain multi-byte build and package paths. Preserve the original kit
# and place any compiler-facing SDK copy beside the disposable build.
if ($work -match '[^\x00-\x7F]') {
    $workspace=Join-Path ([IO.Path]::GetTempPath()) ('river-build-'+[guid]::NewGuid().ToString('N'))
}
$build=Join-Path $workspace 'build'
$null=New-Item -ItemType Directory -Path $build
$build | Set-Content -LiteralPath "$work/cmake-build.txt"
function Get-KitFingerprint([string]$Prefix) {
    Get-ChildItem -LiteralPath $Prefix -Recurse -File | Sort-Object FullName | ForEach-Object {
        $_.FullName.Substring($Prefix.Length)+' '+$_.LastWriteTimeUtc.Ticks+' '+(Get-FileHash -LiteralPath $_.FullName).Hash
    }
}
$before=@(Get-KitFingerprint $sdk)
if ($before.Count -lt 50) {throw 'Incomplete SDK'}
$compilerSdk=$sdk
if ($sdk -match '[^\x00-\x7F]') {
    $compilerSdk=Join-Path $workspace 'installed sdk'
    Copy-Item -LiteralPath $sdk -Destination $compilerSdk -Recurse
    if (Compare-Object $before @(Get-KitFingerprint $compilerSdk)) {throw 'SDK copy differs'}
}
$package="$compilerSdk/lib/cmake/MeridianEngine".Replace('\','/')
Push-Location -LiteralPath $build
try {
    $src="$workspace/example"
    $src | Set-Content -LiteralPath "$work/cmake-source.txt"
    Copy-Item -LiteralPath $example -Destination $src -Recurse
    cmake -S $src -B $build -G 'Visual Studio 17 2022' -A x64 "-DMeridianEngine_DIR:PATH=$package" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF -DRIVERGATE_WINDOW=OFF -DRIVERGATE_STRICT=ON -DBUILD_TESTING=ON *> "$work/configure.txt"
    if ($LASTEXITCODE) {throw "Configuration exited $LASTEXITCODE, see $work/configure.txt"}
    if ((Get-Content -LiteralPath "$build/CMakeCache.txt") -notcontains "MeridianEngine_DIR:PATH=$package") {throw 'Unexpected SDK'}
    foreach ($ticks in 4,6) {
        $options=@()
        if ($ticks -eq 6) {
            $header="$src/rules.hpp"
            $old=[IO.File]::ReadAllText($header)
            $new=$old.Replace('work_ticks = 4;','work_ticks = 6;')
            if ($new -eq $old) {throw 'Expected the supplied 4-step recipe'}
            [IO.File]::WriteAllText($header,$new)
            # MSBuild's tracker can omit all header reads under %TEMP%.
            # Require a dependency for each affected target before trusting
            # the incremental build. Only this new example tree is rebuilt.
            $path=[IO.Path]::GetFullPath($header)
            foreach ($target in 'river_model','rivergate','river_checks') {
                $tracked=Get-ChildItem -LiteralPath "$build/$target.dir" -Recurse -File -Filter 'CL.read.*.tlog' |
                    Where-Object {[IO.File]::ReadAllLines($_.FullName) -contains $path}
                if (!$tracked) {
                    $options=@('--clean-first')
                    break
                }
            }
            if ($options.Count) {'example_build=rebuild untracked_header=rules.hpp'} else {'example_build=incremental'}
        }
        cmake --build $build --config Release --parallel 6 @options *> "$work/build-$ticks.txt"
        if ($LASTEXITCODE) {throw "Build exited $LASTEXITCODE, see $work/build-$ticks.txt"}
        ctest --test-dir $build -C Release --no-tests=error --output-on-failure --verbose *> "$work/tests-$ticks.txt"
        if ($LASTEXITCODE) {throw "Tests exited $LASTEXITCODE, see $work/tests-$ticks.txt"}
        Copy-Item -LiteralPath "$build/evidence" -Destination "$work/recipe-$ticks" -Recurse
        foreach($branch in 'A','B') {
            $events=Get-Content -LiteralPath "$work/recipe-$ticks/$branch.jsonl" | ConvertFrom-Json
            $item=@($events | Where-Object {$_.object -eq 5 -and $_.reason -eq 'completed'})
            $expected=if ($branch -eq 'A') {14+$ticks} else {18+3*$ticks}
            if ($item.Count -ne 1 -or $item[0].at -ne $expected) {throw 'Unexpected tracked completion'}
            "recipe=$ticks branch=$branch courier=5 completion=$expected"
        }
        if ((Get-FileHash -LiteralPath "$work/recipe-$ticks/B.bin").Hash -ne (Get-FileHash -LiteralPath "$work/recipe-$ticks/resumed.bin").Hash) {
            throw 'Restart changed canonical bytes'
        }
    }
    $cli="$build/Release/rivergate.exe"
    & $cli --load "$work/recipe-4/S1.bin" --to 60 2> "$work/incompatible.txt"
    if ($LASTEXITCODE -ne 1 -or !(Select-String -LiteralPath "$work/incompatible.txt" -SimpleMatch 'unsupported runtime archive or rules')) {
        throw 'Incompatible recipe not rejected'
    }
    & $cli --load "$work/recipe-6/S1.bin" --lanes 1 --expect B --to 60 --save "$work/last.bin" --trace "$work/last.jsonl" > "$work/last.json"
    if ($LASTEXITCODE) {throw 'Independent final restart failed'}
    & $cli --compare "$work/recipe-6/B.jsonl" "$work/last.jsonl" --from 8
    if ($LASTEXITCODE) {throw 'Final event mismatch'}
    if ((Get-FileHash -LiteralPath "$work/last.bin").Hash -ne (Get-FileHash -LiteralPath "$work/recipe-6/B.bin").Hash) {throw 'Final byte mismatch'}
    if (Compare-Object $before @(Get-KitFingerprint $sdk)) {throw 'SDK changed'}
    if ($compilerSdk -ne $sdk -and (Compare-Object $before @(Get-KitFingerprint $compilerSdk))) {
        throw 'SDK changed during build'
    }
    "sdk_files=$($before.Count) changed=0 old_recipe_rejected=1 restart_equal=1 result=PASS"
    "proof=$work"
} finally {Pop-Location}
