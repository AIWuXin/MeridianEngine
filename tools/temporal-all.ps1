#Requires -Version 7.2
# Full acceptance on Windows. The single entry point is temporal.ps1 -Suite All.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$Results,
    [Parameter(Mandatory)][string]$Baseline,
    [int]$Lanes=8,[int]$TownLanes=6,[int]$YearRuns=2,[int]$Pairs=5,
    [int]$CandidateMask=515815,[int]$CandidateWidth=256,
    [int]$GraphicMask=515815,[int]$GraphicWidth=48,[int]$JobMode=13,[int]$Placement=0,
    [switch]$ServeSelection,[switch]$PhysicalPrimary,[switch]$PinLanes,[switch]$GroupTownCores
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$source=(Resolve-Path "$PSScriptRoot/..").Path
if (Test-Path -LiteralPath $Results) {throw "Use a fresh results directory, got $Results"}
if ($Pairs -lt 5 -or $YearRuns -lt 2 -or !$TownLanes -or $TownLanes -ge $Lanes) {
    throw 'All requires >=5 pairings, >=2 years and two partitions'
}
if ($GraphicWidth -lt 2) {throw 'All requires multi-step graphics. Use Flight for single-step trials.'}
if (!$ServeSelection -or $JobMode -ne 13 -or $CandidateMask -ne 515815 -or $GraphicMask -ne $CandidateMask) {
    throw 'All measures the v0.5.0 candidate. Use individual suites for other methods.'
}
if ((git -C $source status --porcelain) -or $LASTEXITCODE) {throw 'Use a clean, committed source tree for All'}
$report=(New-Item -ItemType Directory -Path $Results).FullName
$external=$report
if ($report.StartsWith($source+'\',[StringComparison]::OrdinalIgnoreCase)) {
    $external=(New-Item -Type Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ('meridian-external-'+[guid]::NewGuid()))).FullName
}
$external | Set-Content -LiteralPath "$report/consumers.txt"
$old=Join-Path $report 'older'
$variant=@{CandidateMask=$CandidateMask;CandidateWidth=$CandidateWidth}
$parallel=@{Lanes=$Lanes;TownLanes=$TownLanes}
$display=@{GraphicMask=$GraphicMask;GraphicWidth=$GraphicWidth;JobMode=$JobMode}
function Invoke-TemporalGroup([string]$Name,[hashtable]$Settings=@{}) {
    $label=if ($Settings.ContainsKey('Label')) {$Settings.Label} else {''}
    $log="$report/$Name$label.log"
    Write-Host "$Name$label $([datetime]::UtcNow.ToString('o'))"
    & "$PSScriptRoot/temporal.ps1" -Suite $Name -Build $Build -Baseline $Baseline -Results $report @Settings *> $log
    if (!$? -or $LASTEXITCODE) {throw "Failed $Name, see $log"}
    Get-Content -LiteralPath $log -Tail 1
}
function Invoke-HistoricalGroup([string]$Name) {
    Write-Host "Earlier suite $Name $([datetime]::UtcNow.ToString('o'))"
    & "$PSScriptRoot/runtime-bench.ps1" -Build $Build -Suite $Name -Results $old -Billion *> "$report/older-$Name.log"
    if (!$? -or $LASTEXITCODE) {throw "Failed old suite $Name"}
}
Write-Host "New evidence directory $report"
Push-Location $source
try {
    & "$PSScriptRoot/runtime.ps1" -Build $Build -OutputDir "$external/runtime" -WithDebug -Window -RuleChange *> "$report/runtime.log"
    if (!$? -or $LASTEXITCODE) {throw 'SDK build, relocation or window tests failed'}
    node tools/check-runtime.cjs "$external/runtime/acceptance" --window --rule --diagnostics > "$report/rivergate.json"
    if ($LASTEXITCODE) {throw 'SDK evidence'}
    & "$PSScriptRoot/temporal-sdk.ps1" -Build $Build -Destination "$external/consumer" -WithDebug *> "$report/client.log"
    if (!$? -or $LASTEXITCODE) {throw 'External window examples'}
    Invoke-TemporalGroup Quick $variant
    Invoke-TemporalGroup Baseline @{Pairs=$Pairs}
    Invoke-TemporalGroup ReferenceFlight
    Invoke-TemporalGroup ReferenceOwners @{Placement=$Placement}
    Invoke-TemporalGroup Probe
    Invoke-TemporalGroup Pairs ($variant+@{Pairs=$Pairs})
    Invoke-TemporalGroup Off @{Label='Confirm';Pairs=$Pairs}
    Invoke-TemporalGroup Ablation @{Pairs=$Pairs;Masks=@(0,1,2,4,8,16)}
    Invoke-TemporalGroup Overlap @{Pairs=$Pairs;Masks=@(7)}
    Invoke-TemporalGroup Tune ($parallel+@{Label='Windows';Pairs=2;Days=5;Masks=@(32,96,608,515815);Widths=@(16,64,256)})
    # Change one feature at a time. Coupled flags are removed together
    # only where removing a prerequisite would invalidate its consumers.
    $masks=@($CandidateMask)
    foreach ($omit in 1,2,4,128,512,2048,4096,32768,65536,131072,262144,33792,34368,344064) {
        $masks+=($CandidateMask -band (-bnot $omit))
    }
    Invoke-TemporalGroup Tune ($parallel+@{Label='Features';Pairs=2;Days=10;Masks=$masks;PhysicalPrimary=[bool]$PhysicalPrimary;Widths=@($CandidateWidth)})
    Invoke-TemporalGroup Endpoints $variant
    Invoke-TemporalGroup Proof ($parallel+$variant)
    Invoke-TemporalGroup Decisions
    Invoke-TemporalGroup Seats @{Pairs=$Pairs}
    Invoke-TemporalGroup Year ($variant+@{Label='Fixed';YearRuns=1})
    Invoke-TemporalGroup Year ($parallel+$variant+@{YearRuns=$YearRuns;PhysicalPrimary=[bool]$PhysicalPrimary})
    $hybrid=$PhysicalPrimary -and $Lanes -eq 20 -and $TownLanes -eq 14
    if ($hybrid) {
        $reserve=$variant+@{Label='Reserve';Lanes=18;TownLanes=12}
        Invoke-TemporalGroup Year ($reserve+@{YearRuns=$YearRuns;PhysicalPrimary=$true})
        Invoke-TemporalGroup Proof $reserve
    }
    if ($PinLanes) {
        $individual=$parallel+$variant+@{Label='Pinned';PinLanes=$true}
        Invoke-TemporalGroup Year ($individual+@{YearRuns=$YearRuns})
        Invoke-TemporalGroup Proof $individual
    }
    if ($GroupTownCores) {
        $classes=$parallel+$variant+@{Label='Classes';GroupTownCores=$true}
        Invoke-TemporalGroup Year ($classes+@{YearRuns=$YearRuns})
        Invoke-TemporalGroup Proof $classes
    }
    Invoke-TemporalGroup Long ($parallel+$variant)
    Invoke-TemporalGroup Flight $display
    if ($GraphicWidth -gt 8) {
        Invoke-TemporalGroup Flight @{Label='Interactive';GraphicMask=$GraphicMask;GraphicWidth=8}
    }
    $gfx=if ($Placement) {@{Lanes=11;TownLanes=7}} else {@{Lanes=8;TownLanes=6}}
    $allocation=$gfx+@{Placement=$Placement;ServeSelection=$true}
    Invoke-TemporalGroup Owners ($display+$allocation)
    if ($GraphicWidth -gt 8) {
        Invoke-TemporalGroup Owners ($allocation+@{Label='Interactive';GraphicMask=$GraphicMask;GraphicWidth=8;JobMode=$JobMode})
    }
    if ($GraphicWidth -eq 48) {
        Invoke-TemporalGroup Flight @{Label='Extra';GraphicMask=$GraphicMask;GraphicWidth=4}
        Invoke-TemporalGroup Owners ($display+$allocation+@{Label='Extra'})
        node tools/check-temporal-repeats.cjs --fresh $report > "$report/repeats.json"
        if ($LASTEXITCODE) {throw 'Display confirmation failed'}
    }
    foreach ($suite in 'Baseline','OldSdk','Proof','Pairs','Years','Graphics','Extended','Allocation','Data') {
        Invoke-HistoricalGroup $suite
    }
    if ($Placement) {
        Invoke-HistoricalGroup Placement
        Invoke-HistoricalGroup Owners
    }
    & "$PSScriptRoot/runtime-bench.ps1" -Suite OldSdk -Build $Build -OriginalBuild "$Baseline/build-v040" -Results "$report/old040" *> "$report/sdk040.log"
    if (!$? -or $LASTEXITCODE) {throw 'Old SDK 0.4.0'}
    & "$PSScriptRoot/ss.ps1" -Suite Legacy -Original "$Baseline/build-v040" -Build $Build -Results "$report/legacy040" *> "$report/legacy040.log"
    if (!$? -or $LASTEXITCODE) {throw '0.4.0 interchange'}
    # Build the old client from its own unmodified sources and compare saves
    # with the externally installed candidate. Use only the installed library of each version.
    $prior=(New-Item -Type Directory -Path "$external/kit-040").FullName
    $next=(New-Item -Type Directory -Path "$external/kit-050").FullName
    cmake --install "$Baseline/build-v040" --config Release --prefix "$prior/sdk" > "$external/kit-040-install.txt"
    if ($LASTEXITCODE) {throw 'Old SDK installation failed'}
    Copy-Item -LiteralPath "$Baseline/v040/examples/runtime_sandbox" -Destination "$prior/Rivergate" -Recurse
    Copy-Item -LiteralPath "$external/runtime/acceptance/relocated sdk" -Destination "$next/sdk" -Recurse
    Copy-Item -LiteralPath "$external/runtime/acceptance/Rivergate" -Destination "$next/Rivergate" -Recurse
    & "$PSScriptRoot/verify-upgrade.ps1" -PreviousKit $prior -Kit $next -OutputDir "$external/upgrade" *> "$report/upgrade.log"
    if (!$? -or $LASTEXITCODE) {throw 'Runtime archive interchange'}
    $groups=[ordered]@{
        original='Baseline';originalFlight='ReferenceFlight';originalOwners='ReferenceOwners'
        pairs='Pairs';fixed='YearFixed';years='Year';proof='Proof';endpoints='Endpoints'
        decisions='Decisions';flight='Flight';owners='Owners';long='Long'
        confirm='OffConfirm';features='TuneFeatures'
        extended='older/sdk-extended';horizon='older/sdk-horizon'
    }
    if ($hybrid) {$groups['reserve']='YearReserve';$groups['reserveProof']='ProofReserve'}
    if ($PinLanes) {$groups['pinned']='YearPinned';$groups['pinnedProof']='ProofPinned'}
    if ($GroupTownCores) {$groups['classes']='YearClasses';$groups['classesProof']='ProofClasses'}
    if ($GraphicWidth -gt 8) {
        $groups['flightShort']='FlightInteractive'
        $groups['ownersShort']='OwnersInteractive'
    }
    [ordered]@{schema=1;groups=$groups} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$report/manifest.json" -Encoding utf8
    node tools/check-temporal.cjs --report "$report/manifest.json" > "$report/report.json"
    if ($LASTEXITCODE) {throw 'Temporal acceptance evidence'}
    Write-Host "Validated $report/report.json"
} finally {Pop-Location}
