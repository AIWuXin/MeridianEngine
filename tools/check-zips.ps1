#Requires -Version 7.2
# Validate all archived paths and contents against the unpacked delivery.
# With -ExtractTo, install exactly those files into a fresh directory.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Package,
    [string]$ExtractTo=''
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Resolve-Path -LiteralPath $Package).Path
$project=(Get-Content -LiteralPath (Join-Path $root 'source/CMakeLists.txt') -Raw)
if ($project -cnotmatch '(?m)^project\(MeridianEngine VERSION (\d+\.\d+\.\d+) LANGUAGES CXX\)') {
    throw 'No package version'
}
$version=$Matches[1]
$names=[ordered]@{
    source="Meridian-Source-$version.zip"
    sdk="Meridian-SDK-$version-MSVC-x64.zip"
    viewer="Meridian-Viewer-$version-Win64.zip"
}
$expected=[Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
$portable=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach($folder in $names.Keys) {
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root $folder) -File -Recurse -Force) {
        $rel=[IO.Path]::GetRelativePath($root,$file.FullName).Replace('\','/')
        # A copy of the viewer in use may have new local saves.
        if ($folder -eq 'viewer' -and $rel -cmatch '^viewer/meridian-(sites|surface|world|workshops|settlements|basins|streets|capital)\.bin$') {continue}
        if ($rel -notmatch '^[a-zA-Z0-9_./-]+$' -or $rel -match '(^|/)\.{1,2}(/|$)' -or
            !$portable.Add($rel) -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Unexpected release path ($rel)"
        }
        $expected.Add($rel,$file)
    }
}
$verified=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
foreach($folder in $names.Keys) {
    $path=Join-Path $root $names[$folder]
    $zip=[IO.Compression.ZipFile]::OpenRead($path)
    try {
        $payload=[long]0
        foreach($entry in $zip.Entries) {
            $rel=$entry.FullName
            if (!$rel.StartsWith("$folder/",[StringComparison]::Ordinal) -or !$expected.ContainsKey($rel) -or
                $entry.Length -ne $expected[$rel].Length) {throw "Unexpected zip member ($rel)"}
            $stream=$entry.Open()
            try {$hash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))}
            finally {$stream.Dispose()}
            if ($hash -cne (Get-FileHash -LiteralPath $expected[$rel].FullName -Algorithm SHA256).Hash) {
                throw "Archive disagrees with release ($rel)"
            }
            $verified.Add($rel,$hash)
            $payload+=$entry.Length
        }
        Write-Output "zip=$folder members=$($zip.Entries.Count) bytes=$payload"
    } finally {$zip.Dispose()}
}
if ($verified.Count -ne $expected.Count) {
    foreach($rel in $expected.Keys) {if (!$verified.ContainsKey($rel)) {throw "Absent from zip ($rel)"}}
}
if ($ExtractTo) {
    if (Test-Path -LiteralPath $ExtractTo) {throw 'Select a new extraction directory'}
    $dest=(New-Item -ItemType Directory -Path $ExtractTo).FullName
    foreach ($zip in $names.Values) {
        [IO.Compression.ZipFile]::ExtractToDirectory((Join-Path $root $zip),$dest)
    }
    foreach($file in $verified.Keys) {
        if ((Get-FileHash -LiteralPath (Join-Path $dest $file) -Algorithm SHA256).Hash -cne $verified[$file]) {
            throw "Extraction changed $file"
        }
    }
    Write-Output "extracted=$($verified.Count) location=$dest"
}
Write-Output "version=$version verified_members=$($verified.Count) result=PASS"
