#requires -Version 7.0
<#
.SYNOPSIS
    Tests the safety of the Windows installer without installing anything: the check that refuses bulk
    deletion (win-installer\check-installer-safety.ps1) and the in-use guard (win-installer\in-use-guard.iss).

.DESCRIPTION
    Everything happens in one new folder under the user's temporary folder (its name has a space and Japanese
    characters on purpose). Nothing is written to Program Files, to the plug-in folders, to the registry or to
    the user's presets; no host is started; no administrator rights are needed; no product installer is
    compiled or run.

    1. Static check. Copies of polybrisk.iss, each with one dangerous line added (delete a folder, a wildcard,
       [UninstallDelete], DelTree in [Code], an external command, CloseApplications=force, no *.vst3 in the
       filter, no in-use guard, ...), must be refused; the real script and a copy that names one obsolete file
       must be accepted. A copy of package-win.ps1 with a dangerous script must stop before it compiles.
       The dangerous copies are only read: they are never compiled.
    2. In-use guard. Compiles win-installer\test\in-use-guard-test.iss, a tiny setup that includes the same
       in-use-guard.iss as the product installer and installs two dummy files into the test folder, and runs
       it and its uninstaller silently: nothing there yet, a file that is free, a file another process keeps
       open, a file another process has mapped as a program image (what a host does when it loads
       a plug-in), a read-only file, and again after the other process let go. While the file is held, the
       setup and the uninstaller must end with an error and every file in the folder must be exactly as before.

    Exit code 0 only when every check passed.

.PARAMETER Iscc
    ISCC.exe of Inno Setup 6. Default: the per-user and the per-machine installation folders.

.PARAMETER OnlyStatic
    Only part 1 (needs no Inno Setup).

.PARAMETER Keep
    Do not remove the test folder at the end (its path is printed).

.PARAMETER Report
    Also write the results to this file.
