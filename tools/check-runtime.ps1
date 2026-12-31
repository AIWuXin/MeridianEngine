#Requires -Version 7.2
# Never builds against the source tree. All consumer work happens outside it.
[CmdletBinding()]
param(
    [string]$Build='out/runtime',
    [string]$SdkDirectory='',
    [string]$OutputDir='',
    [switch]$Window,
    [switch]$Diagnostics,
    [switch]$WithDebug,
    [switch]$RuleChange,
    [switch]$SkipSmallExamples
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$engine=(Resolve-Path "$PSScriptRoot/..").Path
if (!$OutputDir) {$OutputDir=Join-Path ([IO.Path]::GetTempPath()) ('rivergate-'+[guid]::NewGuid())}
if (Test-Path -LiteralPath $OutputDir) {throw 'A new directory is required for this isolation test'}
$work=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)
if ($work.StartsWith($engine+'\',[StringComparison]::OrdinalIgnoreCase)) {throw 'Choose a directory outside the engine'}
if ($SdkDirectory) {
    $SdkDirectory=(Resolve-Path -LiteralPath $SdkDirectory).Path
    if ($work.StartsWith($SdkDirectory+'\',[StringComparison]::OrdinalIgnoreCase)) {throw 'Choose a directory outside the installed SDK'}
}
$work=(New-Item -ItemType Directory -Path $work).FullName
$source=Join-Path $work 'Rivergate'
$logs=(New-Item -ItemType Directory -Path "$work/proof").FullName
# Keep the compiler's working directories separate on Windows hosts
# affected by the same CMake path issue as the standalone rule check.
$buildRoot=$work
if ($work -match '[^\x00-\x7F]') {
    $temp=Join-Path ([IO.Path]::GetTempPath()) ('river-sdk-'+[guid]::NewGuid().ToString('N'))
    $buildRoot=(New-Item -ItemType Directory -Path $temp).FullName
    $buildRoot | Set-Content -LiteralPath "$logs/cmake-build.txt"
}
$first=Join-Path $buildRoot 'sdk'
$sdk=Join-Path $buildRoot 'relocated sdk'
Copy-Item -LiteralPath "$engine/examples/runtime_sandbox" -Destination $source -Recurse
if ($SdkDirectory) {
    Copy-Item -LiteralPath $SdkDirectory -Destination $first -Recurse
} else {
    cmake --install $Build --config Release --prefix $first > "$logs/install.log"
    if ($LASTEXITCODE) {throw 'install'}
    if ($WithDebug) {
        cmake --install $Build --config Debug --prefix $first > "$logs/install-debug.log"
        if ($LASTEXITCODE) {throw 'install Debug'}
    }
}
node "$engine/tools/check-boundaries.cjs" $first | Tee-Object -FilePath "$logs/boundaries.txt"
if ($LASTEXITCODE) {throw 'SDK boundary check'}
if (!$SkipSmallExamples) {
    $configs=@('Release')
    if ($WithDebug) {$configs+='Debug'}
    & "$engine/tools/check-sdk.ps1" -SdkDirectory $first -OutputDir "$buildRoot/small" -Configuration $configs -Jobs 6 |
        Tee-Object -FilePath "$logs/consumer.log"
    if (!$? -or $LASTEXITCODE) {throw 'original 18 consumers'}
    if ($buildRoot -ne $work) {
        $null=New-Item -ItemType Directory -Path "$work/small"
        Get-ChildItem -LiteralPath "$buildRoot/small" -File | Copy-Item -Destination "$work/small"
    }
}
function Assert-SameFile([string]$A,[string]$B) {
    if ((Get-FileHash -LiteralPath $A).Hash -ne (Get-FileHash -LiteralPath $B).Hash) {throw "$A differs from $B"}
}
function Get-RivergateSDKDigest([string]$Prefix=$sdk) {
    Get-ChildItem -LiteralPath $Prefix -Recurse -File | Sort-Object FullName | ForEach-Object {
        $_.FullName.Substring($Prefix.Length)+' '+$_.Length+' '+$_.LastWriteTimeUtc.Ticks+' '+(Get-FileHash -LiteralPath $_.FullName).Hash
    }
}
function Invoke-RivergateBuild([string]$Name,[string]$Src,[string]$Prefix,[bool]$Graphics) {
    $b=Join-Path $buildRoot $Name
    $package=(Resolve-Path -LiteralPath "$Prefix/lib/cmake/MeridianEngine").Path.Replace('\','/')
    cmake -S $Src -B $b -G "Visual Studio 17 2022" -A x64 "-DMeridianEngine_DIR:PATH=$package" `
        -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF `
        "-DRIVERGATE_WINDOW=$Graphics" -DRIVERGATE_STRICT=ON -DBUILD_TESTING=ON > "$logs/$Name-configure.log"
    if ($LASTEXITCODE) {throw "Configure $Name exited $LASTEXITCODE, see $logs/$Name-configure.log"}
    if ((Get-Content -LiteralPath "$b/CMakeCache.txt") -notcontains "MeridianEngine_DIR:PATH=$package") {throw 'wrong CMake package'}
    # MSBuild may exclude files under the user's temporary directory from
    # CL.read.tlog. Capture the actual include paths from cl.exe as well.
    cmake -E env "CL=$env:CL /showIncludes" cmake --build $b --config Release --parallel 6 > "$logs/$Name-build.log"
    if ($LASTEXITCODE) {throw "Build $Name"}
    $commands=Get-ChildItem -LiteralPath $b -File -Recurse -Filter '*.tlog' | Where-Object {
        $_.Name -match '^(CL|link)\.(read|command)\.\d+\.tlog$' -and $_.FullName -notmatch 'CMakeFiles'
    }
    if (!$commands) {throw 'MSBuild command logs missing'}
    $all=($commands | ForEach-Object {[IO.File]::ReadAllText($_.FullName)}) -join "`n"
    $included=Get-Content -LiteralPath "$logs/$Name-build.log" | Where-Object {$_ -match '\.(hpp|h|inl)\s*$'}
    $all+="`n"+($included -join "`n")
    $all=$all.Replace('\','/').ToLowerInvariant()
    $root=$Prefix.Replace('\','/').ToLowerInvariant()
    if ($all.Contains($engine.Replace('\','/').ToLowerInvariant()+'/') -or $all.Contains('/labs/')) {
        throw 'Private source or build dependency'
    }
    foreach ($entry in '/include/meridian/runtime.hpp','/include/meridian/entities.hpp',
             '/include/meridian/road_network.hpp','/lib/meridian_core.lib','/lib/meridian_planet.lib','/lib/meridian_pixels.lib') {
        if (!$all.Contains($root+$entry)) {throw "Missing direct installed dependency: $entry"}
    }
    if ($all -match '/meridian_[a-z]+\.obj\b') {throw 'Unexpected engine object'}
    $all | Set-Content -LiteralPath "$logs/$Name-commands.txt"
    if ($Graphics) {
        $app="$b/Release/rivergate_view.exe"
        if (!(Test-Path -LiteralPath $app)) {throw 'Missing window executable'}
        foreach ($file in 'A.txt','B.txt','edited.txt') {Assert-SameFile "$b/Release/inputs/$file" "$Src/inputs/$file"}
    }
    ctest --test-dir $b -C Release --no-tests=error --output-on-failure --verbose 2>&1 |
        Tee-Object -FilePath "$logs/$Name-test.log" | Select-Object -Last 6
    if ($LASTEXITCODE) {throw "Tests $Name"}
    foreach ($exe in 'registration','rivergate','river_checks') {
        if (!(Test-Path -LiteralPath "$b/Release/$exe.exe")) {throw "Missing $exe"}
    }
    if ($buildRoot -ne $work) {
        $null=New-Item -ItemType Directory -Path "$work/$Name"
        foreach ($folder in 'Release','evidence') {
            Copy-Item -LiteralPath "$b/$folder" -Destination "$work/$Name/$folder" -Recurse
        }
    }
    Write-Output "consumer=$Name sdk=$Prefix window=$Graphics result=PASS"
}
Push-Location -LiteralPath $buildRoot
try {
    Invoke-RivergateBuild 'first-build' $source $first $false
    # Only move the fresh copy owned by this test, never the input SDK.
    if ((Resolve-Path -LiteralPath $first).Path -ne [IO.Path]::Combine($buildRoot,'sdk') -or
        [IO.Path]::GetFullPath($sdk) -ne [IO.Path]::Combine($buildRoot,'relocated sdk') -or (Test-Path -LiteralPath $sdk)) {
        throw 'Unexpected relocation path'
    }
    Move-Item -LiteralPath $first -Destination $sdk
    Invoke-RivergateBuild 'relocated' $source $sdk $true
    $build2=Join-Path $work 'relocated'
    $bin=Join-Path $build2 'Release'
    $ref=Join-Path $build2 'evidence'
    foreach ($file in 'A.bin','B.bin','S0.bin','S1.bin','A.jsonl','B.jsonl') {
        Assert-SameFile "$work/first-build/evidence/$file" "$ref/$file"
    }
    $vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $installation=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -or !$installation) {throw 'MSVC unavailable'}
    $dump=Get-ChildItem -LiteralPath "$installation/VC/Tools/MSVC" -Recurse -File -Filter dumpbin.exe |
        Where-Object { $_.DirectoryName -match 'Hostx64\\x64$' } | Select-Object -First 1
    foreach ($app in 'rivergate','rivergate_view') {
        & $dump.FullName /DEPENDENTS "$bin/$app.exe" > "$logs/$app-dependencies.txt"
        if ($LASTEXITCODE) {throw 'dumpbin'}
        if (Select-String -Path "$logs/$app-dependencies.txt" -Pattern 'meridian.*\.dll|\.lib$') {throw 'Unexpected dynamic dependency'}
    }
    if ($Diagnostics) {
        node "$engine/tools/runtime-diagnostics.cjs" "$bin/rivergate.exe" "$work/diagnostics" 6000 5
        if ($LASTEXITCODE) {throw 'Diagnostic comparison'}
    }
    if ($Window) {
        foreach ($name in 'A','B','restored') {
            $run=Join-Path $work "window-$name"
            $branch=if ($name -eq 'A') {'A'} else {'B'}
            $options=@('--review',('"{0}"' -f $run),'--branch',$branch)
            if ($name -eq 'restored') {
                $options+=@('--load',('"{0}"' -f "$work/window-B/S1.bin"),'--lanes','1')
            } else {
                $options+=@('--input',('"{0}"' -f "$ref/$branch.txt"))
            }
            # A foreground presentation is intentional for this UI acceptance.
            $process=Start-Process -FilePath "$bin/rivergate_view.exe" -ArgumentList $options -WorkingDirectory $bin -Wait -PassThru
            if ($process.ExitCode) {throw "Window $name failed; see $run/error.txt"}
            $from=if ($name -eq 'restored') {8} else {2}
            & "$bin/rivergate.exe" --compare "$ref/$branch.jsonl" "$run/window.jsonl" --from $from > "$run/equal.json"
            if ($LASTEXITCODE) {throw "Window event stream $name"}
            Assert-SameFile "$ref/$branch.bin" "$run/window.bin"
            if ($branch -eq 'B') {Assert-SameFile "$ref/S1.bin" "$run/S1.bin"}
            if ($name -ne 'restored') {
                & "$bin/rivergate.exe" --load "$ref/S0.bin" --input "$run/recorded.txt" --save "$run/headless.bin" --expect $branch > "$run/headless.json"
                if ($LASTEXITCODE) {throw 'Recorded input replay'}
                Assert-SameFile "$run/headless.bin" "$run/window.bin"
                if ($branch -eq 'B') {
                    & "$bin/rivergate.exe" --load "$ref/S0.bin" --input "$run/edit-input.txt" --to 62 --lanes 1 --query 11 --trace "$run/edit-replay.jsonl" --save "$run/edit-replay.bin" > "$run/edit-replay.json"
                    if ($LASTEXITCODE) {throw 'Window editing replay'}
                    Assert-SameFile "$run/edit-replay.bin" "$run/edit.bin"
                }
            }
            Get-Content -LiteralPath "$run/window.json"
        }
    }
    if ($RuleChange) {
        $before=@(Get-RivergateSDKDigest)
        $variant=Join-Path $work 'changed-source'
        Copy-Item -LiteralPath $source -Destination $variant -Recurse
        $file=Join-Path $variant 'rules.hpp'
        $old=[IO.File]::ReadAllText($file)
        $updated=$old.Replace('work_ticks = 4;','work_ticks = 6;')
        if ($updated -eq $old) {throw 'Production rule not found'}
        [IO.File]::WriteAllText($file,$updated)
        Invoke-RivergateBuild 'changed' $variant $sdk $false
        $after=@(Get-RivergateSDKDigest)
        $before | Set-Content -LiteralPath "$logs/sdk-before.txt"
        $after | Set-Content -LiteralPath "$logs/sdk-after.txt"
        if (Compare-Object $before $after) {throw 'SDK changed under consumer'}
        $proof=Join-Path $work 'changed/evidence'
        foreach ($version in @($ref,$proof)) {
            foreach ($branch in 'A','B') {
                $events=Get-Content -LiteralPath "$version/$branch.jsonl" | ConvertFrom-Json
                $item=$events | Where-Object {$_.object -eq 5 -and $_.reason -eq 'completed'}
                if (!$item) {throw 'Missing tracked completion'}
                $ticks=if ($version -eq $ref) {4} else {6}
                $value=if ($branch -eq 'A') {14+$ticks} else {18+3*$ticks}
                if ($item.at -ne $value) {throw "Unexpected completion $($item.at)"}
                "recipe=$ticks branch=$branch courier=5 completion=$value" | Tee-Object -FilePath "$logs/rule-change.txt" -Append
            }
        }
        & "$work/changed/Release/rivergate.exe" --load "$ref/S1.bin" --to 60 2> "$logs/incompatible.txt"
        if ($LASTEXITCODE -ne 1 -or !(Select-String -Path "$logs/incompatible.txt" -SimpleMatch 'unsupported runtime archive or rules')) {
            throw 'Incompatible recipe was not rejected'
        }
        & "$work/changed/Release/rivergate.exe" --compare "$proof/B.jsonl" "$proof/resumed.jsonl" --from 8
        if ($LASTEXITCODE) {throw 'Changed recipe replay'}
        Assert-SameFile "$proof/B.bin" "$proof/resumed.bin"
        "sdk_files=$($after.Count) changed=0 incompatible_recipe_rejected=1 resumed_bytes_equal=1" |
            Tee-Object -FilePath "$logs/rule-change.txt" -Append
    }
    if ($buildRoot -ne $work) {
        $delivery=Join-Path $work 'relocated sdk'
        Copy-Item -LiteralPath $sdk -Destination $delivery -Recurse
        if (Compare-Object @(Get-RivergateSDKDigest) @(Get-RivergateSDKDigest $delivery)) {throw 'Relocated SDK copy differs'}
    }
    $options=@()
    if ($Window) {$options+='--window'}
    if ($Diagnostics) {$options+='--diagnostics'}
    if ($RuleChange) {$options+='--rule'}
    node "$engine/tools/check-runtime.cjs" $work @options > "$logs/verification.json"
    if ($LASTEXITCODE) {throw 'Offline evidence verification'}
    Write-Output "isolation=$work result=PASS"
} finally {Pop-Location}
