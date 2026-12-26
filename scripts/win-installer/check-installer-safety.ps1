#requires -Version 7.0
<#
.SYNOPSIS
    Reads the Inno Setup script of the installer and refuses what breaks the installer rule of the CHEEBOW
    plug-in series: never delete in bulk, never close a host by force. Compiles and runs nothing.

.DESCRIPTION
    scripts\package-win.ps1 calls this before it compiles the installer; scripts\test-win-installer.ps1 tests it.
    It is a plain line-by-line check of this one script and the files it includes, not an Inno Setup parser:
    everything that is not known to be harmless is refused, so a new kind of line needs a deliberate change here.

    Refused:
      - any section other than [Setup] [Languages] [CustomMessages] [Dirs] [Files] [InstallDelete] [Code]
        (so no [UninstallDelete], no [Run] and [UninstallRun]: no helper programs, no registry, no shortcuts)
      - [InstallDelete] entries other than one named file of this product (Type: files, no wildcard, no folder)
      - [Files] and [Dirs] entries that reach outside this product's bundle folder and {app}
      - the flags and types filesandordirs, dirifempty, deleteafterinstall
      - in [Code] (comments included): deleting, renaming, truncating, running a program, calling a DLL or a COM
        object, deleting from the registry
      - CloseApplications other than yes, RestartApplications other than no, a CloseApplicationsFilter without
        *.vst3 (each must be there, once)
      - a script without the in-use guard (in-use-guard.iss: PrepareToInstall and InitializeUninstall)
      - preprocessor lines other than #define #ifdef #ifndef #if #else #endif #error #include "file in this
        folder", and {#...} that is not a plain name: the check must see the text the compiler sees
      - a bundle name that is not one plain name ending in .vst3

    It cannot see: what Inno Setup itself does with allowed lines, mistakes in allowed code, values passed on
    the ISCC command line (package-win.ps1 passes them), and a changed copy of this file.

.PARAMETER Script
    The .iss file (scripts\win-installer\polybrisk.iss).
#>
[CmdletBinding()]
param([Parameter(Mandatory)] [string] $Script)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $Script -PathType Leaf)) { Write-Host "check-installer-safety: no such file: $Script" -ForegroundColor Red; exit 1 }
$main = (Resolve-Path -LiteralPath $Script).Path
$folder = Split-Path -Parent $main
$problems = [Collections.Generic.List[string]]::new()
$lines = [Collections.Generic.List[object]]::new()
$files = [Collections.Generic.List[string]]::new()

function Add-Lines([string] $path) {
    if ($files.Count -gt 20) { $problems.Add('too many included files'); return }
    $files.Add($path)
    $number = 0
    foreach ($text in [IO.File]::ReadAllLines($path)) {
        $number++
        $at = '{0}:{1}' -f (Split-Path -Leaf $path), $number
        $lines.Add([pscustomobject]@{ Where = $at; Text = $text })
        if ($text -match '^\s*#\s*include\b(.*)$') {
            $rest = $Matches[1].Trim()
            if ($rest -notmatch '^"([^"<>{}*?]+)"$') { $problems.Add("$at : #include must name one file in this folder: $rest"); continue }
            $target = [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $path) $Matches[1]))
            if (-not $target.StartsWith($folder + '\', [StringComparison]::OrdinalIgnoreCase)) { $problems.Add("$at : #include leaves the folder of the script: $rest") }
            elseif (-not (Test-Path -LiteralPath $target -PathType Leaf)) { $problems.Add("$at : #include of a missing file: $rest") }
            elseif ($files -contains $target) { $problems.Add("$at : the file is included twice: $rest") }
            else { Add-Lines $target }
        }
    }
}
Add-Lines $main

$allowedSections = 'setup', 'languages', 'custommessages', 'dirs', 'files', 'installdelete', 'code'
$allowedDirectives = 'define', 'ifdef', 'ifndef', 'if', 'else', 'endif', 'error', 'include'
$ownRoots = '{commoncf64}\VST3\{#BundleName}', '{app}'
$codeWords = 'DelTree', 'DeleteFile', 'RemoveDir', 'RenameFile', 'RestartReplace', 'Exec', 'ExecAsOriginalUser', 'ShellExec',
             'ShellExecAsOriginalUser', 'ExecAndLogOutput', 'ExecAndCaptureOutput', 'CreateOleObject', 'GetActiveOleObject', 'external',
             'RegDeleteKeyIncludingSubkeys', 'RegDeleteKeyIfEmpty', 'RegDeleteValue', 'SaveStringToFile', 'SaveStringsToFile',
             'SaveStringsToUTF8File', 'SaveStringsToUTF8FileWithoutBOM', 'fmCreate', 'UnloadDLL', 'DeleteIniSection', 'DeleteIniEntry'
$codePattern = '(?i)(?<![A-Za-z0-9_])(' + ($codeWords -join '|') + ')(?![A-Za-z0-9_])'
$guarded = 'closeapplications', 'closeapplicationsfilter', 'restartapplications'

function Test-OwnPath([string] $value) {
    if ($value.Contains('..') -or $value -match '[*?]') { return $false }
    foreach ($root in $ownRoots) {
        if ($value.Equals($root, [StringComparison]::OrdinalIgnoreCase) -or $value.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) { return $true }
    }
    return $false
}

