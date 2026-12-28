#requires -Version 7.0
<#
.SYNOPSIS
    Reads the Inno Setup script of the POLYBRISK installer and refuses everything that is not the installer this
    product is known to need. The installer rule of the CHEEBOW plug-in series: never delete in bulk, never
    close a host. Compiles and runs nothing.

.DESCRIPTION
    scripts\package-win.ps1 calls this before it compiles the installer; scripts\test-win-installer.ps1 tests it.
    It is a plain line-by-line check of this one script and the one file it includes, not an Inno Setup parser
    and not a Pascal parser. It knows what the product script holds today and refuses the rest, so a new kind of
    line needs a deliberate change here (and a test).

    Sections      only [Setup] [Languages] [CustomMessages] [Dirs] [Files] [Code]. No [InstallDelete] and no
                  [UninstallDelete]: the installer deletes nothing by name. (If a later version must remove one
                  obsolete file, this check is changed on purpose: fixed single files of the bundle folder only,
                  each one shown by the file list of the version that installed it; never {app}, never a folder,
                  never a wildcard.) No [Run], [UninstallRun], [Registry], [Icons], [INI], [Tasks], ...
    [Setup]       every key is listed below with its one value: AppId, the fixed folder, no folder page, x64,
                  CloseApplications=no and RestartApplications=no (no CloseApplicationsFilter: the Restart
                  Manager is never pointed at the plug-in). An unknown key, a second value or a missing key is
                  refused.
    [Files]       Source is {#BundleDir}\... or {#DocsDir}\..., DestDir is the bundle folder
    [Dirs]        ({commoncf64}\VST3\{#BundleName}) or {app}, followed by plain folder names only: no constant,
                  no {#...}, no "..", no wildcard after the fixed root. The bundle goes into the bundle folder
                  and the documents into {app}, not the other way round. Flags: ignoreversion, recursesubdirs,
                  createallsubdirs; Attribs: system. Nothing else (so no restartreplace, uninsrestartdelete,
                  deleteafterinstall, Permissions, ...): nothing is ever scheduled for the next restart.
    Preprocessor  only the lines the script has: #ifndef of a value package-win.ps1 passes, with one #error (or
                  the default of VersionLabel) and #endif; #define of AppName and BundleName, once, with the
                  values below; #include "in-use-guard.iss", once, in [Code]. {#...} only with these names.
                  No #if, #ifdef, #else, #undef, #expr, #for, #sub, ...: no line can be switched off and no
                  name can change its meaning after this check has read it. Nothing is evaluated here.
    [Code]        only the names in the list below (the functions of the guards and what they call). Anything
                  else is refused: every other support function (deleting, writing, running a program, writing
                  to the registry), every other event function, DLL imports, COM. Comments are // only. A
                  string that holds a constant must be one of the fixed texts the code needs. The guards only
                  read: whether a file or a folder is there, the version of a file, one small text file of the
                  bundle, and one value of the registry (the folder this product's own installation
                  registered, under the AppId of [Setup]).

    It cannot see: what Inno Setup itself does with the allowed lines, a mistake in the allowed code (the test
    runs that code), the values package-win.ps1 passes on the ISCC command line, a changed copy of this file,
    and what the user puts on the command line of the installer (the guard in in-use-guard.iss handles /DIR=).

.PARAMETER Script
    The .iss file (scripts\win-installer\polybrisk.iss).
#>
[CmdletBinding()]
param([Parameter(Mandatory)] [string] $Script)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# ---------------------------------------------------------------------------------------------------------------
# What the installer of this product is. Change these on purpose, together with scripts\test-win-installer.ps1.
# ---------------------------------------------------------------------------------------------------------------
$appName = 'POLYBRISK'
$bundleName = 'POLYBRISK.vst3'
$bundleRoot = '{commoncf64}\VST3\{#BundleName}'     # the one folder of the plug-in
$appRoot = '{app}'                                  # the one folder of the documents and the uninstaller
$guardFile = 'in-use-guard.iss'
$passedNames = 'BundleDir', 'DocsDir', 'AppVersion', 'OutputName', 'VersionLabel', 'MinRuntime'   # /D on the ISCC command line
$knownNames = $passedNames + 'AppName', 'BundleName'
$setupExpected = [ordered]@{
    AppId = '{{C854B1D9-CCE3-40EB-B330-EEA6935459A1}'
    AppName = '{#AppName}'
    AppVersion = '{#AppVersion}'
    AppVerName = '{#AppName} {#VersionLabel}'
    AppPublisher = 'CHEEBOW'
    AppPublisherURL = 'https://cheebow.info/AudioPlugins/polybrisk/'
    AppSupportURL = 'https://cheebow.info/AudioPlugins/polybrisk/'
    VersionInfoVersion = '{#AppVersion}'
    VersionInfoProductName = '{#AppName}'
    VersionInfoDescription = '{#AppName} {#VersionLabel} Setup'
    UninstallDisplayName = '{#AppName}'
    DefaultDirName = '{autopf}\CHEEBOW\{#AppName}'
    DisableDirPage = 'yes'
    DisableProgramGroupPage = 'yes'
    DisableReadyPage = 'no'
    ArchitecturesAllowed = 'x64compatible'
    ArchitecturesInstallIn64BitMode = 'x64compatible'
    PrivilegesRequired = 'admin'
    MinVersion = '10.0'
    LicenseFile = '{#DocsDir}\LICENSE.txt'
    OutputBaseFilename = '{#OutputName}'
    Compression = 'lzma2'
    SolidCompression = 'yes'
    WizardStyle = 'modern'
    SetupLogging = 'yes'
    CloseApplications = 'no'
    RestartApplications = 'no'
}
$languages = @{ english = 'compiler:Default.isl'; japanese = 'compiler:Languages\Japanese.isl' }
$messages = 'PluginInUse', 'InstallDirChanged', 'UnknownBundle', 'NewerInstalled', 'RuntimeMissing'
$fileFlags = 'ignoreversion', 'recursesubdirs', 'createallsubdirs'
$attributes = , 'system'
# [Code]: Pascal words, the types, support functions and constants the guard uses, and the names it defines
$codeNames = 'function', 'procedure', 'var', 'begin', 'end', 'if', 'then', 'else', 'not', 'or', 'and', 'try', 'except', 'exit', 'result', 'true', 'false',
             'string', 'boolean', 'tfilestream', 'create', 'free', 'ansistring', 'int64',
             'expandconstant', 'fileexists', 'log', 'getexceptionmessage', 'custommessage', 'suppressiblemsgbox', 'comparetext',
             'direxists', 'loadstringfromfile', 'pos', 'fmtmessage',                                # read only
             'getpackedversion', 'strtoversion', 'versiontostr', 'comparepackedversion',            # versions: read and compare
             'regquerystringvalue', 'hklm',                                                         # the registry: one value is read
             'fmopenreadwrite', 'fmshareexclusive', 'mberror', 'mb_ok', 'idok',
             'guardedbinary', 'expectedinstalldir', 'guardedbinaryinuse', 'installdirchanged', 'preparetoinstall', 'initializeuninstall',
             'bundlefolder', 'bundlemarkerfile', 'bundlemarkertext', 'registeredfolder', 'incomingversion', 'runtimefolder', 'minruntimeversion',
             'existingbundleunknown', 'newerversioninstalled', 'runtimefileunusable', 'runtimeunusable',
             'needsrestart', 'binary', 'stream', 'folder', 'content', 'version', 'installed', 'incoming', 'installedtext', 'name', 'path', 'found', 'needed'
$codeFunctions = @{ main = 'guardedbinary', 'expectedinstalldir', 'bundlefolder', 'bundlemarkerfile', 'bundlemarkertext', 'registeredfolder', 'incomingversion', 'runtimefolder', 'minruntimeversion'
                    guard = 'guardedbinaryinuse', 'installdirchanged', 'existingbundleunknown', 'newerversioninstalled', 'runtimefileunusable', 'runtimeunusable', 'preparetoinstall', 'initializeuninstall' }
# The one registry value the code reads: what Setup itself wrote for this product (the AppId of [Setup] without its first brace)
$uninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\' + $setupExpected['AppId'].Substring(1) + '_is1'
$codeConstantStrings = ($bundleRoot + '\Contents\x86_64-win\{#BundleName}'), '{autopf}\CHEEBOW\{#AppName}', '{app}',
                       $bundleRoot, ($bundleRoot + '\Contents\Resources\moduleinfo.json'), '"Name": "{#AppName}",', $uninstallKey, '{#AppVersion}', '{#MinRuntime}', '{sys}'
# Setup must ask every guard before it installs: these lines of PrepareToInstall, each one once, in this order
$guardCalls = 'if InstallDirChanged() then', 'else if ExistingBundleUnknown() then', 'else if NewerVersionInstalled(InstalledText) then',
              'else if RuntimeUnusable() then', 'else if GuardedBinaryInUse() then'
# and the three files of the Microsoft Visual C++ runtime the plug-in loads
$runtimeFiles = 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll'
# A string that names the registry must be the key above or the one value name
$codeRegistryStrings = $uninstallKey, 'Inno Setup: App Path'
# Named in the message when one of them is found, comments included (they are refused anyway: not in the list)
$codeWords = 'DelTree', 'DeleteFile', 'RemoveDir', 'RenameFile', 'RestartReplace', 'Exec', 'ExecAsOriginalUser', 'ShellExec',
             'ShellExecAsOriginalUser', 'ExecAndLogOutput', 'ExecAndCaptureOutput', 'CreateOleObject', 'GetActiveOleObject', 'external',
             'RegDeleteKeyIncludingSubkeys', 'RegDeleteKeyIfEmpty', 'RegDeleteValue', 'SaveStringToFile', 'SaveStringsToFile',
             'SaveStringsToUTF8File', 'SaveStringsToUTF8FileWithoutBOM', 'fmCreate', 'UnloadDLL', 'DeleteIniSection', 'DeleteIniEntry',
             'RegWriteStringValue', 'RegWriteExpandStringValue', 'RegWriteMultiStringValue', 'RegWriteDWordValue', 'RegWriteBinaryValue',
             'CreateDir', 'ForceDirectories', 'FileCopy', 'CopyFile', 'DownloadTemporaryFile', 'SetIniString', 'CreateShellLink'
$codePattern = '(?i)(?<![A-Za-z0-9_])(' + ($codeWords -join '|') + ')(?![A-Za-z0-9_])'
$plainTail = '^(\\[A-Za-z0-9_][A-Za-z0-9 ._-]*)*$'   # folder and file names after a fixed root: nothing that is expanded later

if (-not (Test-Path -LiteralPath $Script -PathType Leaf)) { Write-Host "check-installer-safety: no such file: $Script" -ForegroundColor Red; exit 1 }
$main = (Resolve-Path -LiteralPath $Script).Path
$folder = Split-Path -Parent $main
$problems = [Collections.Generic.List[string]]::new()
$functions = @{}
$script:lineCount = 0
$script:registryReads = 0

# A fixed root followed by plain names
function Test-OwnPath([string] $value, [string] $root) {
    if (-not $value.StartsWith($root, [StringComparison]::Ordinal)) { return $false }
    return ($value.Substring($root.Length) -cmatch $plainTail) -and -not $value.Contains('..')
}
# 'Key: "value"; Key: words' -> the values by key (lower case), or $null when the line is anything else
function Read-Parameters([string] $text) {
    $result = [ordered]@{}
    $rest = $text
    while ($rest.Trim() -ne '') {
        $m = [regex]::Match($rest, '^\s*([A-Za-z]+)\s*:\s*(?:"([^"]*)"|([^";]*?))\s*(?:;(.*))?$')
        if (-not $m.Success) { return $null }
        $key = $m.Groups[1].Value.ToLowerInvariant()
        if ($result.Contains($key)) { return $null }
        $result[$key] = if ($m.Groups[2].Success) { $m.Groups[2].Value } else { $m.Groups[3].Value.Trim() }
        $rest = $m.Groups[4].Value
    }
    return $result
}
function Test-Words([string] $value, [string[]] $allowed) {
    foreach ($word in @($value -split '\s+' | Where-Object { $_ })) { if ($allowed -cnotcontains $word) { return $false } }
    return $true
}
# One line of [Code]: only known names, // comments, and no constant in a string but the three known paths
function Test-CodeLine([string] $at, [string] $text, [string] $part) {
    if ($text -match $codePattern) { $problems.Add("$at : [Code] must not delete, rename, truncate or run anything ($($Matches[1])): $text") }
    $code = [Text.StringBuilder]::new()
    $strings = [Collections.Generic.List[string]]::new()
    $i = 0
    while ($i -lt $text.Length) {
        $c = $text[$i]
        if ($c -eq "'") {
            $end = $i + 1
            $value = [Text.StringBuilder]::new()
            $closed = $false
            while ($end -lt $text.Length) {
                if ($text[$end] -eq "'") {
                    if ($end + 1 -lt $text.Length -and $text[$end + 1] -eq "'") { [void] $value.Append("'"); $end += 2; continue }
                    $closed = $true
                    break
                }
                [void] $value.Append($text[$end]); $end++
            }
            if (-not $closed) { $problems.Add("$at : [Code] has a string that does not end on its line: $text"); return }
            $strings.Add($value.ToString()); [void] $code.Append(' '); $i = $end + 1
            continue
        }
        if ($c -eq '/' -and $i + 1 -lt $text.Length -and $text[$i + 1] -eq '/') { break }
        [void] $code.Append($c); $i++
    }
    $plain = $code.ToString()
    if ($plain -match '[{}#@^$]' -or $plain.Contains('(*')) { $problems.Add("$at : [Code] may use // comments only, and no character codes, pointers or hexadecimal numbers: $text") }
    foreach ($name in [regex]::Matches($plain, '[A-Za-z_][A-Za-z0-9_]*')) {
        if ($codeNames -notcontains $name.Value.ToLowerInvariant()) { $problems.Add("$at : [Code] uses '$($name.Value)', which is not in the list of what the installer code may use: $text") }
    }
    foreach ($value in $strings) {
        if ($value.Contains('{') -and $codeConstantStrings -cnotcontains $value) { $problems.Add("$at : [Code] has a string with a constant that is not one of the fixed paths: '$value'") }
    }
    # The registry: read once, the one value Setup wrote for this product, from the 64-bit view of this machine
    if ($plain -match '(?i)regquerystringvalue') {
        if ($plain -notmatch '(?i)^\s*if\s+not\s+RegQueryStringValue\s*\(\s*HKLM\s*,\s*,\s*,\s*Result\s*\)\s*then\s*$' -or $strings.Count -ne 2 -or $strings[0] -cne $codeRegistryStrings[0] -or $strings[1] -cne $codeRegistryStrings[1]) {
            $problems.Add("$at : [Code] may read one registry value only, the folder of this product's own installation ($uninstallKey, 'Inno Setup: App Path'): $text")
        }
        $script:registryReads++
    }
    if ($plain -match '(?i)^\s*(?:function|procedure)\s+([A-Za-z0-9_]+)') {
        $name = $Matches[1].ToLowerInvariant()
        if ($functions.ContainsKey($name)) { $problems.Add("$at : [Code] defines $($Matches[1]) twice") }
        elseif ($codeFunctions[$part] -notcontains $name) { $problems.Add("$at : [Code] defines $($Matches[1]), which does not belong in this file") }
        $functions[$name] = $part
    }
}
# The included guard: [Code] only, no sections, no preprocessor lines
function Test-GuardFile([string] $path) {
    $number = 0
    $calls = [Collections.Generic.List[string]]::new()
    $all = [IO.File]::ReadAllLines($path)
    foreach ($raw in $all) { if ($guardCalls -ccontains $raw.Trim()) { $calls.Add($raw.Trim()) } }
    if (($calls -join '|') -cne ($guardCalls -join '|')) { $problems.Add("$(Split-Path -Leaf $path) : PrepareToInstall must ask every guard, once and in this order: $($guardCalls -join ' / ')") }
    foreach ($file in $runtimeFiles) {
        if (@($all | Where-Object { $_.Contains("RuntimeFileUnusable('$file')") }).Count -ne 1) { $problems.Add("$(Split-Path -Leaf $path) : the runtime guard must look at $file, once") }
    }
    foreach ($raw in $all) {
        $number++; $script:lineCount++
        $text = $raw.Trim()
        $at = '{0}:{1}' -f (Split-Path -Leaf $path), $number
        if ($text -eq '') { continue }
        if ($text.StartsWith('#') -or $text -match '^\[.*\]$') { $problems.Add("$at : the included file may hold code only, no preprocessor line and no section: $text"); continue }
        if ($text.Contains('{#')) { $problems.Add("$at : the included file may not use {#...}: $text"); continue }
        Test-CodeLine $at $text 'guard'
    }
}

$section = ''
$setup = @{}
$defined = @{}
$pending = $null        # the #ifndef that is open: its name, and whether its one line has been seen
$guardIncluded = 0
$number = 0
foreach ($raw in [IO.File]::ReadAllLines($main)) {
    $number++; $script:lineCount++
    $text = $raw.Trim()
    $at = '{0}:{1}' -f (Split-Path -Leaf $main), $number
    if ($text -eq '') { continue }

    # ---- preprocessor lines: the few forms the script has, nothing that is evaluated ----
    if ($text.StartsWith('#')) {
        if ($text -cmatch '^#ifndef ([A-Za-z]+)$' -and $passedNames -ccontains $Matches[1] -and $null -eq $pending -and $section -eq '') { $pending = @{ Name = $Matches[1]; Seen = $false } }
        elseif ($text -cmatch '^#error [A-Za-z0-9 :._\\-]+$' -and $null -ne $pending -and -not $pending.Seen -and $pending.Name -cne 'VersionLabel') { $pending.Seen = $true }
        elseif ($text -ceq '#define VersionLabel AppVersion' -and $null -ne $pending -and -not $pending.Seen -and $pending.Name -ceq 'VersionLabel') { $pending.Seen = $true }
        elseif ($text -ceq '#endif' -and $null -ne $pending -and $pending.Seen) { $pending = $null }
        elseif ($text -ceq ('#define AppName "' + $appName + '"') -and $null -eq $pending -and $section -eq '' -and -not $defined.ContainsKey('AppName')) { $defined['AppName'] = $true }
        elseif ($text -ceq ('#define BundleName "' + $bundleName + '"') -and $null -eq $pending -and $section -eq '' -and -not $defined.ContainsKey('BundleName')) { $defined['BundleName'] = $true }
        elseif ($text -ceq ('#include "' + $guardFile + '"') -and $null -eq $pending -and $section -eq 'code' -and $guardIncluded -eq 0) {
            $guardIncluded = 1
            $target = Join-Path $folder $guardFile
            if (Test-Path -LiteralPath $target -PathType Leaf) { Test-GuardFile $target } else { $problems.Add("$at : #include of a missing file: $guardFile") }
        }
        else { $problems.Add("$at : the preprocessor line is not one of the lines this installer has (or it is in another place, or twice): $text") }
        continue
    }
    if ($null -ne $pending) { $problems.Add("$at : between #ifndef and #endif there is one #error (or the default of VersionLabel), nothing else: $text"); continue }
    foreach ($use in [regex]::Matches($text, '\{#([^}]*)\}?')) {
        if ($knownNames -cnotcontains $use.Groups[1].Value -or -not $use.Value.EndsWith('}')) { $problems.Add("$at : {#...} must be one of the names of this script, as a plain name: $text") }
    }

    if ($section -ne 'code' -and $text.StartsWith(';')) { continue }
    if ($text -match '^\[(.*)\]$') {
        $section = $Matches[1].Trim().ToLowerInvariant()
        if ($section -in 'installdelete', 'uninstalldelete') { $problems.Add("$at : the section [$($Matches[1])] is not allowed: this installer deletes nothing by name (see the description of this check)") }
        elseif ($section -notin 'setup', 'languages', 'custommessages', 'dirs', 'files', 'code') { $problems.Add("$at : the section [$($Matches[1])] is not allowed") }
        continue
    }
    switch ($section) {
        'setup' {
            if ($text -notmatch '^([A-Za-z0-9]+)\s*=(.*)$') { $problems.Add("$at : [Setup] has a line that is not Key=Value: $text"); break }
            $key = @($setupExpected.Keys | Where-Object { $_ -ieq $Matches[1] })
            if ($key.Count -ne 1) { $problems.Add("$at : [Setup] $($Matches[1]) is not one of the settings of this installer: $text"); break }
            if ($setup.ContainsKey($key[0])) { $problems.Add("$at : [Setup] $($key[0]) is set twice") }
            $setup[$key[0]] = $true
            if ($Matches[2].Trim() -cne $setupExpected[$key[0]]) { $problems.Add("$at : [Setup] $($key[0]) must be $($setupExpected[$key[0]]): $text") }
        }
        'languages' {
            $p = Read-Parameters $text
            if ($null -eq $p -or $p.Count -ne 2 -or -not $p.Contains('name') -or -not $p.Contains('messagesfile') -or -not $languages.ContainsKey($p['name']) -or $languages[$p['name']] -cne $p['messagesfile']) {
                $problems.Add("$at : [Languages] has an entry this installer does not have: $text")
            }
        }
        'custommessages' {
            if ($text -cnotmatch '^([a-z]+)\.([A-Za-z]+)=' -or -not $languages.ContainsKey($Matches[1]) -or $messages -cnotcontains $Matches[2]) { $problems.Add("$at : [CustomMessages] has a message this installer does not have: $text") }
        }
        'dirs' {
            $p = Read-Parameters $text
            if ($null -eq $p -or -not $p.Contains('name') -or @($p.Keys | Where-Object { $_ -notin 'name', 'attribs' }).Count -gt 0) { $problems.Add("$at : [Dirs] takes Name and Attribs only: $text"); break }
            if (-not (Test-OwnPath $p['name'] $bundleRoot) -and -not (Test-OwnPath $p['name'] $appRoot)) { $problems.Add("$at : [Dirs] must name this product's bundle folder or {app}, followed by plain names only: $text") }
            if ($p.Contains('attribs') -and -not (Test-Words $p['attribs'] $attributes)) { $problems.Add("$at : [Dirs] Attribs may be system only: $text") }
        }
        'files' {
            $p = Read-Parameters $text
            if ($null -eq $p -or -not $p.Contains('source') -or -not $p.Contains('destdir') -or @($p.Keys | Where-Object { $_ -notin 'source', 'destdir', 'flags', 'attribs' }).Count -gt 0) {
                $problems.Add("$at : [Files] takes Source, DestDir, Flags and Attribs only: $text"); break
            }
            $source = [regex]::Match($p['source'], '^\{#(BundleDir|DocsDir)\}(.*?)(\\\*)?$')
            if (-not $source.Success -or $source.Groups[2].Value -cnotmatch $plainTail -or $p['source'].Contains('..')) { $problems.Add("$at : [Files] Source must be a file or a folder (\*) of {#BundleDir} or {#DocsDir}: $text"); break }
            $root = if ($source.Groups[1].Value -ceq 'BundleDir') { $bundleRoot } else { $appRoot }
            if (-not (Test-OwnPath $p['destdir'] $root)) { $problems.Add("$at : [Files] must install the bundle into $bundleRoot and the documents into $appRoot, followed by plain names only: $text") }
            if ($p.Contains('flags') -and -not (Test-Words $p['flags'] $fileFlags)) { $problems.Add("$at : [Files] Flags may be $($fileFlags -join ', ') only (nothing is deleted or replaced at the next restart): $text") }
            if ($p.Contains('attribs') -and -not (Test-Words $p['attribs'] $attributes)) { $problems.Add("$at : [Files] Attribs may be system only: $text") }
        }
        'code' { Test-CodeLine $at $text 'main' }
        '' { if (-not $text.StartsWith(';')) { $problems.Add("$at : a line before the first section: $text") } }
    }
}

if ($null -ne $pending) { $problems.Add("#ifndef $($pending.Name) is not closed") }
foreach ($key in $setupExpected.Keys) { if (-not $setup.ContainsKey($key)) { $problems.Add("[Setup] $key is missing (it must be $($setupExpected[$key]))") } }
foreach ($name in 'AppName', 'BundleName') { if (-not $defined.ContainsKey($name)) { $problems.Add("$name is not defined as this product's name, before the first section") } }
if ($script:registryReads -ne 1) { $problems.Add("[Code] must read the registry exactly once (the folder of this product's own installation), found $($script:registryReads)") }
if ($guardIncluded -ne 1) { $problems.Add("the in-use guard is missing (#include ""$guardFile"" in [Code])") }
foreach ($part in $codeFunctions.Keys) {
    foreach ($name in $codeFunctions[$part]) { if (-not $functions.ContainsKey($name) -or $functions[$name] -ne $part) { $problems.Add("[Code] the function $name of the guard is missing") } }
}

if ($problems.Count -gt 0) {
    foreach ($problem in $problems) { Write-Host "check-installer-safety: $problem" -ForegroundColor Red }
    Write-Host "check-installer-safety: REFUSED ($($problems.Count) problem(s)) $(Split-Path -Leaf $main)" -ForegroundColor Red
    exit 1
}
Write-Host "check-installer-safety: OK ($($script:lineCount) lines of 2 file(s))"
exit 0
