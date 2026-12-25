<#
.SYNOPSIS
    Checks scripts/verify-win.ps1 itself: the pluginval step must fail when it should (M11.1-4d).

.DESCRIPTION
    Uses a stand-in for pluginval (a small program compiled here with the C# compiler that ships with Windows) and
    an empty stand-in for a VST3 bundle, so no plug-in is loaded and nothing has to crash for real. Everything is
    made in a new folder under <BuildDir>-verify-selftest, in a path with a space and Japanese characters, and that
    folder is removed at the end. The exit code is 0 only if every case behaved as expected.
#>
[CmdletBinding()]
param([string] $BuildDir = 'build\w')
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
$build = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $repo $BuildDir }
$work = Join-Path ($build + '-verify-selftest') ((Get-Date -Format 'yyyyMMdd-HHmmss') + ' 検証 テスト')
New-Item -ItemType Directory -Force -Path $work | Out-Null
$script = Join-Path $PSScriptRoot 'verify-win.ps1'

$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
if (-not (Test-Path -LiteralPath $csc)) { Write-Host ('no C# compiler at ' + $csc + ': the self-test cannot make its stand-in'); exit 2 }
$source = Join-Path $work 'mock.cs'
@'
using System;
using System.IO;
using System.Text;
static class Mock {
    static int Main(string[] args) {
        Console.OutputEncoding = new UTF8Encoding(false);
        string mode = Environment.GetEnvironmentVariable("VERIFY_MOCK_MODE") ?? "good";
        if (args.Length == 1 && args[0] == "--version") { Console.WriteLine("pluginval - " + (mode == "oldversion" ? "0.9.9" : "1.0.4")); return 0; }
        string seen = Environment.GetEnvironmentVariable("VERIFY_MOCK_ARGS");
        if (!string.IsNullOrEmpty(seen)) File.WriteAllLines(seen, args, new UTF8Encoding(false));
        string level = "5";
        for (int i = 0; i + 1 < args.Length; ++i) if (args[i] == "--strictness-level") level = args[i + 1];
        bool gui = Array.IndexOf(args, "--skip-gui-tests") < 0 && mode != "noeditor";
        if (mode == "empty") { Console.WriteLine("SUCCESS"); return 0; }
        Console.WriteLine("Random seed: 0x1234");
        Console.WriteLine("Strictness level: " + level);
        Console.WriteLine("Starting tests in: pluginval / Scan for plugins located in: x...");
        Console.WriteLine("Num plugins found: 1");
        Console.WriteLine("Testing plugin: VST3-Mock-0-0");
        Console.WriteLine("Completed tests in pluginval / Scan for plugins located in: x");
        string[] tests = gui ? new[] { "Open plugin (cold)", "Plugin info", "Editor", "Audio processing", "Plugin state" }
                             : new[] { "Open plugin (cold)", "Plugin info", "Audio processing", "Plugin state", "Automation" };
        for (int i = 0; i < tests.Length; ++i) {
            Console.WriteLine("Starting tests in: pluginval / " + tests[i] + "...");
            if (mode == "hang" && i == 2) { Console.Out.Flush(); System.Threading.Thread.Sleep(600000); }
            if (mode == "crash" && i == 2) { Console.Out.Flush(); Environment.Exit(unchecked((int) 0xC0000005)); }
            if (mode == "fail" && i == 3) Console.WriteLine("!!! Test 1 failed: stand-in failure");
            Console.WriteLine("Completed tests in pluginval / " + tests[i]);
        }
        if (mode == "fail") { Console.WriteLine("FAILURE"); return 1; }
        if (mode == "liar") { Console.WriteLine("!!! Test 2 failed: stand-in failure"); Console.WriteLine("SUCCESS"); return 0; }
        Console.WriteLine("SUCCESS");
        return 0;
    }
}
'@ | Set-Content -LiteralPath $source -Encoding utf8
$mock = Join-Path $work 'pluginval mock.exe'
& $csc /nologo /target:exe ("/out:" + $mock) $source | Out-Null
if (-not (Test-Path -LiteralPath $mock)) { Write-Host 'the stand-in did not compile'; exit 2 }

$bundle = Join-Path $work '音源 バンドル\Mock Dev.vst3'
New-Item -ItemType Directory -Force -Path (Join-Path $bundle 'Contents\x86_64-win') | Out-Null
'not a plug-in' | Set-Content -LiteralPath (Join-Path $bundle 'Contents\x86_64-win\Mock Dev.vst3') -Encoding utf8

