# Windows x64, PowerShell 7. Each suite writes a fresh group; never overwrite a run.
[CmdletBinding()]
param(
    [ValidateSet('Build','Baseline','ReferenceFlight','ReferenceOwners','Probe','Quick','Endpoints','Off','Pairs','Ablation','Overlap','Sweep','Tune','Parts','Seats','Decisions','Year','Proof','Long','Flight','Owners','GraphicTest','All')]
    [string]$Suite='Quick',
    [string]$Build='out/temporal',
    [string]$Results=('out/temporal-data/run-'+[guid]::NewGuid()),
    [string]$Baseline,
    [ValidateRange(1,32)][int]$Lanes=8,
    [ValidateRange(0,31)][int]$TownLanes=6,
    [ValidateRange(1,50)][int]$Pairs=5,
    [ValidateRange(1,360)][int]$Days=1,
    [ValidateRange(1,8)][int]$YearRuns=2,
    [ValidateRange(1,524287)][int]$CandidateMask=515815,
    [ValidateRange(2,256)][int]$CandidateWidth=256,
    [int[]]$Masks=@(0,1,2,3),
    [ValidateRange(0,3)][int]$Component=0,
    [int[]]$Widths=@(1,8,32,64,128,256),
    [ValidateRange(0,524287)][int]$GraphicMask=515815,
    [ValidateRange(1,256)][int]$GraphicWidth=48,
    [ValidateRange(0,13)][int]$JobMode=13,
    [ValidateRange(0,5)][int]$Placement=2,
    [ValidateSet('both','limited','uncapped')][string]$Limiter='both',
    [switch]$ServeSelection,
    [switch]$PhysicalPrimary,
    [switch]$PinLanes,
    [switch]$GroupTownCores,
    [string]$Label=''
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$source=Split-Path -Parent $PSScriptRoot
if ($Label -and $Label -notmatch '^[a-zA-Z0-9_-]+$') {throw 'Invalid label'}
if ($TownLanes -ge $Lanes) {throw 'Invalid lane split'}
if (!$PSBoundParameters.ContainsKey('Masks')) {
    if ($Suite -eq 'Seats') {$Masks=@(5,7,8)}
    if ($Suite -eq 'Decisions') {$Masks=@(5,7,8)}
    if ($Suite -eq 'Proof') {$Masks=@($CandidateMask)}
}
if ($Suite -eq 'Proof' -and !$PSBoundParameters.ContainsKey('Widths')) {$Widths=@(1,$CandidateWidth)}
if ($PhysicalPrimary -and $Suite -notin 'Year','Sweep','Tune','All') {throw 'This suite uses the original affinity'}
if (($PinLanes -or $GroupTownCores) -and $Suite -ne 'All' -and
    ($Suite -notin 'Year','Proof' -or $PhysicalPrimary -or ($PinLanes -and $GroupTownCores))) {
    throw 'Select one layout in Year or Proof. All measures the additional layouts separately.'
}
$pin=if ($PinLanes) {' --pin-lanes'} elseif ($GroupTownCores) {' --group-town-cores'} elseif ($PhysicalPrimary) {' --physical-primary'} else {''}
$tag='8a41607faf3e4f6b52174676350d702a7c0a3553'
$head='1e535d5b949a6b84f6c53eb436f7830db181475f'
$here=(git -C $source rev-parse HEAD)
if ($LASTEXITCODE) {throw 'Cannot identify revision'}
$dirty=[bool](git -C $source status --porcelain --untracked-files=normal)
if ($Suite -eq 'All' -and !$PSBoundParameters.ContainsKey('Results')) {
    $Results=Join-Path ([IO.Path]::GetTempPath()) ('meridian-temporal-'+[guid]::NewGuid())
}
$dir=([IO.Path]::GetFullPath($Results,(Get-Location).Path))
$Build=[IO.Path]::GetFullPath($Build,(Get-Location).Path)
if (!$Baseline) {$Baseline=Join-Path $dir 'isolated'}
if (!$IsWindows) {throw 'Use the POSIX validation script outside Windows'}
function Invoke-Checked([string]$Application,[string[]]$Parameters) {
    & $Application @Parameters
    if ($LASTEXITCODE) {throw "$Application failed ($LASTEXITCODE)"}
}
function Build-Programs([string]$Tree,[string]$Binary,[string[]]$Programs) {
    Invoke-Checked cmake @('-S',$Tree,'-B',$Binary,'-G','Visual Studio 17 2022','-A','x64',
        '-DMERIDIAN_BUILD_LABS=ON','-DBUILD_TESTING=ON','-DMERIDIAN_STRICT=ON')
    Invoke-Checked cmake (@('--build',$Binary,'--config','Release','--parallel','8','--target')+$Programs)
}
function New-Reference([string]$Name,[string]$Revision) {
    $tree=Join-Path $Baseline $Name
    if (!(Test-Path -LiteralPath $tree)) {
        Invoke-Checked git @('-C',$source,'worktree','add','--detach',$tree,$Revision)
    }
    if ((git -C $tree rev-parse HEAD) -ne $Revision -or (git -C $tree status --porcelain)) {throw "Unexpected reference tree $Name"}
    Build-Programs $tree "$Baseline/build-$Name" @('meridian_combined','meridian_observe','meridian_replay',
        'meridian_interchange','meridian_competition','meridian_settlements')
}
function Get-EnvironmentRecord {
    $os=Get-CimInstance Win32_OperatingSystem
    $cpu=Get-CimInstance Win32_Processor | Select-Object -First 1
    [ordered]@{
        os=$os.Caption; build=$os.BuildNumber; cpu=$cpu.Name; cores=$cpu.NumberOfCores
        logical=$cpu.NumberOfLogicalProcessors; ramKiB=$os.TotalVisibleMemorySize
        gpu=@(Get-CimInstance Win32_VideoController | ForEach-Object Name)
        affinity=[long](Get-Process -Id $PID).ProcessorAffinity
        power=(powercfg /GETACTIVESCHEME | Out-String).Trim()
        loadPct=$cpu.LoadPercentage; freeKiB=$os.FreePhysicalMemory
        compiler=(Get-Content "$Build/CMakeFiles/*/CMakeCXXCompiler.cmake" |
            Select-String 'set\(CMAKE_CXX_COMPILER_VERSION ' | Select-Object -First 1).Line
        flags=(Get-Content "$Build/CMakeCache.txt" | Select-String '^CMAKE_CXX_FLAGS(_RELEASE)?:STRING=' | ForEach-Object Line)
        configuration='Release x64 MERIDIAN_BUILD_LABS=ON MERIDIAN_STRICT=ON BUILD_TESTING=ON'
        base=$here; dirty=$dirty; utc=[DateTime]::UtcNow.ToString('o')
    }
}
function Invoke-Measurement([string]$Name,[string]$Program,[string]$Parameters,[string]$Binary=$Build,
                            [string]$Revision=$here) {
    $exe=(Resolve-Path -LiteralPath "$Binary/Release/meridian_$Program.exe").Path
    $wd=(New-Item -ItemType Directory -Path "$group/$Name").FullName
    $processArgs=@{FilePath=$exe;WindowStyle='Hidden';WorkingDirectory=$wd;PassThru=$true
        RedirectStandardOutput="$wd/stdout.log";RedirectStandardError="$wd/stderr.log"}
    if ($Parameters) {$processArgs.ArgumentList=$Parameters}
    $hash=(Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
    $timer=[Diagnostics.Stopwatch]::StartNew()
    $process=Start-Process @processArgs
    $handle=$process.Handle
    $peak=[long]0
    while (!$process.WaitForExit(250)) {
        $process.Refresh()
        $peak=[math]::Max($peak,[long]$process.PeakWorkingSet64)
    }
    $process.WaitForExit()
    $timer.Stop()
    [ordered]@{
        name=$Name;program=$Program;args=$Parameters;exit=$process.ExitCode
        wall=$timer.Elapsed.TotalSeconds;cpu=$process.TotalProcessorTime.TotalSeconds
        peakBytes=$peak;utc=[DateTime]::UtcNow.ToString('o')
        revision=$Revision;dirty=($Binary -eq $Build -and $dirty);binary=$hash
    } | ConvertTo-Json | Set-Content -LiteralPath "$wd/stats.json" -Encoding utf8
    if ($process.ExitCode) {
        Get-Content "$wd/stdout.log" -Tail 12
        Get-Content "$wd/stderr.log" -Tail 12
        throw "$Name failed ($($process.ExitCode))"
    }
    Write-Host "$Name $([math]::Round($timer.Elapsed.TotalSeconds,3)) s"
    Get-Content "$wd/stdout.log" | Select-String '^(probe_steps=|advance_steps=|paced_ticks=|compared_choices=|temporal_steps=|replay_result=)' |
        ForEach-Object Line
}
function Invoke-Day([string]$Name,[int]$Count,[string]$Mode='--runtime',[string]$Ref='') {
    $p="30000000 4 $Lanes $Count 1 2 2 1 0 1 1 1 8 37 $TownLanes $Mode"
    if (!$Ref) {Invoke-Measurement $Name combined $p}
    else {
        $sha=if ($Ref -eq 'head') {$head} else {$tag}
        Invoke-Measurement $Name combined $p "$Baseline/build-$Ref" $sha
    }
}
function Invoke-Pair([string[]]$Methods) {
    for ($i=1;$i -le $Pairs;++$i) {
        $order=$Methods.Clone()
        if (!($i%2)) {[Array]::Reverse($order)}
        foreach ($kind in $order) {
            if ($kind -in 'v040','head') {Invoke-Day "$kind-$i" $Days '--runtime' $kind}
            elseif ($kind -eq 'off') {Invoke-Day "off-$i" $Days}
            elseif ($kind -eq 'candidate') {Invoke-Day "candidate-$i" $Days "--temporal $CandidateMask $CandidateWidth --runtime"}
            elseif ($kind -in 'serial','parallel') {
                $bits=if ($kind -eq 'serial') {37} else {39}
                Invoke-Measurement "$kind-$i" combined "30000000 4 $Lanes $Days 1 2 2 1 0 1 1 1 8 $bits $TownLanes --temporal $($Masks[0]) 1"
            }
            elseif ($kind -match '^m([0-9]+)$') {Invoke-Day "$kind-$i" $Days "--temporal $($Matches[1]) 1 --runtime"}
            else {throw "Unknown method $kind"}
        }
    }
}
function Invoke-Display([int]$Count,[int]$Allocation,[string]$Policy) {
    $options=if ($Allocation) {"4 131072 1 4 1 $Placement"} else {'1 12288 1 0 0'}
    $clock=if ($Policy -eq 'uncapped') {' --uncapped'} else {''}
    $selection=if ($Allocation -and $ServeSelection) {' --serve-selection'} else {''}
    $title=if ($Allocation) {'owners'} else {'flight'}
    Invoke-Measurement "$title-$Policy" observe "30000000 4 3 2 1 1 $Allocation 1 1 1 1920 1 0 1 2400 $Lanes $TownLanes 8 37 $Count 60 $options$selection --temporal $GraphicMask $GraphicWidth$clock --runtime"
}
function Invoke-Suite([string]$Kind) {
    if ($Kind -eq 'Build') {
        Build-Programs $source $Build @('meridian_temporal_probe','meridian_temporal_parts','meridian_combined','meridian_replay','meridian_observe','meridian_settlements','meridian_competition','meridian_temporal_lifetime','meridian_temporal_endpoints','meridian_interchange')
        return
    }
    $group=(New-Item -ItemType Directory -Path "$dir/$Kind$Label").FullName
    if ($Kind -eq 'Baseline') {
        New-Reference v040 $tag
        New-Reference head $head
    }
    if ($Kind -in 'Off','Pairs','ReferenceFlight','ReferenceOwners') {New-Reference v040 $tag}
    if ($Kind -eq 'Quick') {
        $tests=@('scheduled','windows','renewal_windows','runtime','periodic_stream','matching','regions','local_transit','flow_reference','directions')
        $programs=@('meridian_replay','meridian_competition','meridian_decision_checks','meridian_temporal_lifetime')
        foreach ($name in $tests) {$programs+="meridian_${name}_test"}
        Build-Programs $source $Build $programs
        $filter='^Core\.('+($tests -join '|')+')$|^Labs\.(decisions_.*|temporal_(negative|restart|lifetime))$'
        Invoke-Checked ctest @('--test-dir',$Build,'-C','Release','--output-on-failure','--no-tests=error','-R',$filter)
        Invoke-Checked node @("$PSScriptRoot/check-boundaries.cjs")
        Invoke-Checked node @("$PSScriptRoot/test-temporal.cjs")
        Invoke-Checked node @("$PSScriptRoot/temporal-difference.cjs",'--capture',"$Build/Release/meridian_replay.exe","$group/divergence.json")
    }
    if (Test-Path "$Build/CMakeCache.txt") {
        Get-EnvironmentRecord | ConvertTo-Json | Set-Content -LiteralPath "$group/environment.json" -Encoding utf8
    }
    switch ($Kind) {
        Quick {
            Invoke-Measurement 'short-one' replay "600000 1 1 0 120 8 37 0 --temporal $CandidateMask $CandidateWidth --runtime"
            Invoke-Measurement 'short-split' replay "600000 4 1 3 120 8 37 2 --temporal $CandidateMask $CandidateWidth --runtime-ss"
            Invoke-Measurement 'small-offers' competition '80000 4 4 1 131072 5'
        }
        Baseline {
            Invoke-Pair @('v040','head')
            Invoke-Day 'original-360' 360 '--runtime' 'v040'
        }
        ReferenceFlight {
            Invoke-Measurement 'flight-v040' observe '30000000 4 3 2 1 1 0 1 1 1 1920 1 0 1 2400 8 6 8 37 10 60 1 12288 1 0 0 --runtime' "$Baseline/build-v040" $tag
        }
        ReferenceOwners {
            $oldLayout=if ($Placement) {2} else {0}
            Invoke-Measurement 'owners-v040' observe "30000000 4 3 2 1 1 9 1 1 1 1920 1 0 1 2400 8 6 8 37 30 60 4 131072 1 4 1 $oldLayout --runtime" "$Baseline/build-v040" $tag
        }
        Probe {
            Invoke-Measurement 'controls' temporal_probe ''
            if ($TownLanes) {Invoke-Measurement 'local' settlements "30000 40 $TownLanes 1 0 250 1 1 8 1 37"}
            foreach ($level in 0,1,2,1,0) {
                $i=if (Test-Path "$group/detail-$level-a") {'b'} else {'a'}
                Invoke-Measurement "detail-$level-$i" temporal_probe "$Days $level 30000000 37 $Lanes $TownLanes"
            }
        }
        Endpoints {
            Invoke-Measurement 'endpoints' temporal_endpoints "$CandidateMask"
            Invoke-Measurement 'local-history' temporal_lifetime '3601'
        }
        Proof {
            foreach ($entry in @(@{name='independent';runtime='--runtime'},@{name='v040-solvers';runtime='--runtime-ss'})) {
                foreach ($w in $Widths) {
                    $mode=$entry.runtime
                    Invoke-Measurement "$($entry.name)-w$w" replay "30000000 $Lanes 1 3 6000 8 37 $TownLanes$pin --temporal $($Masks[0]) $w $mode"
                }
            }
        }
        Off {Invoke-Pair @('v040','off')}
        Pairs {
            if ($Days -ne 1 -or $Pairs -lt 5 -or $Lanes -ne 8 -or $TownLanes -ne 6) {
                throw 'Five or more matched one-day controls require 8/6 lanes'
            }
            Invoke-Pair @('v040','off','candidate')
        }
        Year {
            for ($r=1;$r -le $YearRuns;++$r) {
                Invoke-Day "year-$r" 360 ("$pin --temporal $CandidateMask $CandidateWidth --runtime".TrimStart())
            }
        }
        Long {
            Invoke-Measurement 'one-town' temporal_lifetime '96000'
            Invoke-Measurement 'extended' combined "30000000 4 $Lanes 513 1 2 2 1 0 1 1 1 8 37 $TownLanes 3070500 --temporal $CandidateMask $CandidateWidth --runtime"
        }
        {$_ -in 'Flight','Owners','GraphicTest'} {
            if ($Kind -eq 'Owners' -and $JobMode -lt 8) {throw 'Owners requires daily packed assignments'}
            $allocation=if ($Kind -eq 'Flight') {0} else {$JobMode}
            $count=if ($Kind -eq 'Flight') {10} elseif ($Kind -eq 'Owners') {30} else {$Days}
            foreach($policy in 'limited','uncapped') {
                if ($Limiter -in 'both',$policy) {Invoke-Display $count $allocation $policy}
            }
        }
        Overlap {Invoke-Pair @('serial','parallel')}
        Seats {
            for($i=1;$i -le $Pairs;++$i) {
                $orders=$Masks.Clone()
                if (!($i%2)) {[Array]::Reverse($orders)}
                foreach($order in $orders) {
                    Invoke-Measurement "order-$order-$i" competition "30000000 4 1 1 131072 $order"
                }
            }
        }
        Decisions {
            foreach($order in $Masks) {
                Invoke-Measurement "decisions-$order" competition "30000000 4 4 1 131072 $order"
            }
        }
        Parts {
            $arguments="$Component $Lanes $Days $($Widths[0]) $Pairs "+($Masks -join ' ')
            Invoke-Measurement "part-$Component" temporal_parts $arguments
        }
        {$_ -in 'Sweep','Tune'} {
            for($i=1;$i -le $Pairs;++$i) {
                $sizes=$Widths.Clone()
                if (!($i%2)) {[Array]::Reverse($sizes)}
                $order=$Masks.Clone()
                if (!($i%2)) {[Array]::Reverse($order)}
                foreach($w in $sizes) {
                    foreach($mask in $order) {
                        if ($Kind -eq 'Tune') {
                            # Parameter search only. No storage trial, never eligible for a tier.
                            Invoke-Measurement "tune-w$w-m$mask-$i" combined "30000000 4 $Lanes $Days 0 2 2 1 0 1 1 1 8 37 $TownLanes$pin --temporal $mask $w --runtime"
                        } else {Invoke-Day "w$w-m$mask-$i" $Days ("$pin --temporal $mask $w --runtime".TrimStart())}
                    }
                }
            }
        }
        Ablation {Invoke-Pair @($Masks | ForEach-Object {"m$_"})}
        default {throw "Unsupported suite $Kind"}
    }
    Invoke-Checked node @("$PSScriptRoot/check-temporal.cjs",$group)
}
if ($Suite -eq 'All') {
    if ($Label) {throw 'Use a fresh run directory for All'}
    if (!$PSBoundParameters.ContainsKey('Placement')) {$Placement=0}
    if (!$PSBoundParameters.ContainsKey('ServeSelection')) {$ServeSelection=$true}
    if (!$PSBoundParameters.ContainsKey('GraphicMask')) {$GraphicMask=$CandidateMask}
    & "$PSScriptRoot/temporal-all.ps1" -Build $Build -Results $dir -Baseline $Baseline -Placement $Placement `
        -CandidateMask $CandidateMask -CandidateWidth $CandidateWidth -GraphicMask $GraphicMask -GraphicWidth $GraphicWidth `
        -JobMode $JobMode -ServeSelection:$ServeSelection -Lanes $Lanes -TownLanes $TownLanes `
        -YearRuns $YearRuns -Pairs $Pairs -PhysicalPrimary:$PhysicalPrimary -PinLanes:$PinLanes -GroupTownCores:$GroupTownCores
    if (!$? -or $LASTEXITCODE) {throw 'Temporal acceptance failed'}
} else {Invoke-Suite $Suite}
