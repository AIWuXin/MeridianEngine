#Requires -Version 7.2
# Run from a local Release build. No downloads, scheduling or system changes.
[CmdletBinding()]
param(
    [ValidateSet('Quick','Map','Core','Meters','World','Scale','Settlements','Paced','Year','Access','Basins','City','Capital','Ranges','Recording','Retention','All')]
    [string]$Suite = 'Quick',
    [string]$BinaryDir = (Join-Path $PSScriptRoot '../out/win64/Release'),
    [string]$OutputDir = (Join-Path $PSScriptRoot ('../out/runs/' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff')))
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$programs = (Resolve-Path -LiteralPath $BinaryDir).Path
$matrix = [ordered]@{
    Quick = @(
        'why reasons',
        'orders work_orders',
        'ferry ferry',
        'choices choices',
        'supply supply',
        'closed traffic 1 1',
        'open traffic 0 1',
        'preview tides 512',
        'local session 1200000 1 1 1'
    )
    Map = @(
        'zoom zoom 2400 2048 12',
        'lookup-hd lookup 1920 64 0',
        'lookup-uhd lookup 3840 64 0',
        'straight predict 3 40 24 0 2',
        'turn predict 3 40 24 1 2',
        'narrow predict 3 12 8 1 2',
        'slow predict 8 40 24 1 2 24 48',
        'delayed predict 12 40 24 0 2 24 48',
        'prefetch predict 3 40 24',
        'guard-before predict 12 40 24 0 2 24 24 14 0',
        'guard-after predict 12 40 24 0 2 24 24 14 1',
        'edge-before predict 12 40 24 0 2 24 24 14 0 1',
        'edge-after predict 12 40 24 0 2 24 24 14 1 1',
        'edge predict 3 40 24 1 2 24 24 14 2 1',
        'ultra predict 3 120 72 1 2 24 24 14 3',
        'edge-ultra predict 3 120 72 1 2 24 24 14 3 1',
        'water water 10 4',
        'corridors corridors 10 30000 4 1',
        'world-routes world_routes 12000',
        'tides tides 40000',
        'spatial spatial 1000000 360',
        'patch layers 1000000 360 1',
        'patch-group layers 1000000 360 32'
    )
    Core = @(
        'events events 1000000 4 7',
        'calendar calendar 1000000 8 16 1',
        'ordinary traffic 1 0 4294967295 10 0',
        'prepared traffic 1 0 4294967295 10 2',
        'diverse diversity 1200 32 40000 6000 2 2 0',
        'crosscheck diversity 1200 32 40000 6000 2 2 1',
        'matching allocation 30000000 4 32768 1'
    )
    Ranges = @(
        'range-one ranges 320000 1 600 1',
        'range-two ranges 320000 2 600 1',
        'range-four ranges 320000 4 600 1',
        'range-sixteen ranges 320000 16 600 1',
        'range-sixtyfour ranges 320000 64 600 1',
        'range-parallel ranges 320000 64 600 1 4',
        'port-wide ranges 30000000 128 600 2',
        'port-burst ranges 30000000 128 1 2',
        'port-burst-4t ranges 30000000 128 1 2 4',
        'port-burst-8t ranges 30000000 128 1 2 8',
        'port-sixteen ranges 30000000 16 600 2',
        'port-sixteen-4t ranges 30000000 16 600 2 4',
        'port-four ranges 30000000 4 600 2',
        'port-four-4t ranges 30000000 4 600 2 4',
        'port-four-8t ranges 30000000 4 600 2 8'
    )
    Meters = @(
        'spread meters 7500000 3 6000 0 80',
        'repacked meters 7500000 3 6000 0 80 1 32768',
        'packed meters 7500000 3 6000 1 80',
        'surge meters 1000000 2 6000 2 0',
        'predict-clean forecast 1000000 2 20 0 1',
        'predict-whole forecast 1000000 2 20 1 1',
        'predict-local forecast 1000000 2 20 1 64',
        'predict-four forecast 1000000 2 20 4 64',
        'predict-late forecast 1000000 2 2 0 64',
        'predict-large forecast 4000000 2 50 4 128'
    )
    World = @(
        'geography combined 30000000 4 4 3 1 2 2',
        'workshops combined 30000000 4 4 3 1 2 2 1',
        'regions regions 30000000 4 1 1 1',
        'session session 30000000 1 1',
        'session-jobs session 30000000 1 1 1',
        'journal journal 30000000 4 4 2',
        'storage storage 30000000 2 1 2',
        'background background 30000000 4 4 80 2'
    )
    Scale = @(
        'cities-1 combined 30000000 1 4 3 0 2 2 1',
        'cities-2 combined 30000000 2 4 3 0 2 2 1',
        'cities-4 combined 30000000 4 4 3 0 2 2 1',
        'cities-8 combined 30000000 8 4 3 0 2 2 1',
        'cities-16 combined 30000000 16 4 3 0 2 2 1',
        'cities-16-warm combined 30000000 16 4 3 0 2 2 1 1',
        'cities-16-8t combined 30000000 16 8 3 0 2 2 1'
    )
    Settlements = @(
        'wake settlements 600 40 4 2 0 250',
        'eager settlements 600 40 1 2 1 250',
        'town-40 settlements 30000 40 4 1',
        'town-all settlements 30000 100 4 1',
        'solar settlements 30000 40 4 3 0 250',
        'solar-general settlements 30000 40 4 3 0 250 0',
        'district-general settlements 30000 40 4 3 0 250 0 1',
        'district-compact settlements 30000 40 4 3 0 250 1 1',
        'district-compact-2 settlements 30000 40 4 3 0 250 1 1',
        'district-general-2 settlements 30000 40 4 3 0 250 0 1',
        'local-combined combined 30000000 4 4 3 1 2 2 1 0 1',
        'session-local session 30000000 1 1 1 1',
        'capture-local capture 30000000 12 4 2'
    )
    Paced = @(
        'mip levels 4096 96',
        'globe gpu 540 0 1920 0',
        'globe-uhd gpu 540 0 3840 0',
        'walkers gpu 360 100000 1920 2',
        'base observe 30000000 4 1 2 1 1',
        'full observe 30000000 4 1 2 1 1 4 1',
        'local-view observe 30000000 4 1 2 1 1 4 1 1'
    )
    Recording = @(
        'record-solo recording 1000000 1',
        'record-parallel recording 1000000 4'
    )
    Retention = @(
        'detail-hd retained 1920 120',
        'detail-uhd retained 3840 120',
        'detail-off-a observe 30000000 4 1 2 1 1 4 1 1 1 3840 1 0 0',
        'detail-on-a observe 30000000 4 1 2 1 1 4 1 1 1 3840 1 0 1',
        'detail-on-b observe 30000000 4 1 2 1 1 4 1 1 1 3840 1 0 1',
        'detail-off-b observe 30000000 4 1 2 1 1 4 1 1 1 3840 1 0 0'
    )
    Year = @(
        'year combined 30000000 4 4 360 1 2 2',
        'year-jobs combined 30000000 4 4 360 1 2 2 1',
        'year-local combined 30000000 4 4 360 1 2 2 1 0 1',
        'year-basins combined 30000000 4 4 360 1 2 2 1 0 1 1',
        'year-capital combined 30000000 4 4 360 1 2 2 1 0 1 1 1'
    )
    Access = @(
        'neighborhood visits 512 250000 800 0 0',
        'pause visits 512 250000 800 1 0',
        'detour visits 512 250000 800 2 0',
        'detour-resume visits 512 250000 800 2 1',
        'metro visits 1024 1000000 800 2 1',
        'crowd visits 512 1000000 800 3 0',
        'crowd-resume visits 512 1000000 800 3 1',
        'metro-direct visits 1024 1000000 800 2 0',
        'metro-staged visits 1024 1000000 800 2 0 200',
        'metro-late visits 1024 1000000 800 2 0 1'
    )
    Basins = @(
        'basin-solo combined 30000000 4 1 3 0 2 2 1 0 1 1',
        'basin-combined combined 30000000 4 4 3 1 2 2 1 0 1 1',
        'basin-session session 30000000 1 1 1 1 1',
        'basin-capture capture 30000000 12 4 3',
        'basin-view observe 30000000 4 1 2 1 1 4 1 1 1',
        'basin-uhd observe 30000000 4 1 2 1 1 4 1 1 1 3840'
    )
    City = @(
        'blocks-large blocks 1000 360 8',
        'city-hd metropolis 1920 540 0',
        'city-uhd metropolis 3840 540 1',
        'street-open street_shift 100000 0 511 1 1',
        'street-shut street_shift 100000 1 0 1 1',
        'street-reload street_shift 100000 1 511 1 1',
        'street-jobs street_shift 100000 1 511 2 1',
        'street-tables street_shift 100000 1 511 3 1',
        'street-wide street_shift 100000 1 511 1 0',
        'street-proof street_audit 100000',
        'district-rush networks 10 100000 4 0 1',
        'district-sun networks 10 100000 4 6000 0',
        'district-8t networks 10 100000 8 0 0',
        'linked-open linked 8 8192 16 4 0',
        'linked-trunk linked 8 8192 16 4 2',
        'linked-local linked 8 8192 16 4 3',
        'linked-shut linked 8 8192 16 4 1',
        'linked-solo linked 8 8192 16 1 1',
        'linked-one linked 8 8192 1 4 1',
        'linked-wide linked 16 8192 16 8 1',
        'street-hd street_live 1920 960',
        'street-uhd street_live 3840 960',
        'street-trace street_live 3840 960 1 1'
    )
    Capital = @(
        'capital-case capital_case 30000000',
        'capital-solo combined 30000000 4 1 3 0 2 2 1 0 1 1 1',
        'capital-combined combined 30000000 4 4 3 1 2 2 1 0 1 1 1',
        'capital-session session 30000000 1 1 1 1 1 1',
        'capital-home session 30000000 0 1 1 1 1 1 3150',
        'capital-release capture 30000000 12 4 4 0',
        'capital-capture capture 30000000 12 4 4',
        'capital-capture-2 capture 30000000 12 4 4',
        'capital-release-2 capture 30000000 12 4 4 0',
        'capital-view observe 30000000 4 1 2 1 1 4 1 1 1 1920 1',
        'capital-uhd observe 30000000 4 1 2 1 1 4 1 1 1 3840 1'
    )
}
if (Test-Path -LiteralPath $OutputDir) { throw "Select a new output directory ($OutputDir)" }
$destination = (New-Item -Path $OutputDir -ItemType Directory).FullName
$manifest = Join-Path $destination 'commands.txt'
Push-Location -LiteralPath $destination
try {
    foreach ($label in $matrix.Keys) {
        if ($Suite -ne 'All' -and $Suite -ne $label) { continue }
        foreach ($line in $matrix[$label]) {
            $parts = $line.Split(' ')
            $name = $parts[0]
            $base = "meridian_$($parts[1])"
            $file = $base + $(if ($IsWindows) { '.exe' } else { '' })
            $program = Join-Path $programs $file
            if (-not (Test-Path -LiteralPath $program -PathType Leaf)) { throw "Missing target $file" }
            $options = @($parts | Select-Object -Skip 2)
            $log = Join-Path $destination "$name.txt"
            $command = "$base $($options -join ' ')".TrimEnd()
            Write-Host "[$label/$name] $command"
            Add-Content -LiteralPath $manifest -Value "$name.txt  $command" -Encoding utf8NoBOM
            & $program @options 2>&1 | Tee-Object -FilePath $log
            if ($LASTEXITCODE -ne 0) { throw "Stopped at $name ($LASTEXITCODE). Inspect $log" }
        }
    }
} finally {
    Pop-Location
}
Write-Host "Completed $Suite in $destination"
