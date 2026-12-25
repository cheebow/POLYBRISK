<#
.SYNOPSIS
    Runs the automatic Windows checks of POLYBRISK that need no audio device, no DAW and no user data (M11.1-4c).

.DESCRIPTION
    Uses the programs already built in the build folder (scripts/build-win.ps1 -Tests ... -Target polybrisk_verify,...);
    it builds nothing. Every run works in a new folder under <BuildDir>-verify and sets TMP/TEMP there. The preset
    folder of each check is passed to the program explicitly; the user's real preset folder is never used, and the
    Standalone application (which would use the real settings) is never started.

      -Level Quick      sound of all factory presets + save in one process, load in another      (about 1 minute)
      -Level Standard   Quick + all tests (polybrisk_tests) + parameter and state dumps (polybrisk_qa)
      -Level Deep       Standard + per-sample hashes at several rates and block sizes, tempo, restore (polybrisk_qa)

    Results go to -Out (default: <BuildDir>-verify\<time>\results). The exit code is 0 only if every step passed.
    The user's data is compared before and after (the settings of the Standalone and the list of installed VST3).

.EXAMPLE
    pwsh -File scripts\verify-win.ps1 -Level Quick
#>
[CmdletBinding()]
param(
    [ValidateSet('Quick', 'Standard', 'Deep')] [string] $Level = 'Quick',
    [string] $BuildDir = 'build\w',
    [string] $Config = 'Release',
    [string] $Out = ''
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
$build = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $repo $BuildDir }
$run = Join-Path ($build + '-verify') (Get-Date -Format 'yyyyMMdd-HHmmss')
$results = if ($Out) { $Out } else { Join-Path $run 'results' }
$temp = Join-Path $run 'tmp'
New-Item -ItemType Directory -Force -Path $results, $temp | Out-Null
$env:TMP = $temp; $env:TEMP = $temp; $env:POLYBRISK_TEST_TEMP_DIR = $temp

function Tool([string] $Name) {
    $path = Join-Path $build ($Name + '_artefacts\' + $Config + '\' + $Name + '.exe')
    if (-not (Test-Path -LiteralPath $path)) { throw "$Name is not built ($path). Build it first: scripts\build-win.ps1 -Tests -Target $Name" }
    $path
}

# The user's data that a mistake could touch: listed (names, sizes, times, hashes) before and after.
function Get-UserDataState {
    $lines = @()
    foreach ($folder in @((Join-Path $env:APPDATA 'CHEEBOW'), (Join-Path $env:APPDATA 'POLYBRISK'), (Join-Path $env:APPDATA 'POLYBRISK Dev'),
                          (Join-Path $env:APPDATA 'Application Support'), (Join-Path $env:CommonProgramFiles 'VST3'))) {
        if (Test-Path -LiteralPath $folder) {
            Get-ChildItem -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue | Sort-Object FullName | ForEach-Object {
                $hash = if (-not $_.PSIsContainer -and $_.Length -lt 64MB) { (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash } else { '' }
                $lines += '{0}|{1}|{2:o}|{3}' -f $_.FullName, $(if ($_.PSIsContainer) { 'dir' } else { $_.Length }), $_.LastWriteTimeUtc, $hash
            }
        } else { $lines += "$folder|absent" }
    }
    $lines
}

$steps = @()
function Step([string] $Name, [string] $Exe, [string[]] $Arguments, [string] $Log) {
    $started = Get-Date
    & $Exe @Arguments *> (Join-Path $results $Log)
    $code = $LASTEXITCODE
    $text = @(Get-Content -LiteralPath (Join-Path $results $Log) -Encoding utf8)
    $fail = @($text | Where-Object { $_ -match '^FAIL |^!!! ' }).Count
    $pass = @($text | Where-Object { $_ -match '^PASS ' }).Count
    $ok = ($code -eq 0) -and ($fail -eq 0)
    $seconds = [int] ((Get-Date) - $started).TotalSeconds
    $script:steps += [pscustomobject] @{ step = $Name; ok = $ok; exit = $code; pass = $pass; fail = $fail; seconds = $seconds; log = $Log }
    Write-Host ('{0,-4} {1}  (exit {2}, {3} s, {4})' -f $(if ($ok) { 'ok' } else { 'FAIL' }), $Name, $code, $seconds, $Log) -ForegroundColor $(if ($ok) { 'Green' } else { 'Red' })
}

$before = Get-UserDataState
$verify = Tool 'polybrisk_verify'

Step 'sound: all factory presets and representative checks' $verify @('audio') 'audio.txt'
$root = Join-Path $run '保存 テスト\root'   # a folder name with Japanese characters and a space
$record = Join-Path $run 'record.json'
Step 'presets: save, overwrite, settings, export (process 1)' $verify @('save', $root, $record) 'persist-save.txt'
Step 'presets: list, load, compare, import (process 2)' $verify @('load', $root, $record) 'persist-load.txt'

if ($Level -in 'Standard', 'Deep') {
    Step 'all tests (polybrisk_tests)' (Tool 'polybrisk_tests') @() 'tests.txt'
    $qa = Tool 'polybrisk_qa'
    Step 'parameters (polybrisk_qa params)' $qa @('params') 'qa-params.txt'
    Step 'states of all factory presets (polybrisk_qa states)' $qa @('states') 'qa-states.txt'
}
if ($Level -eq 'Deep') {
    $qa = Tool 'polybrisk_qa'
    foreach ($mode in 'audio', 'tempo', 'restore', 'restoredetail') { Step "polybrisk_qa $mode" $qa @($mode) "qa-$mode.txt" }
}

$after = Get-UserDataState
$same = -not (Compare-Object $before $after)
$before | Set-Content -LiteralPath (Join-Path $results 'userdata-before.txt') -Encoding utf8
$after | Set-Content -LiteralPath (Join-Path $results 'userdata-after.txt') -Encoding utf8
Write-Host ('{0,-4} the user''s data and the installed plug-ins are unchanged' -f $(if ($same) { 'ok' } else { 'FAIL' })) -ForegroundColor $(if ($same) { 'Green' } else { 'Red' })

$allPassed = $same -and (@($steps | Where-Object { -not $_.ok }).Count -eq 0)
[pscustomobject] @{ level = $Level; steps = $steps; userDataUnchanged = $same; allPassed = $allPassed } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $results 'summary.json') -Encoding utf8
Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
Write-Host "results: $results"
if (-not $allPassed) { exit 1 }
