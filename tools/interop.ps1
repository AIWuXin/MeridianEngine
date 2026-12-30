#Requires -Version 7.2
# Run the Windows writer, then independent Linux and Windows readers.
# All three paths are relative to the source directory on a shared WSL mount.
[CmdletBinding()]
param(
    [string]$WindowsDir='out/win64/Release',
    [string]$GccDir='out/linux',
    [string]$ClangDir='out/clang',
    [string]$Distribution='',
    [switch]$SS,
    [switch]$World,
    [switch]$Raw
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
Push-Location -LiteralPath (Join-Path $PSScriptRoot '..')
try {
    $tools=@{
        msvc=(Join-Path $WindowsDir 'meridian_interchange.exe')
        gcc=($GccDir.Replace('\','/')+'/meridian_interchange')
        clang=($ClangDir.Replace('\','/')+'/meridian_interchange')
    }
    foreach ($exe in $tools.Values) {
        if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Build $exe first" }
    }
    $option=if ($World) {'--world-capital'} else {'--capital'}
    $write=if ($Raw) {'write'} else {'write-compact'}
    $rows=if ($World) {30000000} else {1200000}
    $folder='out/interop-'+[Guid]::NewGuid().ToString('N')
    New-Item -ItemType Directory -Path $folder | Out-Null
    $log="$folder/records.txt"
    Write-Output "output=$folder"
    function Invoke-MeridianHandoff([string]$Compiler,[string[]]$Parameters) {
        $exe=$tools[$Compiler]
        if ($SS -and $Parameters[0] -in 'relay','verify') { $Parameters += '--ss' }
        if ($Compiler -eq 'msvc') { $line=& $exe @Parameters $option }
        elseif ($Distribution) { $line=& wsl.exe -d $Distribution --exec $exe @Parameters $option }
        else { $line=& wsl.exe --exec $exe @Parameters $option }
        if ($LASTEXITCODE -or !$line -or $line -notmatch 'result=PASS$') {
            throw "Failed $Compiler $Parameters $line"
        }
        $record="compiler=$Compiler $line"
        Add-Content -LiteralPath $log -Value $record -Encoding utf8
        Write-Host $record
        $values=@{}
        foreach ($pair in $line.Split(' ')) {
            $kv=$pair.Split('=',2)
            if ($kv.Count -eq 2) { $values[$kv[0]]=$kv[1] }
        }
        if ($values.rows -ne "$rows" -or $values.capital -ne '1') {throw 'Wrong workload'}
        if ($SS -and $Parameters[0] -in 'relay','verify') {
            if ($values.trial_lanes -ne '8' -or $values.town_lanes -ne '6' -or
                $values.flags -ne '37' -or $values.grain -ne '8') {throw 'Wrong SS reader'}
        }
        return $values
    }
    $morning="$folder/msvc-310.bin"
    $initial=Invoke-MeridianHandoff msvc @($write,$morning)
    if ($initial.emitted_tick -ne '310') { throw 'Invalid morning checkpoint' }
    $states=@()
    foreach ($compiler in 'gcc','clang') {
        $homeward="$folder/$compiler-3150.bin"
        $relay=Invoke-MeridianHandoff $compiler @('relay',$morning,$homeward)
        $reader=if ($compiler -eq 'gcc') {'clang'} else {'msvc'}
        $verify=Invoke-MeridianHandoff $reader @('verify',$homeward)
        if ($relay.read_tick -ne '310' -or $relay.return_leg -ne '0' -or
            $relay.emitted_tick -ne '3150' -or $verify.read_tick -ne '3150' -or
            $verify.return_leg -ne '1' -or $relay.crc32c -ne $verify.crc32c) {
            throw 'Incorrect leg or checksum'
        }
        $states+=$relay,$verify
    }
    foreach ($item in $states) {
        if ($item.digest -ne $states[0].digest -or $item.final_equal -ne $states[0].final_equal -or
            $item.content -ne $initial.content -or $item.compact -ne [int](!$Raw) -or
            [uint64]$item.final_equal -eq 0 -or [uint64]$item.street_active -eq 0) {
            throw 'Final state mismatch'
        }
    }
    # Every reader has already checked the decoded canonical byte stream.
    # Physical equality between writers is useful but not a format requirement.
    $a=(Get-FileHash -LiteralPath "$folder/gcc-3150.bin" -Algorithm SHA256).Hash
    $b=(Get-FileHash -LiteralPath "$folder/clang-3150.bin" -Algorithm SHA256).Hash
    $message="readers=4 identical_physical=$([int]($a -eq $b)) final_equal=$($states[0].final_equal) digest=$($states[0].digest) result=PASS"
    Add-Content -LiteralPath $log -Value $message -Encoding utf8
    Write-Output $message
} finally {
    Pop-Location
}
