# Windows x64. Keep original and migrated measurements separate.
[CmdletBinding()]
param(
    [ValidateSet('Baseline','Proof','OldSdk','Pairs','Years','Graphics','Extended','Allocation','Placement','Owners','Data','All')]
    [string]$Suite='Proof',
    [string]$Build='out/runtime',
    [string]$Results=('out/rt-data-'+[guid]::NewGuid()),
    [string]$Ref='v0.3.0',
    [string]$OriginalBuild='',
    [switch]$Billion
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
$root=Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
    $logs=(New-Item -ItemType Directory -Path $Results -Force).FullName
    $tree=[IO.Path]::GetFullPath($Build,$root)
    $baseline="$logs/reference"
    $fast=@{Lanes=8;TownLanes=6;Grain=8;CandidateFlags=37}
    $video=@{Days=10;TargetHz=2400;PublishHz=60;WallPublish=$true}
    $daily=@{Days=30;TargetHz=2400;PublishHz=60;WallPublish=$true;InputLanes=4;ProposalBudget=131072;AuditLanes=4;ReuseAllocation=$true}
    function Invoke-MeridianTrial([string]$Name,[string]$Test,[hashtable]$More=@{},[string]$TreePath=$tree) {
        if (Test-Path -LiteralPath "$logs/$Name") {throw "Use a fresh results directory for $Name"}
        Write-Host "$Name $([datetime]::UtcNow.ToString('o'))"
        ./tools/ss.ps1 -Suite $Test -Build $TreePath -Results "$logs/$Name" @fast @More *> "$logs/$Name.log"
        if (!$? -or $LASTEXITCODE) {throw "Failed $Name"}
        Get-Content -Tail 2 "$logs/$Name.log"
    }
    if ($Suite -in 'Baseline','All') {
        if (Test-Path -LiteralPath $baseline) {throw 'Use a new reference directory'}
        git rev-parse HEAD | Set-Content "$logs/head.txt"
        if ($LASTEXITCODE) {throw 'rev-parse'}
        git status --short --branch | Set-Content "$logs/status.txt"
        if ($LASTEXITCODE) {throw 'git status'}
        $commit=git rev-parse --verify "$Ref^{commit}"
        if ($LASTEXITCODE) {throw 'reference commit'}
        if ($Ref -eq 'v0.3.0' -and $commit -ne 'c294ee3448e9a9725f0504919ba95bb0f0d1da5a') {throw 'unexpected tag'}
        git clone --local --no-hardlinks --no-checkout . $baseline
        if ($LASTEXITCODE) {throw 'reference clone'}
        Push-Location $baseline
        try {
            git checkout --detach $commit
            if ($LASTEXITCODE) {throw 'reference checkout'}
            node tools/check-boundaries.cjs | Tee-Object -FilePath "$logs/baseline-bounds.txt"
            if ($LASTEXITCODE) {throw 'source boundary'}
            node tools/check-ss.cjs docs/benchmarks/SS/raw --json > "$logs/baseline-history.json"
            if ($LASTEXITCODE) {throw 'historical log check'}
            foreach ($test in 'Build','Matrix','Smoke','Globe','Year','Flight','Separate') {
                $params=@{}
                if ($test -eq 'Flight') {$params=$video}
                if ($test -eq 'Separate') {$params=$daily}
                Invoke-MeridianTrial ('base-'+$test.ToLowerInvariant()) $test $params 'out/ss'
                if ($test -eq 'Smoke') {
                    foreach ($copy in 1,2) {
                        & ./out/ss/Release/meridian_replay.exe 100000 4 1 1 260 8 37 0 --export "$logs/original-$copy.bin" > "$logs/original-$copy.log"
                        if ($LASTEXITCODE) {throw 'repeat export'}
                    }
                    $hash=(Get-FileHash "$logs/original-1.bin").Hash
                    if ($hash -ne (Get-FileHash "$logs/original-2.bin").Hash) {throw 'baseline differs'}
                    "steps=260 canonical_sha256=$hash copies=2 result=PASS" | Set-Content "$logs/base-repeat.txt"
                }
            }
        } finally {Pop-Location}
    }
    if ($Suite -in 'Proof','All') {
        foreach ($test in 'Matrix','Globe') {
            Invoke-MeridianTrial ('sdk-'+$test.ToLowerInvariant()) $test @{Runtime=$true}
            Invoke-MeridianTrial ('ss-'+$test.ToLowerInvariant()) $test @{Runtime=$true;SSOracle=$true}
        }
        if (Test-Path -LiteralPath "$baseline/out/ss/Release/meridian_interchange.exe") {
            Invoke-MeridianTrial legacy030 Legacy @{Original="$baseline/out/ss"}
        }
    }
    if ($Suite -in 'OldSdk','All') {
        if (!$OriginalBuild) {$OriginalBuild="$baseline/out/ss"}
        $old=(Resolve-Path -LiteralPath $OriginalBuild).Path
        $probe=Join-Path ([IO.Path]::GetTempPath()) ('meridian-legacy-'+[guid]::NewGuid())
        $null=New-Item -ItemType Directory -Path $probe
        if (Test-Path "$logs/old-sdk.txt") {throw 'Use a fresh log for this test'}
        cmake --install $old --config Release --prefix "$probe/sdk" > "$probe/install.txt"
        if ($LASTEXITCODE) {throw 'Install original SDK'}
        Copy-Item -LiteralPath "$root/examples/runtime_sandbox" -Destination "$probe/example" -Recurse
        $package="$probe/sdk/lib/cmake/MeridianEngine".Replace('\','/')
        cmake -S "$probe/example" -B "$probe/build" -G 'Visual Studio 17 2022' -A x64 "-DMeridianEngine_DIR:PATH=$package" `
            -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF `
            -DRIVERGATE_WINDOW=OFF *> "$probe/configure.txt"
        $code=$LASTEXITCODE
        $message=[IO.File]::ReadAllText("$probe/configure.txt")
        $version=[IO.File]::ReadAllText("$package/MeridianEngineConfigVersion.cmake")
        if ($version -notmatch 'set\(PACKAGE_VERSION "(0\.[34]\.0)"\)') {throw 'Unexpected old SDK version'}
        $prior=$Matches[1]
        $message=$message.Replace('\','/')
        if ($code -ne 1 -or !$message.Contains('0.5.0') -or !$message.Contains($prior) -or
            !$message.Contains("$package/MeridianEngineConfig.cmake")) {
            throw "Expected rejection of this exact package. See $probe/configure.txt"
        }
        # Probe the capability check independently using a second copy.
        # The unmodified exact-version check above fails before the
        # exported target property can be read on either old release.
        Copy-Item -LiteralPath "$probe/example" -Destination "$probe/capability" -Recurse
        $file="$probe/capability/CMakeLists.txt"
        $sourceText=[IO.File]::ReadAllText($file)
        [IO.File]::WriteAllText($file,$sourceText.Replace('0.5.0 EXACT',"$prior EXACT"))
        cmake -S "$probe/capability" -B "$probe/api" -G 'Visual Studio 17 2022' -A x64 "-DMeridianEngine_DIR:PATH=$package" `
            -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF `
            -DRIVERGATE_WINDOW=OFF *> "$probe/api.txt"
        $code=$LASTEXITCODE
        $detail=[IO.File]::ReadAllText("$probe/api.txt")
        if ($code -ne 1 -or $detail -notmatch 'Core Runtime API 2' -or
            (Get-Content "$probe/api/CMakeCache.txt") -notcontains "MeridianEngine_DIR:PATH=$package") {
            throw "Expected missing API 2 in original SDK. See $probe/api.txt"
        }
        ($message+$detail).Replace('\','/').Replace($probe.Replace('\','/'),'@probe') |
            Set-Content -Encoding utf8 "$logs/old-sdk.txt"
        cmake -E echo "prior=$prior exact_rejection=1 api_rejection=1 expected_rejection=1 configured_with_original=1 result=PASS" |
            Tee-Object -FilePath "$logs/old-sdk.txt" -Append
        if ($LASTEXITCODE) {throw 'Could not record the old SDK result'}
    }
    if ($Suite -in 'Pairs','All') {
        Invoke-MeridianTrial pairs RuntimePairs @{Days=1;Pairs=5}
    }
    if ($Suite -in 'Years','All') {
        Invoke-MeridianTrial ss-year Year
        Invoke-MeridianTrial sdk-year Year @{Runtime=$true}
    }
    if ($Suite -in 'Graphics','All') {
        $video.Runtime=$true
        $daily.Runtime=$true
        Invoke-MeridianTrial sdk-flight Flight $video
        Invoke-MeridianTrial sdk-separate Separate $daily
    }
    if ($Suite -in 'Extended','All') {
        Invoke-MeridianTrial sdk-horizon Horizon @{Runtime=$true}
        Invoke-MeridianTrial sdk-extended Extended @{Runtime=$true}
    }
    if ($Suite -in 'Allocation','All') {
        Invoke-MeridianTrial cutoffs Cutoffs @{Pairs=5}
        $daily.Runtime=$true
        Invoke-MeridianTrial sdk-detached Detached $daily
    }
    # Host-specific opt-in. Ordinary All does not modify thread affinity.
    if ($Suite -in 'Placement','Owners') {
        $daily.Runtime=$true
        $daily.PlaceThreads=$true
        if ($Suite -eq 'Owners') {
            $daily.FreeRenderer=$true
            Invoke-MeridianTrial sdk-owners Separate $daily
        } else {Invoke-MeridianTrial sdk-placed Separate $daily}
    }
    if ($Suite -in 'Data','All') {
        $modes=@('scale','churn','relations','spatial','roads')
        if ($Billion) {$modes+='billion'}
        foreach ($mode in $modes) {
            $file="$logs/data-$mode.log"
            if (Test-Path -LiteralPath $file) {throw "Refusing to overwrite $file"}
            & "$tree/Release/meridian_entity_bench.exe" $mode | Tee-Object -FilePath $file
            if ($LASTEXITCODE) {throw "Failed $mode"}
        }
    }
} finally {Pop-Location}
