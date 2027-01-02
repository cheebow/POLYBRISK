<#
.SYNOPSIS
    Runs the automatic Windows checks of POLYBRISK that need no audio device, no DAW and no user data (M11.1-4c, 4d).

.DESCRIPTION
    Uses the programs already built in the build folder (scripts/build-win.ps1 -Tests ... -Target polybrisk_verify,...);
    it builds nothing. Every run works in a new folder under <BuildDir>-verify and sets TMP/TEMP there. The preset
    folder of each check is passed to the program explicitly, and the Standalone application (which would use the
    real settings) is never started.

      -Level Quick      sound of all factory presets + save in one process, load in another      (about 1 minute)
      -Level Standard   Quick + all tests (polybrisk_tests) + parameter and state dumps (polybrisk_qa)
                        + pluginval at strictness 5 on the built VST3
      -Level Deep       Standard + per-sample hashes at several rates and block sizes, tempo, restore (polybrisk_qa)
                        with pluginval at strictness 10 instead of 5
      -OnlyPluginval    only the pluginval step (strictness 5; 10 with -Level Deep; or -PluginvalStrictness)

    pluginval loads the built VST3 itself, as a host does. It is an external tool and is not part of this
    repository. It is looked for in this order: -PluginvalPath, the environment variable PLUGINVAL, and the
    series' tools folder next to the product folder (..\_tools\pluginval\<version>\pluginval.exe, or ..\..\_tools
    for a work tree in ..\_work). The version must be the one named by -PluginvalVersion, so that Windows and
    macOS check with the same tool. If pluginval or the VST3 is missing, the step fails: Standard and Deep never
    pass without it.

    The plug-in inside pluginval uses the user's real preset folder (a host cannot redirect it). It only reads
    there: files are written by the Save, Rename, Delete, Import, Favourite and Performance Lock controls of the
    editor only, and pluginval does not operate them. The user's data is listed before and after every run
    (names, sizes, times, hashes); a difference fails the run. That detects a change; it does not prevent one.

    Results go to -Out (default: <BuildDir>-verify\<time>\results). The exit code is 0 only if every step passed.

.PARAMETER Vst3Path
    The VST3 bundle to check with pluginval. Default: the only *.vst3 bundle in
    <BuildDir>\PolyBrisk_artefacts\<Config>\VST3. A bundle in the system's VST3 folder is refused.

.PARAMETER PluginvalSkipGui
    Leaves out the tests that open the editor (--skip-gui-tests). The summary records that the editor was not tested.

.PARAMETER PluginvalTimeoutSec
    The watch of this script: after this time the pluginval process started here (and its children) is stopped and
    the step fails. pluginval's own timeout (no output for 30 s) is separate and is left at its default.

.PARAMETER PluginvalSeed
    Passed as --random-seed, to repeat a run. Without it pluginval chooses a seed; the summary records it.

.EXAMPLE
    pwsh -File scripts\verify-win.ps1 -Level Quick
.EXAMPLE
    pwsh -File scripts\verify-win.ps1 -Level Standard
.EXAMPLE
    pwsh -File scripts\verify-win.ps1 -OnlyPluginval -Vst3Path "<a build>\PolyBrisk_artefacts\Release\VST3\POLYBRISK Dev.vst3"
#>
[CmdletBinding()]
param(
    [ValidateSet('Quick', 'Standard', 'Deep')] [string] $Level = 'Quick',
    [string] $BuildDir = 'build\w',
    [string] $Config = 'Release',
    [string] $Out = '',
    [switch] $OnlyPluginval,
    [string] $PluginvalPath = '',
    [string] $PluginvalVersion = '1.0.4',
    [string] $Vst3Path = '',
    [ValidateRange(0, 10)] [int] $PluginvalStrictness = 0,
    [switch] $PluginvalSkipGui,
    [ValidateRange(1, 86400)] [int] $PluginvalTimeoutSec = 1800,
    [string] $PluginvalSeed = ''
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
$build = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $repo $BuildDir }
$run = Join-Path ($build + '-verify') (Get-Date -Format 'yyyyMMdd-HHmmss')
$results = if ($Out) { $Out } else { Join-Path $run 'results' }
$temp = Join-Path $run 'tmp'
New-Item -ItemType Directory -Force -Path $results, $temp | Out-Null
$results = (Resolve-Path -LiteralPath $results).Path
$env:TMP = $temp; $env:TEMP = $temp; $env:POLYBRISK_TEST_TEMP_DIR = $temp

