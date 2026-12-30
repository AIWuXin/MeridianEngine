#Requires -Version 7.2
# Each producer exits before a different build resumes the service queues.
# Use separate fresh folders for valid messages and the mismatched pair.
[CmdletBinding()]
param(
    [string]$WindowsDir='out/win64/Release',
    [string]$GccDir='out/linux',
    [string]$ClangDir='out/clang'
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
Push-Location -LiteralPath (Join-Path $PSScriptRoot '..')
try {
    $tool=@{
        msvc=(Join-Path $WindowsDir 'meridian_recording.exe')
        gcc=($GccDir.Replace('\','/')+'/meridian_recording')
        clang=($ClangDir.Replace('\','/')+'/meridian_recording')
    }
    foreach ($exe in $tool.Values) {
        if (!(Test-Path -LiteralPath $exe -PathType Leaf)) {throw "Build $exe first"}
    }
    $folder='out/restart-'+[Guid]::NewGuid().ToString('N')
    New-Item -ItemType Directory -Path $folder | Out-Null
    $log="$folder/records.txt"
    Write-Output "output=$folder"
    function Invoke-ServiceRecording([string]$Compiler,[string]$Mode,[string]$Dir) {
        $program=$tool[$Compiler]
        $workers=if ($Compiler -eq 'gcc') {1} else {4}
        $parameters=@('1000000',"$workers",$Mode,$Dir)
        if ($Compiler -eq 'msvc') {$lines=@(& $program @parameters)}
        else {$lines=@(& wsl.exe --exec $program @parameters)}
        if ($LASTEXITCODE -or !$lines -or $lines[-1] -notmatch 'result=PASS$') {
            throw "Failed $Compiler $Mode $Dir $lines"
        }
        $rows=@($lines | Where-Object { $_ -match '^(expanded|restart)=' })
        if ($rows.Count -ne 2) {throw 'Both branches are required'}
        foreach ($line in $rows) {
            $msg="compiler=$Compiler mode=$Mode $line"
            Add-Content -LiteralPath $log -Value $msg -Encoding utf8
            Write-Host $msg
        }
    }
    $order=@('msvc','gcc','clang')
    for ($i=0;$i -lt $order.Count;$i++) {
        $dir="$folder/$($order[$i])"
        Invoke-ServiceRecording $order[$i] write $dir
        Invoke-ServiceRecording $order[(($i+1)%3)] resume $dir
    }
    $foreign=New-Item -ItemType Directory -Path "$folder/mixed"
    Copy-Item -LiteralPath "$folder/msvc/base.world" -Destination "$($foreign.FullName)/base.world"
    Copy-Item -LiteralPath "$folder/msvc/expanded.commands" -Destination "$($foreign.FullName)/base.commands"
    # Treat the expected application exit code as test data.
    $PSNativeCommandUseErrorActionPreference=$false
    # Use the same ASCII relative naming as the writer. The parent project
    # directory can contain characters outside the process ANSI code page.
    $failure=@(& $tool.msvc 1000000 1 resume "$folder/mixed" 2>&1)
    if ($LASTEXITCODE -ne 1 -or ($failure -join ' ') -notmatch 'wrong command log base') {
        throw "Mismatched plan accepted, or rejected for an unrelated reason: $failure"
    }
    $message='writers=3 readers=3 branches=2 compared_per_branch=1000000 mismatched_pair_rejected=1 result=PASS'
    Add-Content -LiteralPath $log -Value $message -Encoding utf8
    & node tools/check-restart.cjs $log
    if ($LASTEXITCODE) {throw 'Service checkpoint verification failed'}
} finally {
    Pop-Location
}
