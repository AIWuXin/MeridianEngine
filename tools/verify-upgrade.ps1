#Requires -Version 7.2
# Use the two unpacked MSVC SDK kits. Each copy of Rivergate is built
# against its own package. No source checkout, Node, or registry lookup.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$PreviousKit,
    [string]$Kit=$PSScriptRoot,
    [string]$OutputDir=''
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
$roots=@((Resolve-Path -LiteralPath $PreviousKit).Path,(Resolve-Path -LiteralPath $Kit).Path)
$versions=@('0.4.0','0.5.0')
if (!$OutputDir) {$OutputDir=Join-Path ([IO.Path]::GetTempPath()) ('meridian-upgrade-'+[guid]::NewGuid())}
$requested=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)
if (Test-Path -LiteralPath $requested) {throw 'Choose a new output directory'}
for ($i=0;$i -lt 2;++$i) {
    $root=$roots[$i]
    if ($requested.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase)) {
        throw 'Build outside both SDK packages'
    }
    $release=$versions[$i]
    $versionFile="$root/sdk/lib/cmake/MeridianEngine/MeridianEngineConfigVersion.cmake"
    if (!(Select-String -LiteralPath $versionFile -SimpleMatch ('set(PACKAGE_VERSION "'+$release+'")')) -or
        !(Select-String -LiteralPath "$root/Rivergate/CMakeLists.txt" -SimpleMatch "MeridianEngine $release EXACT")) {
        throw "Expected the complete $release kit"
    }
}
$logs=(New-Item -ItemType Directory -Path $requested).FullName
$workspace=$logs
if ($logs -match '[^\x00-\x7F]') {
    $workspace=(New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ('meridian-interop-'+[guid]::NewGuid()))).FullName
}
$workspace | Set-Content -LiteralPath "$logs/workspace.txt"
Write-Host "Logs in $logs"
$results="$logs/results.txt"
function Write-UpgradeResult([string]$Line) {
    $Line | Tee-Object -FilePath $results -Append
}
function Assert-SameFile([string]$Expected,[string]$Actual) {
    $left=[IO.File]::ReadAllBytes($Expected)
    $right=[IO.File]::ReadAllBytes($Actual)
    if (!$left.Length -or ![Collections.StructuralComparisons]::StructuralEqualityComparer.Equals($left,$right)) {
        throw "Byte mismatch $Expected vs $Actual"
    }
}
function Get-UpgradeFingerprint([string]$Folder) {
    foreach ($item in Get-ChildItem -Recurse -File -LiteralPath $Folder | Sort-Object FullName) {
        $item.FullName.Substring($Folder.Length)+' '+(Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash
    }
}
# Also compile the previous C++ sources against the new SDK. The only
# edit in the third, disposable project is its exact CMake version pin.
$projects=@(
    @{App=0;Package=0;Name='0.4.0'},
    @{App=1;Package=1;Name='0.5.0'},
    @{App=0;Package=1;Name='migrated'}
)
$clients=foreach ($project in $projects) {
    $version=$project.Name
    $prefix=$roots[$project.Package]+'/sdk'
    $dest=(New-Item -ItemType Directory -Path "$workspace/$version").FullName
    $fingerprint=@(Get-UpgradeFingerprint $prefix)
    Copy-Item -LiteralPath $prefix -Destination "$dest/sdk" -Recurse
    Copy-Item -LiteralPath ($roots[$project.App]+'/Rivergate') -Destination "$dest/app" -Recurse
    if ($project.App -ne $project.Package) {
        $cmakeFile="$dest/app/CMakeLists.txt"
        $text=[IO.File]::ReadAllText($cmakeFile)
        $pin='find_package(MeridianEngine 0.4.0 EXACT '
        if ([regex]::Matches($text,[regex]::Escape($pin)).Count -ne 1) {throw 'Unexpected 0.4.0 CMake example'}
        [IO.File]::WriteAllText($cmakeFile,$text.Replace($pin,'find_package(MeridianEngine 0.5.0 EXACT '))
    }
    $package=(Resolve-Path -LiteralPath "$dest/sdk/lib/cmake/MeridianEngine").Path.Replace('\','/')
    $build="$dest/build"
    $options=@("-DMeridianEngine_DIR:PATH=$package",'-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF',
        '-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF','-DRIVERGATE_WINDOW=OFF','-DRIVERGATE_STRICT=ON','-DBUILD_TESTING=ON')
    cmake -S "$dest/app" -B $build -G 'Visual Studio 17 2022' -A x64 @options *> "$logs/$version-configure.txt"
    if ($LASTEXITCODE -or (Get-Content -LiteralPath "$build/CMakeCache.txt") -notcontains "MeridianEngine_DIR:PATH=$package") {
        throw "Expected $version SDK, see $logs/$version-configure.txt"
    }
    cmake --build $build --config Release --parallel 6 *> "$logs/$version-build.txt"
    if ($LASTEXITCODE) {throw "Build failed, see $logs/$version-build.txt"}
    ctest --test-dir $build -C Release --no-tests=error --output-on-failure *> "$logs/$version-tests.txt"
    if ($LASTEXITCODE -or !(Select-String -LiteralPath "$logs/$version-tests.txt" -SimpleMatch '100% tests passed, 0 tests failed out of 3')) {
        throw "Regression failed, see $logs/$version-tests.txt"
    }
    [pscustomobject]@{
        Version=$version; Program="$build/Release/rivergate.exe"; Evidence="$build/evidence"
        Original=$prefix; Sdk="$dest/sdk"; Before=$fingerprint
    }
}
$sourcePattern='\.(cpp|hpp) [0-9A-F]{64}$'
$before=@(Get-UpgradeFingerprint ($roots[0]+'/Rivergate') | Where-Object {$_ -match $sourcePattern})
$after=@(Get-UpgradeFingerprint "$workspace/migrated/app" | Where-Object {$_ -match $sourcePattern})
if (!$before.Count -or (Compare-Object $before $after)) {throw 'Migrated project changed the original C++ sources'}
foreach ($name in 'S0','S1','A','B') {
    $archive="$($clients[0].Evidence)/$name.bin"
    Assert-SameFile $archive "$($clients[1].Evidence)/$name.bin"
    Assert-SameFile $archive "$($clients[2].Evidence)/$name.bin"
    $hash=(Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash
    Write-UpgradeResult "archive=$name bytes=$((Get-Item -LiteralPath $archive).Length) sha256=$hash byte_equal=1"
}

foreach ($name in 'A','B') {
    Assert-SameFile "$($clients[0].Evidence)/$name.jsonl" "$($clients[2].Evidence)/$name.jsonl"
    Assert-SameFile "$($clients[0].Evidence)/$name.txt" "$($clients[1].Evidence)/$name.txt"
}
Write-UpgradeResult 'migration=0.4.0 sdk=0.5.0 cmake_pins_changed=1 cpp_changed=0 saves=4 traces=2 byte_equal=1'

# The trace envelope names the producing release. Compare the remaining
# text verbatim, without parsing integer fields through floating point.
$cuts=[ordered]@{A=@(3,13,14,18); B=@(6,8,10,11,23,26,30)}
$count=0
foreach ($branch in $cuts.Keys) {
    $old=[IO.File]::ReadAllLines("$($clients[0].Evidence)/$branch.jsonl")
    $new=[IO.File]::ReadAllLines("$($clients[1].Evidence)/$branch.jsonl")
    $expected=if ($branch -eq 'A') {118} else {131}
    if ($old.Length -ne $expected -or $new.Length -ne $expected) {throw "Incomplete $branch trace"}
    for ($i=0;$i -lt $expected;++$i) {
        $prefix='{"v":"0.4.0",'
        if (!$old[$i].StartsWith($prefix,[StringComparison]::Ordinal) -or
            ![string]::Equals(('{"v":"0.5.0",'+$old[$i].Substring($prefix.Length)),$new[$i],[StringComparison]::Ordinal)) {
            throw "Different $branch event at line $($i+1)"
        }
    }
    Write-UpgradeResult "branch=$branch events=$expected version_only=1"
    foreach ($at in $cuts[$branch]) {
        foreach ($index in 0,1) {
            $producer=$clients[$index]
            $reader=$clients[1-$index]
            $from=$producer.Version
            $to=$reader.Version
            $folder=(New-Item -ItemType Directory -Path "$logs/$branch-$at-$from").FullName
            $prior=$producer.Evidence
            $reference=$reader.Evidence
            $writer=$producer.Program
            $consumer=$reader.Program
            # Submit the entire journal once, even if at is a command tick.
            & $writer --load "$prior/S0.bin" --input "$prior/$branch.txt" --lanes 8 --reverse --jitter --to $at --save "$folder/cut.bin" > "$folder/start.json"
            if ($LASTEXITCODE) {throw "Writing $branch at $at on $from"}
            if ($at -eq 8) {Assert-SameFile "$prior/S1.bin" "$folder/cut.bin"}
            & $consumer --load "$folder/cut.bin" --lanes 1 --to $at --save "$folder/copy.bin" > "$folder/read.json"
            if ($LASTEXITCODE) {throw "Reading $branch at $at on $to"}
            Assert-SameFile "$folder/cut.bin" "$folder/copy.bin"
            & $consumer --load "$folder/copy.bin" --lanes 4 --grain 3 --to 60 --expect $branch --trace "$folder/events.jsonl" --save "$folder/final.bin" > "$folder/end.json"
            if ($LASTEXITCODE) {throw "Continuing $branch at $at on $to"}
            Assert-SameFile "$prior/$branch.bin" "$folder/final.bin"
            & $consumer --compare "$reference/$branch.jsonl" "$folder/events.jsonl" --from $at > "$folder/diff.json"
            if ($LASTEXITCODE) {throw "Different $branch events after $at on $to"}
            $diff=Get-Content -Raw -LiteralPath "$folder/diff.json" | ConvertFrom-Json
            if (!$diff.equal -or $diff.from -ne $at -or $diff.records -ne [IO.File]::ReadAllLines("$folder/events.jsonl").Length) {
                throw "Missing $branch events after $at on $to"
            }
            $sha=(Get-FileHash -LiteralPath "$folder/cut.bin" -Algorithm SHA256).Hash
            Write-UpgradeResult "from=$from to=$to branch=$branch at=$at sha256=$sha events=$($diff.records) cut_equal=1 final_equal=1 differences=0"
            ++$count
        }
    }
}
foreach ($client in $clients) {
    foreach ($dir in $client.Original,$client.Sdk) {
        if (Compare-Object $client.Before @(Get-UpgradeFingerprint $dir)) {throw "SDK changed in $dir"}
    }
}
if ($count -ne 22) {throw 'Incomplete upgrade run'}
Write-UpgradeResult "kits=2 branches=2 directions=2 checkpoints=11 restarts=$count sdk_changed=0 result=PASS"