function Tool([string] $Name) {
    $path = Join-Path $build ($Name + '_artefacts\' + $Config + '\' + $Name + '.exe')
    if (-not (Test-Path -LiteralPath $path)) { throw "$Name is not built ($path). Build it first: scripts\build-win.ps1 -Tests -Target $Name" }
    $path
}

function Get-FolderState([string[]] $Folders) {
    $lines = @()
    foreach ($folder in $Folders) {
        if (Test-Path -LiteralPath $folder) {
            Get-ChildItem -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue | Sort-Object FullName | ForEach-Object {
                $hash = if (-not $_.PSIsContainer -and $_.Length -lt 64MB) { (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash } else { '' }
                $lines += '{0}|{1}|{2:o}|{3}' -f $_.FullName, $(if ($_.PSIsContainer) { 'dir' } else { $_.Length }), $_.LastWriteTimeUtc, $hash
            }
        } else { $lines += "$folder|absent" }
    }
    $lines
}

# The user's data that a mistake could touch: listed (names, sizes, times, hashes) before and after.
function Get-UserDataState {
    Get-FolderState @((Join-Path $env:APPDATA 'CHEEBOW'), (Join-Path $env:APPDATA 'POLYBRISK'), (Join-Path $env:APPDATA 'POLYBRISK Dev'),
                      (Join-Path $env:APPDATA 'Application Support'), (Join-Path $env:CommonProgramFiles 'VST3'))
}

# What pluginval keeps for itself (settings, logs outside the run folder). Recorded apart from the user's data.
function Get-PluginvalOwnState {
    Get-FolderState @((Join-Path $env:APPDATA 'pluginval'), (Join-Path $env:LOCALAPPDATA 'pluginval'))
}

$steps = @()
function Add-Step([string] $Name, [bool] $Ok, $Code, [int] $Pass, [int] $Fail, [int] $Seconds, [string] $Log) {
    $script:steps += [pscustomobject] @{ step = $Name; ok = $Ok; exit = $Code; pass = $Pass; fail = $Fail; seconds = $Seconds; log = $Log }
    Write-Host ('{0,-4} {1}  (exit {2}, {3} s, {4})' -f $(if ($Ok) { 'ok' } else { 'FAIL' }), $Name, $Code, $Seconds, $Log) -ForegroundColor $(if ($Ok) { 'Green' } else { 'Red' })
}

function Step([string] $Name, [string] $Exe, [string[]] $Arguments, [string] $Log) {
    $started = Get-Date
    & $Exe @Arguments *> (Join-Path $results $Log)
    $code = $LASTEXITCODE
    $text = @(Get-Content -LiteralPath (Join-Path $results $Log) -Encoding utf8)
    $fail = @($text | Where-Object { $_ -match '^FAIL |^!!! ' }).Count
    $pass = @($text | Where-Object { $_ -match '^PASS ' }).Count
    Add-Step $Name (($code -eq 0) -and ($fail -eq 0)) $code $pass $fail ([int] ((Get-Date) - $started).TotalSeconds) $Log
}

# Starts a program with each argument passed as it is (spaces, non-ASCII), keeps its output, and stops it (with
# its children, and nothing else) when it runs longer than the limit.
function Invoke-Watched([string] $Exe, [string[]] $Arguments, [string] $WorkDir, [int] $TimeoutSec, [string] $StdOut, [string] $StdErr) {
    $info = [Diagnostics.ProcessStartInfo]::new($Exe)
    foreach ($a in $Arguments) { $info.ArgumentList.Add($a) }
    $info.WorkingDirectory = $WorkDir
    $info.UseShellExecute = $false
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.CreateNoWindow = $false
    $process = [Diagnostics.Process]::Start($info)
    $out = $process.StandardOutput.ReadToEndAsync()
    $err = $process.StandardError.ReadToEndAsync()
    $timedOut = -not $process.WaitForExit($TimeoutSec * 1000)
    if ($timedOut) {
        & taskkill.exe /PID $process.Id /T /F *> $null
        [void] $process.WaitForExit(10000)
    }
    [void] [Threading.Tasks.Task]::WaitAll(@($out, $err), 10000)
    $(if ($out.IsCompleted) { $out.Result } else { '' }) | Set-Content -LiteralPath $StdOut -Encoding utf8 -NoNewline
    $(if ($err.IsCompleted) { $err.Result } else { '' }) | Set-Content -LiteralPath $StdErr -Encoding utf8 -NoNewline
    [pscustomobject] @{ timedOut = $timedOut; exit = $(if ($timedOut) { $null } else { $process.ExitCode }) }
}

function Find-Pluginval {
    if ($PluginvalPath) { return [pscustomobject] @{ path = $PluginvalPath; from = '-PluginvalPath' } }
    if ($env:PLUGINVAL) { return [pscustomobject] @{ path = $env:PLUGINVAL; from = 'PLUGINVAL' } }
    # Next to the product, or one folder further up (a work tree in ..\_work\<name>)
    $parent = Split-Path -Parent $repo
    $candidates = @($parent, (Split-Path -Parent $parent)) | Where-Object { $_ } |
        ForEach-Object { Join-Path $_ "_tools\pluginval\$PluginvalVersion\pluginval.exe" }
    $existing = @($candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf })
    [pscustomobject] @{ path = $(if ($existing.Count) { $existing[0] } else { @($candidates)[0] }); from = 'series tools folder' }
}

function Find-Vst3 {
    if ($Vst3Path) { return $Vst3Path }
    $folder = Join-Path $build ('PolyBrisk_artefacts\' + $Config + '\VST3')
    $bundles = @(Get-ChildItem -LiteralPath $folder -Directory -Filter '*.vst3' -ErrorAction SilentlyContinue)
    if ($bundles.Count -eq 1) { return $bundles[0].FullName }
    $folder + '\<one bundle expected, found ' + $bundles.Count + '>'
}

$pluginvalRecord = $null
function Step-Pluginval([int] $Strictness) {
    $name = "pluginval strictness $Strictness on the built VST3" + $(if ($PluginvalSkipGui) { ' (no editor tests)' } else { '' })
    $folder = Join-Path $results 'pluginval'
    New-Item -ItemType Directory -Force -Path $folder | Out-Null
    $log = 'pluginval\stdout.txt'
    $started = Get-Date
    $reasons = @()
    $record = [ordered] @{ ok = $false; version = $null; expectedVersion = $PluginvalVersion; pluginval = $null; pluginvalFoundBy = $null; pluginvalSha256 = $null
                           target = $null; targetBinary = $null; targetSha256 = $null; plugin = $null; strictness = $Strictness
                           guiTestsRequested = (-not $PluginvalSkipGui); guiTestsRun = $false; randomSeed = $null
                           testsStarted = 0; testsCompleted = 0; tests = @(); skippedByPluginval = @(); failures = 0; timedOut = $false; timeoutSec = $PluginvalTimeoutSec
                           exit = $null; seconds = 0; reasons = @(); logFolder = $folder }

    $found = Find-Pluginval
    $record.pluginval = $found.path; $record.pluginvalFoundBy = $found.from
    $bundle = Find-Vst3
    $record.target = $bundle
    if (-not (Test-Path -LiteralPath $found.path -PathType Leaf)) { $reasons += "pluginval was not found ($($found.from): $($found.path))" }
    $binary = $null
    if (-not (Test-Path -LiteralPath $bundle -PathType Container)) { $reasons += "the VST3 bundle was not found ($bundle)" }
    else {
        $bundle = (Resolve-Path -LiteralPath $bundle).Path
        $record.target = $bundle
        $installed = Join-Path $env:CommonProgramFiles 'VST3'
        if ($bundle.StartsWith($installed, [StringComparison]::OrdinalIgnoreCase)) { $reasons += 'the VST3 is an installed one; only a built one is checked' }
        $inner = @(Get-ChildItem -LiteralPath (Join-Path $bundle 'Contents\x86_64-win') -File -Filter '*.vst3' -ErrorAction SilentlyContinue)
        if ($inner.Count -ne 1) { $reasons += 'the bundle does not hold exactly one x64 VST3 binary (Contents\x86_64-win\*.vst3)' }
        else { $binary = $inner[0].FullName; $record.targetBinary = $binary; $record.targetSha256 = (Get-FileHash -LiteralPath $binary -Algorithm SHA256).Hash.ToLowerInvariant() }
    }

    if ($reasons.Count -eq 0) {
        $record.pluginvalSha256 = (Get-FileHash -LiteralPath $found.path -Algorithm SHA256).Hash.ToLowerInvariant()
        $v = Invoke-Watched $found.path @('--version') $folder 60 (Join-Path $folder 'version.txt') (Join-Path $folder 'version-stderr.txt')
        $versionText = (Get-Content -LiteralPath (Join-Path $folder 'version.txt') -Raw -Encoding utf8)
        if ($versionText -match 'pluginval\s*-\s*(\S+)') { $record.version = $Matches[1] }
        if ($v.timedOut -or $v.exit -ne 0 -or -not $record.version) { $reasons += 'pluginval --version did not answer' }
        elseif ($PluginvalVersion -and $record.version -ne $PluginvalVersion) { $reasons += "pluginval is version $($record.version), expected $PluginvalVersion" }
    }

    if ($reasons.Count -eq 0) {
        $arguments = @('--strictness-level', "$Strictness", '--verbose', '--output-dir', $folder)
        if ($PluginvalSkipGui) { $arguments += '--skip-gui-tests' }
        if ($PluginvalSeed) { $arguments += @('--random-seed', $PluginvalSeed) }
        $arguments += @('--validate', $bundle)
        ($arguments -join "`n") | Set-Content -LiteralPath (Join-Path $folder 'arguments.txt') -Encoding utf8
        $r = Invoke-Watched $found.path $arguments $folder $PluginvalTimeoutSec (Join-Path $folder 'stdout.txt') (Join-Path $folder 'stderr.txt')
        $record.timedOut = $r.timedOut; $record.exit = $r.exit
        $text = @(Get-Content -LiteralPath (Join-Path $folder 'stdout.txt') -Encoding utf8)
        $startedTests = @($text | Where-Object { $_ -match '^Starting tests in: ' } | ForEach-Object { ($_ -replace '^Starting tests in: (pluginval / )?', '') -replace '\.\.\.$', '' -replace ' located in: .*$', '' })
        $record.testsStarted = $startedTests.Count
        $record.testsCompleted = @($text | Where-Object { $_ -match '^Completed tests in ' }).Count
        $record.tests = $startedTests
        $record.skippedByPluginval = @($text | Where-Object { $_ -match '^INFO: Skipping ' } | ForEach-Object { ($_ -replace '^INFO: Skipping ', '').Trim() } | Select-Object -Unique)
        $record.failures = @($text | Where-Object { $_ -match '^!!! |\*\*\* FAILED' }).Count
        $record.guiTestsRun = @($startedTests | Where-Object { $_ -match '^Editor' }).Count -gt 0
        $seed = @($text | Where-Object { $_ -match '^Random seed: ' }) | Select-Object -First 1
        if ($seed) { $record.randomSeed = ($seed -replace '^Random seed: ', '').Trim() }
        $pluginLine = @($text | Where-Object { $_ -match '^Testing plugin: ' }) | Select-Object -First 1
        if ($pluginLine) { $record.plugin = ($pluginLine -replace '^Testing plugin: ', '').Trim() }
        $foundLine = @($text | Where-Object { $_ -match '^Num plugins found: ' }) | Select-Object -First 1
        $numFound = if ($foundLine) { [int] (($foundLine -replace '^Num plugins found: ', '').Trim()) } else { 0 }
        $last = @($text | Where-Object { $_.Trim() }) | Select-Object -Last 1

        if ($r.timedOut) { $reasons += "stopped after $PluginvalTimeoutSec s (the watch of this script)" }
        elseif ($r.exit -ne 0) { $reasons += "exit code $($r.exit)" }
        if ($numFound -lt 1) { $reasons += 'pluginval found no plug-in in the bundle' }
        if ($record.testsStarted -lt 5) { $reasons += "only $($record.testsStarted) tests started: not a real run" }
        if ($record.testsStarted -ne $record.testsCompleted) { $reasons += "$($record.testsStarted) tests started but $($record.testsCompleted) completed" }
        if ($record.failures -gt 0) { $reasons += "$($record.failures) failure lines in the log" }
        if ($last -ne 'SUCCESS') { $reasons += 'the log does not end with SUCCESS' }
        if (@($text | Where-Object { $_ -match "Strictness level: $Strictness\s*$" }).Count -eq 0) { $reasons += 'the log does not confirm the strictness level' }
        if ((-not $PluginvalSkipGui) -and (-not $record.guiTestsRun)) { $reasons += 'the editor tests were asked for but did not run' }
    }

    $record.seconds = [int] ((Get-Date) - $started).TotalSeconds
    $record.reasons = $reasons
    $record.ok = ($reasons.Count -eq 0)
    $script:pluginvalRecord = [pscustomobject] $record
    Add-Step $name $record.ok $record.exit $record.testsCompleted $record.failures $record.seconds $log
    foreach ($reason in $reasons) { Write-Host "     $reason" -ForegroundColor Red }
}

$before = Get-UserDataState
$ownBefore = Get-PluginvalOwnState
$strictness = if ($PluginvalStrictness -gt 0) { $PluginvalStrictness } elseif ($Level -eq 'Deep') { 10 } else { 5 }

if (-not $OnlyPluginval) {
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
}
if ($OnlyPluginval -or $Level -in 'Standard', 'Deep') { Step-Pluginval $strictness }

$after = Get-UserDataState
$same = -not (Compare-Object $before $after)
$before | Set-Content -LiteralPath (Join-Path $results 'userdata-before.txt') -Encoding utf8
$after | Set-Content -LiteralPath (Join-Path $results 'userdata-after.txt') -Encoding utf8
Write-Host ('{0,-4} the user''s data and the installed plug-ins are unchanged' -f $(if ($same) { 'ok' } else { 'FAIL' })) -ForegroundColor $(if ($same) { 'Green' } else { 'Red' })
$ownSame = -not (Compare-Object $ownBefore (Get-PluginvalOwnState))

$allPassed = $same -and ($steps.Count -gt 0) -and (@($steps | Where-Object { -not $_.ok }).Count -eq 0)
[pscustomobject] @{ level = $Level; onlyPluginval = [bool] $OnlyPluginval; steps = $steps; pluginval = $pluginvalRecord
                    userDataUnchanged = $same; pluginvalOwnFilesUnchanged = $ownSame; allPassed = $allPassed } |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $results 'summary.json') -Encoding utf8
Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
Write-Host "results: $results"
if (-not $allPassed) { exit 1 }