$section = ''
$setup = @{}
$bundleNames = [Collections.Generic.List[string]]::new()
$functions = @{}
$guardIncluded = $false
foreach ($line in $lines) {
    $text = $line.Text.Trim()
    $at = $line.Where
    if ($text -eq '') { continue }
    if ($section -ne 'code' -and $text.StartsWith(';')) { continue }
    if ($text -match '^\[(.*)\]$') {
        $section = $Matches[1].Trim().ToLowerInvariant()
        if ($section -notin $allowedSections) { $problems.Add("$at : the section [$($Matches[1])] is not allowed") }
        continue
    }
    if (([regex]::Matches($text, '\{#')).Count -ne ([regex]::Matches($text, '\{#[A-Za-z_][A-Za-z0-9_]*\}')).Count) {
        $problems.Add("$at : {#...} must be a plain name: $text")
    }
    if ($text -match '(?i)filesandordirs|dirifempty|deleteafterinstall') { $problems.Add("$at : bulk or automatic deletion: $text") }
    if ($text -match '^#\s*([A-Za-z]*)') {
        $directive = $Matches[1].ToLowerInvariant()
        if ($directive -notin $allowedDirectives) { $problems.Add("$at : the preprocessor line is not allowed: $text") }
        if ($directive -eq 'define' -and $text -match '^#\s*define\s+BundleName\b\s*(.*)$') { $bundleNames.Add($Matches[1].Trim()) }
        if ($directive -eq 'include' -and $text -match '"in-use-guard\.iss"') { $guardIncluded = $true }
        continue
    }
    switch ($section) {
        'setup' {
            if ($text -match '^([A-Za-z0-9]+)\s*=\s*(.*)$') {
                $key = $Matches[1].ToLowerInvariant()
                if ($key -in $guarded) {
                    if ($setup.ContainsKey($key)) { $problems.Add("$at : $($Matches[1]) is set twice") }
                    $setup[$key] = $Matches[2].Trim()
                }
            }
        }
        'installdelete' {
            if ($text -notmatch '^Type:\s*files\s*;\s*Name:\s*"([^"]+)"\s*$' -or -not (Test-OwnPath $Matches[1]) -or $Matches[1].EndsWith('\') -or
                $Matches[1] -in $ownRoots) {
                $problems.Add("$at : [InstallDelete] may only name one file of this product (Type: files; Name: ""...""): $text")
            }
        }
        'files' {
            if ($text -notmatch '(?i)(^|;)\s*DestDir:\s*"([^"]*)"' -or -not (Test-OwnPath $Matches[2])) { $problems.Add("$at : [Files] must install into this product's bundle folder or {app}: $text") }
        }
        'dirs' {
            if ($text -notmatch '(?i)^Name:\s*"([^"]*)"' -or -not (Test-OwnPath $Matches[1])) { $problems.Add("$at : [Dirs] must name this product's bundle folder or {app}: $text") }
        }
        'code' {
            if ($text -match $codePattern) { $problems.Add("$at : [Code] must not delete, rename, truncate or run anything ($($Matches[1])): $text") }
            if ($text -match '(?i)^function\s+([A-Za-z0-9_]+)') { $functions[$Matches[1].ToLowerInvariant()] = $true }
        }
        '' { $problems.Add("$at : a line before the first section: $text") }
    }
}

if (-not $setup.ContainsKey('closeapplications') -or $setup['closeapplications'] -ne 'yes') { $problems.Add('[Setup] CloseApplications must be yes (never force; without it the default filter would apply unseen)') }
if (-not $setup.ContainsKey('restartapplications') -or $setup['restartapplications'] -ne 'no') { $problems.Add('[Setup] RestartApplications must be no (the default is yes)') }
if (-not $setup.ContainsKey('closeapplicationsfilter') -or (@($setup['closeapplicationsfilter'].Split(',') | ForEach-Object { $_.Trim().ToLowerInvariant() }) -notcontains '*.vst3')) {
    $problems.Add('[Setup] CloseApplicationsFilter must list *.vst3 (the default filter does not see a VST3 binary)')
}
if ($bundleNames.Count -ne 1 -or $bundleNames[0] -notmatch '^"[A-Za-z0-9][A-Za-z0-9 _-]*\.vst3"$') { $problems.Add("BundleName must be defined once, as one plain name ending in .vst3: $($bundleNames -join ' | ')") }
if (-not $guardIncluded -or -not $functions.ContainsKey('preparetoinstall') -or -not $functions.ContainsKey('initializeuninstall') -or -not $functions.ContainsKey('guardedbinary')) {
    $problems.Add('the in-use guard is missing (#include "in-use-guard.iss" with GuardedBinary, PrepareToInstall and InitializeUninstall)')
}

if ($problems.Count -gt 0) {
    foreach ($problem in $problems) { Write-Host "check-installer-safety: $problem" -ForegroundColor Red }
    Write-Host "check-installer-safety: REFUSED ($($problems.Count) problem(s)) $(Split-Path -Leaf $main)" -ForegroundColor Red
    exit 1
}
Write-Host "check-installer-safety: OK ($($lines.Count) lines of $($files.Count) file(s))"
exit 0