$failed = 0
function Case([string] $Name, [string] $Mode, [bool] $ShouldPass, [string] $ReasonPattern, [hashtable] $Extra) {
    $out = Join-Path $work ('out ' + $Name)
    $seen = Join-Path $work ('args ' + $Name + '.txt')
    $env:VERIFY_MOCK_MODE = $Mode; $env:VERIFY_MOCK_ARGS = $seen
    $parameters = @{ OnlyPluginval = $true; PluginvalPath = $mock; Vst3Path = $bundle; Out = $out; BuildDir = $build; PluginvalTimeoutSec = 5 }
    foreach ($key in $Extra.Keys) { $parameters[$key] = $Extra[$key] }
    $arguments = @('-NoProfile', '-File', $script)
    foreach ($key in $parameters.Keys) { if ($parameters[$key] -is [bool]) { if ($parameters[$key]) { $arguments += "-$key" } } else { $arguments += @("-$key", "$($parameters[$key])") } }
    & pwsh @arguments *> (Join-Path $work ('console ' + $Name + '.txt'))
    $code = $LASTEXITCODE
    $problems = @()
    $summaryFile = Join-Path $out 'summary.json'
    if (-not (Test-Path -LiteralPath $summaryFile)) { $problems += 'no summary.json' }
    else {
        $summary = Get-Content -LiteralPath $summaryFile -Raw -Encoding utf8 | ConvertFrom-Json
        if ([bool] $summary.allPassed -ne $ShouldPass) { $problems += "allPassed is $($summary.allPassed)" }
        if (($code -eq 0) -ne $ShouldPass) { $problems += "exit code $code" }
        if ($summary.pluginval.ok -ne $ShouldPass) { $problems += "pluginval.ok is $($summary.pluginval.ok)" }
        if ($ReasonPattern -and -not (@($summary.pluginval.reasons) -match $ReasonPattern)) { $problems += "no reason like '$ReasonPattern' (reasons: $(@($summary.pluginval.reasons) -join '; '))" }
        if ($ShouldPass) {
            if (-not (Test-Path -LiteralPath (Join-Path $out 'pluginval\stdout.txt'))) { $problems += 'no log' }
            $passed = @(Get-Content -LiteralPath $seen -Encoding utf8)
            if ($passed[-1] -ne (Resolve-Path -LiteralPath $bundle).Path) { $problems += "the bundle path did not arrive whole: $($passed[-1])" }
        }
    }
    if ($problems.Count) { $script:failed++; Write-Host ("FAIL {0}: {1}" -f $Name, ($problems -join '; ')) -ForegroundColor Red }
    else { Write-Host ("ok   {0}" -f $Name) -ForegroundColor Green }
}

Case 'complete run passes (path with a space and Japanese)' 'good' $true '' @{}
Case 'complete run without editor tests passes and says so' 'good' $true '' @{ PluginvalSkipGui = $true }
Case 'strictness 10 is passed on' 'good' $true '' @{ Level = 'Deep' }
Case 'a failing test fails' 'fail' $false 'exit code 1' @{}
Case 'exit 0 with a failure line fails' 'liar' $false 'failure lines' @{}
Case 'exit 0 without any test fails' 'empty' $false 'not a real run' @{}
Case 'a crash fails' 'crash' $false 'exit code' @{}
Case 'a hang is stopped and fails' 'hang' $false 'stopped after' @{}
Case 'another version of pluginval fails' 'oldversion' $false 'expected 1.0.4' @{}
Case 'a missing VST3 fails' 'good' $false 'bundle was not found' @{ Vst3Path = (Join-Path $work 'nothing here.vst3') }
Case 'a missing pluginval fails' 'good' $false 'pluginval was not found' @{ PluginvalPath = (Join-Path $work 'no pluginval.exe') }
Case 'editor tests asked for but not run fails' 'noeditor' $false 'editor tests were asked' @{}

$left = @(Get-Process -Name 'pluginval mock' -ErrorAction SilentlyContinue)
if ($left.Count) { $failed++; Write-Host "FAIL a stand-in process is still running ($($left.Id -join ', '))" -ForegroundColor Red } else { Write-Host 'ok   no stand-in process is left' -ForegroundColor Green }
$env:VERIFY_MOCK_MODE = $null; $env:VERIFY_MOCK_ARGS = $null
if ($failed -eq 0) { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue; Write-Host 'all cases behaved as expected' } else { Write-Host "$failed case(s) wrong; kept: $work" }
exit $(if ($failed) { 1 } else { 0 })