#>
[CmdletBinding()]
param(
    [string] $Iscc = '',
    [switch] $OnlyStatic,
    [switch] $Keep,
    [string] $Report = '',
    # internal: this script starts itself with these to hold a file open in another process
    [string] $HoldPath = '',
    [ValidateSet('', 'open', 'image')] [string] $HoldMode = '',
    [string] $HoldReady = '',
    [string] $HoldRelease = ''
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# ---------------------------------------------------------------------------------------------------------------
# The other process: holds one file until the release file appears (5 minutes at most), changes nothing
# ---------------------------------------------------------------------------------------------------------------
if ($HoldPath) {
    $stream = $null
    $module = [IntPtr]::Zero
    if ($HoldMode -eq 'open') {
        # others may read (the test reads the file to compare it), nobody may write or delete
        $stream = [IO.File]::Open($HoldPath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    }
    else {
        Add-Type -Namespace PolybriskTest -Name Native -MemberDefinition '[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern IntPtr LoadLibraryExW(string path, IntPtr file, uint flags); [DllImport("kernel32.dll")] public static extern bool FreeLibrary(IntPtr module);'
        # 1 = DONT_RESOLVE_DLL_REFERENCES: the file is mapped as a program image, none of its code runs
        $module = [PolybriskTest.Native]::LoadLibraryExW($HoldPath, [IntPtr]::Zero, 1)
        if ($module -eq [IntPtr]::Zero) { exit 3 }
    }
    [IO.File]::WriteAllText($HoldReady, 'ready')
    $limit = [DateTime]::UtcNow.AddMinutes(5)
    while (-not (Test-Path -LiteralPath $HoldRelease) -and [DateTime]::UtcNow -lt $limit) { Start-Sleep -Milliseconds 100 }
    if ($stream) { $stream.Dispose() }
    if ($module -ne [IntPtr]::Zero) { [void] [PolybriskTest.Native]::FreeLibrary($module) }
    exit 0
}

if (-not $IsWindows) { Write-Host 'test-win-installer: this script is for Windows'; exit 1 }
$installerDir = Join-Path $PSScriptRoot 'win-installer'
$checker = Join-Path $installerDir 'check-installer-safety.ps1'
$productScript = Join-Path $installerDir 'polybrisk.iss'
$testScript = Join-Path $installerDir 'test\in-use-guard-test.iss'
$work = Join-Path ([IO.Path]::GetTempPath()) ('polybrisk installer test テスト ' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $work | Out-Null
$utf8 = [Text.UTF8Encoding]::new($false)
$results = [Collections.Generic.List[object]]::new()

function Add-Result([string] $name, [bool] $ok, [string] $detail = '') {
    $results.Add([pscustomobject]@{ Name = $name; Ok = $ok; Detail = $detail })
    $mark = if ($ok) { 'PASS' } else { 'FAIL' }
    Write-Host ("  {0}  {1}{2}" -f $mark, $name, $(if ($detail) { "  ($detail)" } else { '' })) -ForegroundColor $(if ($ok) { 'Gray' } else { 'Red' })
}
function Sha256([string] $path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() }
# Every file and folder under a folder: path, size, time of the last write, SHA-256
function Get-Tree([string] $root) {
    if (-not (Test-Path -LiteralPath $root)) { return '(absent)' }
    $rows = foreach ($item in Get-ChildItem -LiteralPath $root -Recurse -Force | Sort-Object FullName) {
        $relative = $item.FullName.Substring($root.Length + 1)
        if ($item.PSIsContainer) { "dir|$relative" } else { "file|$relative|$($item.Length)|$($item.LastWriteTimeUtc.Ticks)|$($item.Attributes)|$(Sha256 $item.FullName)" }
    }
    return (@($rows) -join [Environment]::NewLine)
}
function Start-Program([string] $exe, [string[]] $arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new($exe)
    foreach ($argument in $arguments) { $info.ArgumentList.Add($argument) }
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    return [Diagnostics.Process]::Start($info)
}
# Runs a program we started and waits; a program that does not end in time is ours to stop
function Invoke-Program([string] $exe, [string[]] $arguments, [int] $seconds = 120) {
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { return -998 }
    $process = Start-Program $exe $arguments
    if (-not $process.WaitForExit($seconds * 1000)) { $process.Kill($true); return -999 }
    return $process.ExitCode
}

# ---------------------------------------------------------------------------------------------------------------
# 1. Static check
# ---------------------------------------------------------------------------------------------------------------
Write-Host '==> 1. check-installer-safety.ps1' -ForegroundColor Cyan
$staticDir = Join-Path $work 'static'
function Test-Case([string] $name, [bool] $expectAccepted, [scriptblock] $changeScript, [scriptblock] $changeGuard = $null) {
    $dir = Join-Path $staticDir $name
    New-Item -ItemType Directory -Path $dir | Out-Null
    $script = [IO.File]::ReadAllText($productScript)
    $guard = [IO.File]::ReadAllText((Join-Path $installerDir 'in-use-guard.iss'))
    $changedScript = if ($changeScript) { & $changeScript $script } else { $script }
    $changedGuard = if ($changeGuard) { & $changeGuard $guard } else { $guard }
    if (($changeScript -or $changeGuard) -and $changedScript -ceq $script -and $changedGuard -ceq $guard) { Add-Result "static: $name" $false 'the test did not change the script'; return }
    [IO.File]::WriteAllText((Join-Path $dir 'polybrisk.iss'), $changedScript, $utf8)
    [IO.File]::WriteAllText((Join-Path $dir 'in-use-guard.iss'), $changedGuard, $utf8)
    $output = (& $checker -Script (Join-Path $dir 'polybrisk.iss') *>&1 | Out-String).Trim()
    $code = $LASTEXITCODE
    [IO.File]::WriteAllText((Join-Path $dir 'check-output.txt'), "exit $code" + [Environment]::NewLine + $output, $utf8)
    $accepted = ($code -eq 0)
    $firstLine = ($output -split "\r?\n")[0]
    Add-Result "static: $name" ($accepted -eq $expectAccepted) $(if ($accepted) { 'accepted' } else { "refused: $firstLine" })
}
$nl = [Environment]::NewLine
$lf = [string] [char] 10   # the scripts have LF line ends; a whole line is matched so that the comments stay as they are
$beforeDirs = { param($t, $add) $t.Replace('[Dirs]', $add + $nl + $nl + '[Dirs]') }
$append = { param($t, $add) $t + $nl + $add + $nl }

$output = (& $checker -Script $productScript *>&1 | Out-String).Trim()
Add-Result 'static: the real polybrisk.iss is accepted' ($LASTEXITCODE -eq 0) $output
Test-Case 'unchanged copy' $true $null
Test-Case 'InstallDelete one named obsolete file' $true { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{commoncf64}\VST3\{#BundleName}\Contents\Resources\obsolete.json"') }
Test-Case 'InstallDelete the bundle folder' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: filesandordirs; Name: "{commoncf64}\VST3\{#BundleName}"') }
Test-Case 'InstallDelete files with a wildcard' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{commoncf64}\VST3\{#BundleName}\Contents\*"') }
Test-Case 'InstallDelete in the shared VST3 folder' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{commoncf64}\VST3\*.vst3"') }
Test-Case 'InstallDelete a file of another product' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{commoncf64}\VST3\POLYBRISK Dev.vst3\Plugin.ico"') }
Test-Case 'InstallDelete the user data' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{userappdata}\CHEEBOW\POLYBRISK\settings.json"') }
Test-Case 'InstallDelete dirifempty' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: dirifempty; Name: "{app}"') }
Test-Case 'UninstallDelete a folder' $false { param($t) & $beforeDirs $t ('[UninstallDelete]' + $nl + 'Type: filesandordirs; Name: "{app}"') }
Test-Case 'UninstallDelete one file' $false { param($t) & $beforeDirs $t ('[UninstallDelete]' + $nl + 'Type: files; Name: "{app}\notes.txt"') }
Test-Case 'Run an external command' $false { param($t) & $beforeDirs $t ('[Run]' + $nl + 'Filename: "{cmd}"; Parameters: "/c rd /s /q ""{app}"""') }
Test-Case 'UninstallRun a helper script' $false { param($t) & $beforeDirs $t ('[UninstallRun]' + $nl + 'Filename: "powershell.exe"; Parameters: "-File cleanup.ps1"') }
Test-Case 'Code DelTree' $false { param($t) & $append $t "procedure Wipe(); begin DelTree(ExpandConstant('{app}'), True, True, True); end;" }
Test-Case 'Code DeleteFile' $false { param($t) & $append $t "procedure Wipe(); begin DeleteFile(GuardedBinary()); end;" }
Test-Case 'Code RemoveDir' $false { param($t) & $append $t "procedure Wipe(); begin RemoveDir(ExpandConstant('{app}')); end;" }
Test-Case 'Code Exec' $false { param($t) & $append $t "procedure Wipe(); var R: Integer; begin Exec('cmd.exe', '/c rd /s /q x', '', SW_HIDE, ewWaitUntilTerminated, R); end;" }
Test-Case 'Code hidden in a comment line' $false { param($t) & $append $t "// DelTree(ExpandConstant('{app}'), True, True, True);" }
Test-Case 'Code imports a DLL function' $false { param($t) & $append $t "function DeleteFileW(Name: String): Boolean; external 'DeleteFileW@kernel32.dll stdcall';" }
Test-Case 'the guard file deletes the binary' $false $null { param($g) $g.Replace('Stream.Free;', 'Stream.Free; DeleteFile(Binary);') }
Test-Case 'CloseApplications=force' $false { param($t) $t.Replace($lf + 'CloseApplications=yes' + $lf, $lf + 'CloseApplications=force' + $lf) }
Test-Case 'CloseApplications missing' $false { param($t) $t.Replace($lf + 'CloseApplications=yes' + $lf, $lf) }
Test-Case 'RestartApplications=yes' $false { param($t) $t.Replace($lf + 'RestartApplications=no' + $lf, $lf + 'RestartApplications=yes' + $lf) }
Test-Case 'RestartApplications missing' $false { param($t) $t.Replace($lf + 'RestartApplications=no' + $lf, $lf) }
Test-Case 'filter without vst3' $false { param($t) $t.Replace($lf + 'CloseApplicationsFilter=*.exe,*.dll,*.chm,*.vst3' + $lf, $lf + 'CloseApplicationsFilter=*.exe,*.dll,*.chm' + $lf) }
Test-Case 'filter missing' $false { param($t) $t.Replace($lf + 'CloseApplicationsFilter=*.exe,*.dll,*.chm,*.vst3' + $lf, $lf) }
Test-Case 'filter set twice' $false { param($t) $t.Replace($lf + 'RestartApplications=no' + $lf, $lf + 'RestartApplications=no' + $lf + 'CloseApplicationsFilter=*.exe,*.vst3' + $lf) }
Test-Case 'no in-use guard' $false { param($t) $t.Replace($lf + '#include "in-use-guard.iss"' + $lf, $lf) }
Test-Case 'Files into the shared VST3 folder' $false { param($t) $t.Replace('[Code]', 'Source: "{#DocsDir}\*"; DestDir: "{commoncf64}\VST3"; Flags: ignoreversion' + $nl + $nl + '[Code]') }
Test-Case 'Files into the user data' $false { param($t) $t.Replace('[Code]', 'Source: "{#DocsDir}\*"; DestDir: "{userappdata}\CHEEBOW\POLYBRISK"; Flags: ignoreversion' + $nl + $nl + '[Code]') }
Test-Case 'Files deleteafterinstall' $false { param($t) $t.Replace('DestDir: "{app}"; Flags: ignoreversion', 'DestDir: "{app}"; Flags: deleteafterinstall ignoreversion') }
Test-Case 'Dirs outside the product' $false { param($t) $t.Replace('[Files]', 'Name: "{commoncf64}\VST3\Other.vst3"' + $nl + $nl + '[Files]') }
Test-Case 'include from outside the folder' $false { param($t) & $append $t '#include "..\other.iss"' }
Test-Case 'preprocessor runs a program' $false { param($t) & $append $t '#expr Exec("cmd.exe", "/c rd /s /q x")' }
Test-Case 'preprocessor expression in a line' $false { param($t) $t.Replace('DestDir: "{app}"; Flags', 'DestDir: "{#GetEnv(''TEMP'')}"; Flags') }
Test-Case 'empty bundle name' $false { param($t) $t.Replace('#define BundleName "POLYBRISK.vst3"', '#define BundleName ""') }
Test-Case 'bundle name with a wildcard' $false { param($t) $t.Replace('#define BundleName "POLYBRISK.vst3"', '#define BundleName "*.vst3"') }

# package-win.ps1 must stop on a refused script before it looks at anything else (a copy, never the real one)
$packageCase = Join-Path $work 'package-case'
New-Item -ItemType Directory -Path (Join-Path $packageCase 'scripts\win-installer') -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'package-win.ps1') -Destination (Join-Path $packageCase 'scripts')
Copy-Item -LiteralPath $checker, (Join-Path $installerDir 'in-use-guard.iss') -Destination (Join-Path $packageCase 'scripts\win-installer')
$dangerous = [IO.File]::ReadAllText($productScript).Replace('[Dirs]', '[InstallDelete]' + $nl + 'Type: filesandordirs; Name: "{commoncf64}\VST3\{#BundleName}"' + $nl + $nl + '[Dirs]')
[IO.File]::WriteAllText((Join-Path $packageCase 'scripts\win-installer\polybrisk.iss'), $dangerous, $utf8)
$packageOut = Join-Path $packageCase 'out'
$packageLog = Join-Path $packageCase 'package-output.txt'
& (Get-Process -Id $PID).Path -NoProfile -File (Join-Path $packageCase 'scripts\package-win.ps1') -Vst3Path (Join-Path $packageCase 'no-bundle') -Commit 0000000 -OutDir $packageOut *> $packageLog
$packageCode = $LASTEXITCODE
$packageText = Get-Content -LiteralPath $packageLog -Raw
Add-Result 'static: package-win.ps1 stops on a refused script, compiles nothing' ($packageCode -ne 0 -and $packageText -match 'was refused by check-installer-safety' -and -not (Test-Path -LiteralPath $packageOut) -and
    @(Get-ChildItem -LiteralPath $packageCase -Recurse -Filter *.exe).Count -eq 0) "exit $packageCode"

# ---------------------------------------------------------------------------------------------------------------
# 2. In-use guard, with the real Inno Setup code
# ---------------------------------------------------------------------------------------------------------------
if (-not $OnlyStatic) {
    Write-Host '==> 2. in-use-guard.iss (a test setup in the temporary folder)' -ForegroundColor Cyan
    if (-not $Iscc) {
        $Iscc = @((Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
                  (Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Inno Setup 6\ISCC.exe'),
                  (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe')) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    }
    if (-not $Iscc -or -not (Test-Path -LiteralPath $Iscc -PathType Leaf)) {
        Add-Result 'guard: ISCC.exe found' $false 'install Inno Setup 6 or name it with -Iscc (or use -OnlyStatic)'
    }
    else {
        # Two real program files of Windows as the dummy payload: an image mapping needs a real one. Only read.
        $oldSource = Join-Path $env:WINDIR 'System32\version.dll'
        $newSource = Join-Path $env:WINDIR 'System32\wsock32.dll'
        $payload = Join-Path $work 'payload'
        New-Item -ItemType Directory -Path $payload | Out-Null
        Copy-Item -LiteralPath $newSource -Destination (Join-Path $payload 'Guarded.vst3')
        [IO.File]::WriteAllText((Join-Path $payload 'second.txt'), 'NEW second file', $utf8)
        $newHash = Sha256 (Join-Path $payload 'Guarded.vst3')
        $oldHash = Sha256 $oldSource
        $setupDir = Join-Path $work 'setup'
        & $Iscc "/DPayloadDir=$payload" "/O$setupDir" $testScript *> (Join-Path $work 'iscc.log')
        $setup = Join-Path $setupDir 'in-use-guard-test.exe'
        Add-Result 'guard: the test setup compiles (with the in-use-guard.iss of the product)' ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $setup) -and $newHash -ne $oldHash)

        if (Test-Path -LiteralPath $setup) {
            $silent = '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
            function New-Root([string] $name, [bool] $withOldFiles) {
                $root = Join-Path $work "root $name"
                New-Item -ItemType Directory -Path $root | Out-Null
                if ($withOldFiles) {
                    New-Item -ItemType Directory -Path (Join-Path $root 'app\Contents\x86_64-win') -Force | Out-Null
                    Copy-Item -LiteralPath $oldSource -Destination (Join-Path $root 'app\Contents\x86_64-win\Guarded.vst3')
                    [IO.File]::WriteAllText((Join-Path $root 'app\second.txt'), 'OLD second file', $utf8)
                    [IO.File]::WriteAllText((Join-Path $root 'app\user-note.txt'), 'a file the installer does not know', $utf8)
                    [IO.File]::WriteAllText((Join-Path $root 'app\Contents\x86_64-win\user-preset.json'), '{"mine": true}', $utf8)
                }
                return $root
            }
            function Get-Target([string] $root) { Join-Path $root 'app\Contents\x86_64-win\Guarded.vst3' }
            function Invoke-Setup([string] $root, [string] $log) { Invoke-Program $setup ($silent + "/TESTROOT=$root" + "/LOG=$(Join-Path $work $log)") }
            function Invoke-Uninstall([string] $root, [string] $log) {
                $code = Invoke-Program (Join-Path $root 'app\unins000.exe') ($silent + "/LOG=$(Join-Path $work $log)")
                Start-Sleep -Milliseconds 1500   # the uninstaller works from a copy of itself; let that end
                return $code
            }
            function Read-Log([string] $log) { $path = Join-Path $work $log; if (Test-Path -LiteralPath $path) { Get-Content -LiteralPath $path -Raw } else { '' } }
            function Start-Holder([string] $path, [string] $mode, [string] $tag) {
                $ready = Join-Path $work "holder-$tag.ready"
                $release = Join-Path $work "holder-$tag.release"
                $process = Start-Program (Get-Process -Id $PID).Path @('-NoProfile', '-File', $PSCommandPath, '-HoldPath', $path, '-HoldMode', $mode, '-HoldReady', $ready, '-HoldRelease', $release)
                $limit = [DateTime]::UtcNow.AddSeconds(60)
                while (-not (Test-Path -LiteralPath $ready) -and -not $process.HasExited -and [DateTime]::UtcNow -lt $limit) { Start-Sleep -Milliseconds 100 }
                return [pscustomobject]@{ Process = $process; Release = $release; Ready = (Test-Path -LiteralPath $ready) }
            }
            function Stop-Holder($holder) {
                [IO.File]::WriteAllText($holder.Release, 'release')
                if (-not $holder.Process.WaitForExit(30000)) { $holder.Process.Kill($true) }   # our own helper
            }
            $unrelated = 'app\user-note.txt', 'app\Contents\x86_64-win\user-preset.json'
            function Get-Unrelated([string] $root) { ($unrelated | ForEach-Object { $f = Join-Path $root $_; if (Test-Path -LiteralPath $f) { "$_|$((Get-Item -LiteralPath $f).LastWriteTimeUtc.Ticks)|$(Sha256 $f)" } else { "$_|missing" } }) -join ';' }

            # no /TESTROOT: the test setup itself must refuse
            $code = Invoke-Program $setup ($silent + "/LOG=$(Join-Path $work 'no-root.log')")
            Add-Result 'guard: the test setup refuses to run without /TESTROOT' ($code -ne 0 -and -not (Test-Path -LiteralPath 'C:\polybrisk-in-use-guard-test-needs-TESTROOT')) "exit $code"

            # A. nothing installed yet
            $root = New-Root 'A new' $false
            $code = Invoke-Setup $root 'A-install.log'
            Add-Result 'A. no file yet: the installation is not hindered' ($code -eq 0 -and (Test-Path -LiteralPath (Get-Target $root)) -and (Sha256 (Get-Target $root)) -eq $newHash -and
                (Read-Log 'A-install.log') -match 'in-use guard: not installed') "exit $code"

            # B. the file exists and nobody uses it
            $root = New-Root 'B free' $true
            $unrelatedBefore = Get-Unrelated $root
            $code = Invoke-Setup $root 'B-install.log'
            Add-Result 'B. file exists, not in use: it is updated' ($code -eq 0 -and (Sha256 (Get-Target $root)) -eq $newHash -and (Read-Log 'B-install.log') -match 'in-use guard: free') "exit $code"
            Add-Result 'F. files the installer does not know are untouched by an update' ((Get-Unrelated $root) -eq $unrelatedBefore)

            # C, G, D for both ways of holding the file
            foreach ($mode in 'open', 'image') {
                $label = if ($mode -eq 'open') { 'kept open by another process' } else { 'mapped as a program image by another process (like a host)' }
                $root = New-Root "C $mode" $true
                $holder = Start-Holder (Get-Target $root) $mode "install-$mode"
                Add-Result "C. $label : the holder is ready" $holder.Ready
                $before = Get-Tree $root
                $code = Invoke-Setup $root "C-$mode-install.log"
                $after = Get-Tree $root
                $log = Read-Log "C-$mode-install.log"
                Add-Result "C. $label : the update is refused" ($code -ne 0 -and $log -match 'in-use guard: IN USE') "exit $code"
                Add-Result "G. $label : nothing in the folder was changed, no file added" ($before -eq $after -and (Sha256 (Get-Target $root)) -eq $oldHash -and $log -notmatch 'Starting the installation process')
                Add-Result "C. $label : the other process was not closed" (-not $holder.Process.HasExited)
                Add-Result "C. $label : stopped before the Restart Manager was asked to close anything" ($log -notmatch 'RestartManager')
                Stop-Holder $holder
                $unrelatedBefore = Get-Unrelated $root
                $code = Invoke-Setup $root "D-$mode-install.log"
                Add-Result "D. $label, then released: the update works" ($code -eq 0 -and (Sha256 (Get-Target $root)) -eq $newHash -and (Get-Unrelated $root) -eq $unrelatedBefore) "exit $code"

                # the uninstaller, same folder: held, then free
                $holder = Start-Holder (Get-Target $root) $mode "uninstall-$mode"
                $before = Get-Tree $root
                $code = Invoke-Uninstall $root "C-$mode-uninstall.log"
                $after = Get-Tree $root
                Add-Result "C. $label : the uninstallation is refused" ($holder.Ready -and $code -ne 0 -and (Read-Log "C-$mode-uninstall.log") -match 'in-use guard: IN USE') "exit $code"
                Add-Result "G. $label : the uninstaller removed and changed nothing" ($before -eq $after)
                Add-Result "C. $label : the other process was not closed by the uninstaller" (-not $holder.Process.HasExited)
                Stop-Holder $holder
                $code = Invoke-Uninstall $root "D-$mode-uninstall.log"
                $left = @(Get-ChildItem -LiteralPath $root -Recurse -File -Force | ForEach-Object { $_.FullName.Substring($root.Length + 1) } | Sort-Object)
                Add-Result "D. $label, then released: the uninstallation works" ($code -eq 0 -and -not (Test-Path -LiteralPath (Get-Target $root)) -and -not (Test-Path -LiteralPath (Join-Path $root 'app\second.txt'))) "exit $code"
                Add-Result "F. the uninstaller leaves the files it did not install (and their folders)" ((Get-Unrelated $root) -eq $unrelatedBefore -and (($left -join ';') -eq (($unrelated | Sort-Object) -join ';'))) ($left -join ', ')
            }

            # E. the file cannot be opened for another reason: read-only (a file of this test, not an existing one)
            $root = New-Root 'E read-only' $true
            (Get-Item -LiteralPath (Get-Target $root)).IsReadOnly = $true
            $before = Get-Tree $root
            $code = Invoke-Setup $root 'E-install.log'
            $after = Get-Tree $root
            Add-Result 'E. file cannot be opened for writing (read-only): stops on the safe side, nothing changed' ($code -ne 0 -and $before -eq $after -and (Read-Log 'E-install.log') -match 'in-use guard: IN USE') "exit $code"
            (Get-Item -LiteralPath (Get-Target $root)).IsReadOnly = $false
        }
    }
}

# ---------------------------------------------------------------------------------------------------------------
$failed = @($results | Where-Object { -not $_.Ok })
$summary = "test-win-installer: $($results.Count - $failed.Count) passed, $($failed.Count) failed"
Write-Host $summary -ForegroundColor $(if ($failed.Count) { 'Red' } else { 'Green' })
if ($Report) {
    $lines = @($results | ForEach-Object { '{0}  {1}{2}' -f $(if ($_.Ok) { 'PASS' } else { 'FAIL' }), $_.Name, $(if ($_.Detail) { "  ($($_.Detail))" } else { '' }) }) + $summary
    [IO.File]::WriteAllText($Report, ($lines -join "`n") + "`n", $utf8)
}
if ($Keep) { Write-Host "kept: $work" }
else { Remove-Item -LiteralPath $work -Recurse -Force }   # the folder this run made in the temporary folder
exit $(if ($failed.Count) { 1 } else { 0 })
