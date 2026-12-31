# PowerShell 7, Windows x64, Visual Studio 2022. No network access.
[CmdletBinding()]
param(
    [ValidateSet('Build','Prepare','Reference','Baseline','Smoke','Scaling','Replay','Matrix','Globe','Legacy','Horizon','Extended','Production','Locality','Towns','Screen','Split','Pairs','Long','ReferenceYear','Year','VideoSmoke','Display','Observe','Competition','Seats','Compact','Blocks','Vector','Leaders','Wide','Packed','Separate','Detached','Cutoffs','Flight','Audit','Recycle','RuntimePairs','All')]
    [string]$Suite = 'Smoke',
    [string]$Build = 'out/ss',
    [string]$Original = 'out/ss-ref',
    [string]$Instrumented = 'out/ss-metered',
    [string]$Results = ('out/ss-data/run-' + [guid]::NewGuid()),
    [ValidateRange(1,32)][int]$Lanes = 8,
    [ValidateRange(0,31)][int]$TownLanes = 6,
    [ValidateRange(1,65536)][int]$Grain = 8,
    [ValidateRange(1,360)][int]$Days = 1,
    [ValidateRange(0,511)][int]$CandidateFlags = 37,
    [ValidateRange(1,16)][int]$InputLanes = 1,
    [ValidateRange(0,16)][int]$AuditLanes = 0,
    [ValidateRange(20,10000)][int]$TargetHz = 2000,
    [ValidateRange(1,2000)][int]$PublishHz = 60,
    [switch]$WallPublish,
    [switch]$Runtime,
    [switch]$SSOracle,
    [switch]$ReuseAllocation,
    [switch]$PlaceThreads,
    [switch]$FreeRenderer,
    [ValidateRange(1024,1000000)][int]$ProposalBudget = 12288,
    [int[]]$Flags = @(0,1),
    [ValidateRange(1,50)][int]$Pairs = 5
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$revision = '607cde484c84ac820c14313ae95876ee54dfd09d'

function Invoke-Checked([string]$Application, [string[]]$Parameters) {
    & $Application @Parameters
    if ($LASTEXITCODE -ne 0) { throw "$Application exited with $LASTEXITCODE" }
}
function Invoke-Build([string]$Source, [string]$Tree, [string]$Label, [string[]]$Targets=@()) {
    $flags = @('-S',$Source,'-B',$Tree,'-G','Visual Studio 17 2022','-A','x64',
        '-DMERIDIAN_BUILD_LABS=ON','-DBUILD_TESTING=ON','-DMERIDIAN_STRICT=ON')
    Invoke-Checked cmake $flags | Tee-Object "$output/$Label-configure.log"
    $flags = @('--build',$Tree,'--config','Release','--parallel','6')
    if ($Targets.Count) { $flags += @('--target') + $Targets }
    Invoke-Checked cmake $flags | Tee-Object "$output/$Label-build.log"
}
function Invoke-Tests([string]$Tree,[string]$Label) {
    Invoke-Checked ctest @('--test-dir',$Tree,'-C','Release','--output-on-failure','--no-tests=error','-j','4') |
        Tee-Object "$output/$Label-ctest.log"
}
function Invoke-Trial([string]$Name,[string]$Tree,[string]$Program,[string]$Parameters) {
    if ($Runtime -and $Program -in 'combined','observe','replay') {
        $Parameters += $(if ($SSOracle -and $Program -eq 'replay') {' --runtime-ss'} else {' --runtime'})
    }
    $exe = (Resolve-Path -LiteralPath "$Tree/Release/meridian_$Program.exe").Path
    $wd = (New-Item -ItemType Directory -Path "$output/$Name").FullName
    $stdout = "$wd/stdout.log"
    $stderr = "$wd/stderr.log"
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $exe -WorkingDirectory $wd -ArgumentList $Parameters -PassThru -WindowStyle Hidden -RedirectStandardOutput $stdout -RedirectStandardError $stderr
    $peak = [int64]0
    # Hold a process handle for reading final CPU times, even on short runs.
    $handle = $p.Handle
    while (!$p.WaitForExit(500)) {
        $p.Refresh()
        $peak = [math]::Max($peak,[int64]$p.PeakWorkingSet64)
    }
    $p.WaitForExit()
    $clock.Stop()
    [ordered]@{
        name=$Name; program=$Program; args=$Parameters; exit=$p.ExitCode
        wall=$clock.Elapsed.TotalSeconds; cpu=$p.TotalProcessorTime.TotalSeconds
        peakBytes=$peak; utc=[datetime]::UtcNow.ToString('o')
    } | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath "$wd/stats.json"
    if ($p.ExitCode -ne 0) {
        Get-Content -Tail 12 -LiteralPath $stdout
        Get-Content -LiteralPath $stderr
        throw "$Name exited with $($p.ExitCode)"
    }
    Write-Host "$Name $([math]::Round($clock.Elapsed.TotalSeconds,3)) s"
    Get-Content -LiteralPath $stdout | Select-String '^(all_ticks |profile_ticks=|audit_ms=|advance_steps=|steps=|mode=(relay|verify|write|paced)|paced_ticks=|input_to_render |assignment_mode=|seats=|setup_ms=|compared_choices=)'
}
function Invoke-Combined([string]$Label,[string]$Tree,[int]$Threads,[int]$Days) {
    Invoke-Trial $Label $Tree combined "30000000 4 $Threads $Days 1 2 2 1 0 1 1 1"
}
function Invoke-Candidate([string]$Label,[int]$Count) {
    Invoke-Trial $Label $Build combined "30000000 4 $Lanes $Count 1 2 2 1 0 1 1 1 $Grain $CandidateFlags $TownLanes"
}
function Invoke-Screen([string]$Prefix,[int[]]$Masks,[int]$Threads,[int]$Side,[int]$Size,[bool]$Local,[int]$Duration=$Days) {
    if ($Local) {
        foreach ($mask in $Masks) {
            Invoke-Trial "${Prefix}profile-f$mask" $Build settlements "30000 40 $Threads 1 0 250 1 1 $Size 1 $mask"
        }
    }
    for ($i=1;$i -le $Pairs;++$i) {
        $order = $Masks.Clone()
        if (!($i%2)) { [array]::Reverse($order) }
        foreach ($mask in $order) {
            if ($Local) {
                Invoke-Trial "${Prefix}towns-f$mask-$i" $Build settlements "30000 40 $Threads $Duration 0 250 1 1 $Size 0 $mask"
            } else {
                Invoke-Trial "${Prefix}day-f$mask-$i" $Build combined "30000000 4 $Threads $Duration 1 2 2 1 0 1 1 1 $Size $mask $Side"
            }
        }
    }
}
function New-Reference {
    # Only the benchmark driver is instrumented. Use an isolated checkout
    # from the local object database, never edit an existing reference tree.
    $source = "$Instrumented-src"
    $archive = "$output/ref.tar"
    $null = New-Item -ItemType Directory -Path $source
    Invoke-Checked git @('archive','--format=tar','-o',$archive,$revision)
    Invoke-Checked tar.exe @('-xf',$archive,'-C',$source)
    $driver = "#define MERIDIAN_SS_REFERENCE 1`n" + (Get-Content -Raw -LiteralPath labs/combined.cpp)
    Set-Content -Encoding utf8 -LiteralPath "$source/labs/combined.cpp" -Value $driver
    Copy-Item -LiteralPath labs/ss_clock.hpp -Destination "$source/labs"
    Invoke-Build $source $Instrumented metered @('meridian_combined')
}
Push-Location $root
try {
    if ($PlaceThreads -and $Suite -notin 'Separate','Detached') {throw 'PlaceThreads requires a Separate or Detached daily allocation'}
    if ($FreeRenderer -and !$PlaceThreads) {throw 'FreeRenderer requires PlaceThreads'}
    if ($SSOracle -and (!$Runtime -or $Suite -notin 'Matrix','Globe','Replay')) {throw 'SSOracle needs a runtime replay'}
    if ($Runtime -and $Suite -notin 'Matrix','Globe','Replay','Smoke','Year','Extended','Horizon','Screen','Flight','Separate','Detached','Display','VideoSmoke') {throw 'Select a paired runtime suite'}
    if ($Suite -eq 'Towns' -and !$PSBoundParameters.ContainsKey('Lanes')) { $Lanes = 4 }
    if (!$PSBoundParameters.ContainsKey('TownLanes')) {
        $TownLanes = if ($Lanes -ge 8) {6} else {0}
    }
    if ($TownLanes -ge $Lanes) { throw 'TownLanes must be less than Lanes' }
    $output = (New-Item -ItemType Directory -Path $Results).FullName
    if ($Suite -eq 'All') {
        # Repeating the whole protocol never overwrites either reference.
        if (!$PSBoundParameters.ContainsKey('Original')) { $Original = "$output/original" }
        if (!$PSBoundParameters.ContainsKey('Instrumented')) { $Instrumented = "$output/metered" }
    }
    Write-Host "SS logs $output"
    if (Test-Path -LiteralPath "$root/.git") {
        Invoke-Checked git @('rev-parse','HEAD') | Set-Content "$output/head.txt"
        Invoke-Checked git @('status','--short','--branch') | Set-Content "$output/status.txt"
    } else {
        'offline source package' | Set-Content "$output/head.txt"
        'No Git metadata supplied' | Set-Content "$output/status.txt"
    }
    if ($Suite -in 'Prepare','All') {
        $source = "$Original-src"
        $null = New-Item -ItemType Directory -Path $source
        $archive = "$output/original.tar"
        Invoke-Checked git @('archive','--format=tar','-o',$archive,$revision)
        Invoke-Checked tar.exe @('-xf',$archive,'-C',$source)
        Invoke-Build $source $Original original
        Invoke-Tests $Original original
        New-Reference
    }
    if ($Suite -in 'Baseline','All') {
        Invoke-Trial towns $Original settlements '30000 40 4 1 0 250 1 1'
        Invoke-Combined day $Original 4 1
        Invoke-Combined full $Original 4 360
    }
    if ($Suite -eq 'Reference') { New-Reference }
    if ($Suite -in 'Build','All') {
        Invoke-Build . $Build candidate
        Invoke-Tests $Build candidate
        Invoke-Checked node @('--test','tools/check-results.test.cjs','tools/check-ss.test.cjs') |
            Tee-Object "$output/node-tests.log"
    }
    if ($Suite -in 'Smoke','All') {
        Invoke-Trial rural $Build settlements "30000 40 4 1 0 250 1 1 $Grain 0 $CandidateFlags"
        Invoke-Trial small $Build replay "100000 4 1 2 260 $Grain $CandidateFlags 0"
        Invoke-Trial medium $Build replay "600000 $Lanes 1 3 320 $Grain $CandidateFlags $TownLanes"
    }
    if ($Suite -in 'Legacy','All') {
        Invoke-Trial legacy-write $Original interchange 'write-compact old.bin --capital'
        Invoke-Trial legacy-relay $Build interchange 'relay ../legacy-write/old.bin resumed.bin --capital'
        Invoke-Trial legacy-verify $Original interchange 'verify ../legacy-relay/resumed.bin --capital'
    }
    if ($Suite -eq 'All' -and $CandidateFlags -ne 0) {
        Invoke-Trial reference-96000 $Build settlements "1 4 1 96000 0 250 1 0 $Grain 0 0"
        Invoke-Trial reference-513 $Build combined "600000 4 4 513 1 1 2 1 0 1 1 1 $Grain 0 2"
    }
    if ($Suite -in 'Horizon','All') {
        Invoke-Trial local-96000 $Build settlements "1 4 1 96000 0 250 1 0 $Grain 0 $CandidateFlags"
        Invoke-Trial regional-513 $Build combined "600000 4 4 513 1 1 2 1 0 1 1 1 $Grain $CandidateFlags 2 3070500"
    }
    if ($Suite -in 'Extended','All') {
        Invoke-Trial planet-513 $Build combined "30000000 4 $Lanes 513 1 2 2 1 0 1 1 1 $Grain $CandidateFlags $TownLanes 3070500"
    }
    if ($Suite -in 'Production','All') {
        Invoke-Trial production $Build production '5 1'
    }
    if ($Suite -in 'Locality','All') {
        foreach ($mask in 33,289) {
            Invoke-Trial "lines-f$mask" $Build settlements "30000 40 4 1 0 250 1 1 8 2 $mask"
        }
    }
    if ($Suite -in 'Scaling','All') {
        foreach ($lanesUsed in 1,4,6,8,10,12,14) {
            foreach ($tileSize in 4,8,12,24,48) {
                Invoke-Trial "towns-l$lanesUsed-g$tileSize" $Build settlements "30000 40 $lanesUsed 1 0 250 1 1 $tileSize 1 0"
            }
            Invoke-Trial "day-l$lanesUsed" $Build combined "30000000 4 $lanesUsed 1 1 2 2 1 0 1 1 1 12 0 0"
        }
    }
    if ($Suite -eq 'Towns' -or $Suite -eq 'Screen') {
        Invoke-Screen '' $Flags $Lanes $TownLanes $Grain ($Suite -eq 'Towns')
    }
    if ($Suite -eq 'All') {
        Invoke-Screen 'wheel-' @(0,1) 4 0 12 $true
        Invoke-Screen 'wheel-' @(0,1) 4 0 12 $false
        Invoke-Screen 'jobs-' @(0,4,8,12) 4 0 12 $false
        Invoke-Screen 'queues-' @(1,17,33,49) 4 0 8 $true
        Invoke-Screen 'queues-' @(5,21,37,53) 8 4 8 $false
        Invoke-Screen 'plans-' @(33,97,161) 4 0 8 $true
        Invoke-Screen 'plans-' @(37,101,165) 8 4 8 $false
        Invoke-Screen 'layout-' @(33,289) 4 0 8 $true
        Invoke-Screen 'layout-' @(37,293) 8 4 8 $false
    }
    if ($Suite -in 'Split','All') {
        $splitFlags = if ($Suite -eq 'All') { 1,3 } else { $Flags }
        foreach ($profile in '4,0','4,2','4,3','6,0','6,3','6,4','8,0','8,4','8,5','8,6','10,6','12,8','14,10') {
            $total,$side = $profile.Split(',')
            foreach ($mask in ($splitFlags | Select-Object -Unique)) {
                Invoke-Trial "l$total-t$side-f$mask" $Build combined "30000000 4 $total $Days 1 2 2 1 0 1 1 1 $Grain $mask $side"
            }
            if ($Suite -eq 'All') {
                Invoke-Trial "tune-l$total-t$side" $Build combined "30000000 4 $total 5 1 2 2 1 0 1 1 1 $Grain $CandidateFlags $side"
            }
        }
    }
    if ($Suite -eq 'All') {
        foreach ($side in 5,6) {
            Invoke-Trial "month$side" $Build combined "30000000 4 8 30 1 2 2 1 0 1 1 1 8 37 $side"
        }
        Invoke-Screen 'tail-' @(5,37) 8 6 8 $false 5
    }
    if ($Suite -in 'Replay','Matrix','All') {
        Invoke-Trial exact $Build replay "100000 4 1 1 6000 $Grain $CandidateFlags 0"
        Invoke-Trial serial $Build replay "600000 1 1 0 6000 4 $CandidateFlags 0"
        Invoke-Trial fixed $Build replay '600000 4 1 1 6000 12 127 2'
        Invoke-Trial fly $Build replay '600000 8 2 2 6200 48 191 4'
        Invoke-Trial zoom $Build replay "600000 $Lanes 1 3 6000 $Grain $CandidateFlags $TownLanes"
    }
    if ($Suite -in 'Replay','Globe','All') {
        Invoke-Trial globe $Build replay "30000000 $Lanes 1 3 6000 $Grain $CandidateFlags $TownLanes"
    }
    if ($Suite -eq 'RuntimePairs') {
        # Same binary, diagnostics, solver hints and lane budget, only the dispatcher changes.
        for ($i=1;$i -le $Pairs;++$i) {
            $order=if ($i%2) {'ss','runtime'} else {'runtime','ss'}
            foreach ($path in $order) {
                $Runtime=($path -eq 'runtime')
                Invoke-Candidate "$path-$i" $Days
            }
        }
    }
    if ($Suite -in 'Pairs','All') {
        for ($i=1;$i -le $Pairs;++$i) {
            if ($i%2) { Invoke-Combined "ref-$i" $Instrumented $Lanes $Days }
            Invoke-Candidate "candidate-$i" $Days
            if (!($i%2)) { Invoke-Combined "ref-$i" $Instrumented $Lanes $Days }
        }
    }
    if ($Suite -eq 'All' -and $Lanes -ne 4) {
        # Match the original four-lane budget as well as the selected one.
        for ($i=1;$i -le $Pairs;++$i) {
            if ($i%2) { Invoke-Combined "ref4-$i" $Instrumented 4 1 }
            Invoke-Trial "candidate4-$i" $Build combined "30000000 4 4 1 1 2 2 1 0 1 1 1 $Grain $CandidateFlags 0"
            if (!($i%2)) { Invoke-Combined "ref4-$i" $Instrumented 4 1 }
        }
        Invoke-Combined ref4-360 $Instrumented 4 360
        Invoke-Trial candidate4-360 $Build combined "30000000 4 4 360 1 2 2 1 0 1 1 1 $Grain $CandidateFlags 0"
    }
    if ($Suite -in 'Long','ReferenceYear','All') {
        Invoke-Combined ref-360 $Instrumented $Lanes 360
    }
    if ($Suite -in 'Long','Year','All') {
        Invoke-Candidate candidate-360 360
    }
    if ($Suite -eq 'VideoSmoke') {
        Invoke-Trial gpu-small $Build observe '600000 4 3 1 1 1 4 1 1 1 1280 1 0 1 2000 8 4 8 37 2 60'
    }
    # The isolated competition trials use one worker for input creation.
    # In combined display trials the user may reserve more for generation.
    $generation = if ($Suite -eq 'All') {1} else {$InputLanes}
    if ($Suite -in 'Competition','All') {
        Invoke-Trial offers $Build competition "30000000 $generation 2 1"
        for ($i=1;$i -le $Pairs;++$i) {
            $order = if ($i%2) {0,1} else {1,0}
            foreach ($method in $order) {
                Invoke-Trial "offers-m$method-$i" $Build competition "30000000 $generation $method 1 12288"
            }
        }
    }
    if ($Suite -in 'Seats','All') {
        foreach ($index in 1,2) {
            Invoke-Trial "order$index" $Build competition "30000000 $generation 2 1 1 $index"
        }
        for ($i=1;$i -le $Pairs;++$i) {
            $order = if ($i%2) {0,1,2} else {2,1,0}
            foreach ($index in $order) {
                Invoke-Trial "order$index-$i" $Build competition "30000000 $generation 1 1 12288 $index"
            }
        }
    }
    if ($Suite -in 'Vector','All') {
        Invoke-Trial order3 $Build competition "30000000 $generation 2 1 1 3"
        Invoke-Trial order4 $Build competition "30000000 $generation 2 1 1 4"
        for ($i=1;$i -le $Pairs;++$i) {
            $order = if ($i%2) {2,3,4} else {4,3,2}
            foreach ($index in $order) {
                Invoke-Trial "vector$index-$i" $Build competition "30000000 $generation 1 1 12288 $index"
            }
        }
    }
    if ($Suite -in 'Leaders','All') {
        Invoke-Trial order5 $Build competition "30000000 $generation 2 1 1 5"
        for ($i=1;$i -le $Pairs;++$i) {
            $order = if ($i%2) {4,5} else {5,4}
            foreach ($index in $order) {
                Invoke-Trial "leaders$index-$i" $Build competition "30000000 $generation 1 1 12288 $index"
            }
        }
    }
    if ($Suite -in 'Audit','All') {
        Invoke-Trial audit4 $Build competition "30000000 4 2 1 1 5 $Pairs"
    }
    if ($Suite -in 'Recycle','All') {
        Invoke-Trial recycle4 $Build competition "30000000 4 3 1 1 5 $Pairs"
    }
    if ($Suite -eq 'Cutoffs') {
        Invoke-Trial detached-proof $Build competition "30000000 4 2 1 1 6"
        for ($i=1;$i -le $Pairs;++$i) {
            $order = if ($i%2) {5,6} else {6,5}
            foreach ($index in $order) {
                Invoke-Trial "cutoff$index-$i" $Build competition "30000000 4 1 1 131072 $index"
            }
        }
    }
    if ($Suite -in 'Observe','Compact','Blocks','Wide','Packed','Separate','Detached','Flight') {
        if ($Days -gt 30) { throw 'Observe supports up to 30 days' }
        if ($PublishHz -gt $TargetHz) { throw 'PublishHz must not exceed the target step rate' }
        $jobs = @{ Observe=4; Compact=5; Blocks=6; Wide=7; Packed=8; Separate=9; Detached=10; Flight=0 }[$Suite]
        if ($ReuseAllocation -and ($jobs -lt 8 -or $Days -eq 1)) { throw 'ReuseAllocation requires multi-day packed allocation' }
        if ($AuditLanes -and (!$jobs -or $Days -eq 1)) { throw 'AuditLanes requires multi-day allocation' }
        $placement=if ($FreeRenderer) {' 2'} elseif ($PlaceThreads) {' 1'} else {''}
        Invoke-Trial gpu $Build observe "30000000 4 3 2 1 1 $jobs 1 1 1 1920 1 0 1 $TargetHz $Lanes $TownLanes $Grain $CandidateFlags $Days $PublishHz $InputLanes $ProposalBudget $([int]$WallPublish.IsPresent) $AuditLanes $([int]$ReuseAllocation.IsPresent)$placement"
    }
    if ($Suite -in 'Display','All') {
        $control = "2000 $Lanes $TownLanes $Grain $CandidateFlags"
        Invoke-Trial gpu-matrix $Build observe "30000000 4 2 2 1 1 0 1 1 1 1920 1 0 1 $control 1 60"
        Invoke-Trial gpu-next $Build observe "30000000 4 3 2 1 1 4 1 1 1 1920 1 0 1 $control 1 60 $InputLanes"
        Invoke-Trial gpu-compact $Build observe "30000000 4 3 2 1 1 5 1 1 1 1920 1 0 1 $control 1 60 $InputLanes"
        Invoke-Trial gpu-blocks $Build observe "30000000 4 3 2 1 1 6 1 1 1 1920 1 0 1 $control 1 60 $InputLanes"
        if ($Suite -eq 'All') {
            Invoke-Trial gpu-wide $Build observe "30000000 4 3 2 1 1 7 1 1 1 1920 1 0 1 $control 1 60 $InputLanes"
            Invoke-Trial gpu-packed $Build observe "30000000 4 3 2 1 1 8 1 1 1 1920 1 0 1 $control 1 60 $InputLanes $ProposalBudget"
            Invoke-Trial gpu-credit $Build observe "30000000 4 3 2 1 1 8 1 1 1 1920 1 0 1 $control 1 60 $InputLanes 32768"
            Invoke-Trial gpu-separate $Build observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 $control 1 60 $InputLanes $ProposalBudget"
        }
        Invoke-Trial gpu-flight $Build observe "30000000 4 3 2 1 1 0 1 1 1 1920 1 0 1 $control 10 60"
        if ($Suite -eq 'All') {
            Invoke-Trial gpu-refresh $Build observe "30000000 4 3 2 1 1 0 1 1 1 1920 1 0 1 $control 10 120"
            Invoke-Trial gpu-wall $Build observe "30000000 4 3 2 1 1 0 1 1 1 1920 1 0 1 $control 10 60 1 12288 1"
            Invoke-Trial gpu-headroom $Build observe "30000000 4 3 2 1 1 0 1 1 1 1920 1 0 1 2400 $Lanes $TownLanes $Grain $CandidateFlags 10 60 1 12288 1 0"
            Invoke-Trial gpu-shared8 $Build observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 2000 8 6 8 37 1 60 $InputLanes 131072 1"
            Invoke-Trial gpu-shared4 $Build observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 2000 4 0 8 37 1 60 $InputLanes 131072 1"
            Invoke-Trial gpu-days $Build observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 $control 10 60 $InputLanes 131072 1"
            Invoke-Trial gpu-audit $Build observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 $control 10 60 $InputLanes 131072 1 4"
            Invoke-Trial gpu-recycle $Build observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 $control 10 60 $InputLanes 131072 1 4 1"
            Invoke-Trial gpu-competition-headroom $Build observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 2400 $Lanes $TownLanes $Grain $CandidateFlags 10 60 $InputLanes 131072 1 4 1"
            Invoke-Trial gpu-month $Build observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 2400 $Lanes $TownLanes $Grain $CandidateFlags 30 60 $InputLanes 131072 1 4 1"
        }
    }
    if ($Suite -notin 'Reference','Prepare','Build') {
        Invoke-Checked node @('tools/check-ss.cjs','--json',$output) | Set-Content "$output/checked.json"
        Write-Host "Checked $output/checked.json"
    }
} finally {
    Pop-Location
}
