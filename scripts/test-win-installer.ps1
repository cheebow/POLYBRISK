#requires -Version 7.0
<#
.SYNOPSIS
    Tests the safety of the Windows build and installer scripts without installing anything: the check that
    refuses everything the installer does not need (win-installer\check-installer-safety.ps1), the guards of
    the installer (win-installer\in-use-guard.iss), and the guards of build-win.ps1 and package-win.ps1.

.DESCRIPTION
    Everything happens in one new folder under the user's temporary folder (its name has a space and Japanese
    characters on purpose). Nothing is written to Program Files, to the plug-in folders, to the registry or to
    the user's presets; no host is started; no administrator rights are needed; no product is built and no
    product installer is compiled or run.

    1. Static check. Copies of polybrisk.iss, each with one line changed or added (a deletion, a path that
       leaves the product's folders or is decided at run time, a preprocessor line, a flag, a [Setup] value,
       code the guard does not need, ...), must be refused; the real script must be accepted. A copy of
       package-win.ps1 with a refused script must stop before it compiles. The changed copies are only read:
       they are never compiled.
    2. Guards of the installer. Compiles win-installer\test\in-use-guard-test.iss, a tiny setup that includes
       the same in-use-guard.iss as the product installer and installs two dummy files into the test folder,
       and runs it and its uninstaller silently: nothing there yet, a file that is free, a file another
       process keeps open, a file another process has mapped as a program image (what a host does when it
       loads a plug-in), a read-only file, and again after the other process let go. While the file is held,
       the setup and the uninstaller must end with an error and every file in the folder must be exactly as
       before. A folder given with /DIR= must be refused before anything is written. A second setup, compiled
       with the in-use check looking the wrong way, shows what Setup itself does with a file in use: it must
       fail on that file and must not close the other process, also with /FORCECLOSEAPPLICATIONS.
    3. Guards of the build and package scripts, with made-up build folders (a few text files and a copy of a
       Windows DLL): build-win.ps1 must refuse a build folder of the other purpose before it touches it, and
       package-win.ps1 must refuse a bundle whose build record, cache, shared library, commit or bytes do not
       fit, and an output folder that already holds something.

    Exit code 0 only when every check passed.

.PARAMETER Iscc
    ISCC.exe of Inno Setup 6. Default: the per-user and the per-machine installation folders.

.PARAMETER OnlyStatic
    Only parts 1 and 3 (they need no Inno Setup).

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
    $dir = Join-Path $staticDir ($name -replace '[^A-Za-z0-9 ._()=-]', '_')   # a case name may hold characters a folder name cannot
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
$beforeDirs = { param($t, $add) $t.Replace($lf + '[Dirs]' + $lf, $lf + $add + $lf + $lf + '[Dirs]' + $lf) }
$addDir = { param($t, $add) $t.Replace($lf + '[Files]' + $lf, $lf + $add + $lf + $lf + '[Files]' + $lf) }
$addFile = { param($t, $add) $t.Replace($lf + '[Code]' + $lf, $lf + $add + $lf + $lf + '[Code]' + $lf) }
$setLine = { param($t, $old, $new) $t.Replace($lf + $old + $lf, $lf + $new + $(if ($new) { $lf } else { '' })) }
$append = { param($t, $add) $t + $nl + $add + $nl }
$bundleDest = '{commoncf64}\VST3\{#BundleName}'

$output = (& $checker -Script $productScript *>&1 | Out-String).Trim()
Add-Result 'static: the real polybrisk.iss is accepted' ($LASTEXITCODE -eq 0) $output
Test-Case 'unchanged copy' $true $null
# deletion by name: none is allowed (a single named file was allowed until M11.1-6c; nothing needs it today)
Test-Case 'InstallDelete one named obsolete file' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "' + $bundleDest + '\Contents\Resources\obsolete.json"') }
Test-Case 'InstallDelete one file of the documents folder' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{app}\old.txt"') }
Test-Case 'InstallDelete the bundle folder' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: filesandordirs; Name: "' + $bundleDest + '"') }
Test-Case 'InstallDelete files with a wildcard' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "' + $bundleDest + '\Contents\*"') }
Test-Case 'InstallDelete in the shared VST3 folder' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{commoncf64}\VST3\*.vst3"') }
Test-Case 'InstallDelete a file of another product' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{commoncf64}\VST3\POLYBRISK Dev.vst3\Plugin.ico"') }
Test-Case 'InstallDelete the user data' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "{userappdata}\CHEEBOW\POLYBRISK\settings.json"') }
Test-Case 'InstallDelete a path decided at run time' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: files; Name: "' + $bundleDest + '\{param:X|a}\old.txt"') }
Test-Case 'InstallDelete dirifempty' $false { param($t) & $beforeDirs $t ('[InstallDelete]' + $nl + 'Type: dirifempty; Name: "{app}"') }
Test-Case 'UninstallDelete a folder' $false { param($t) & $beforeDirs $t ('[UninstallDelete]' + $nl + 'Type: filesandordirs; Name: "{app}"') }
Test-Case 'UninstallDelete one file' $false { param($t) & $beforeDirs $t ('[UninstallDelete]' + $nl + 'Type: files; Name: "{app}\notes.txt"') }
Test-Case 'Run an external command' $false { param($t) & $beforeDirs $t ('[Run]' + $nl + 'Filename: "{cmd}"; Parameters: "/c rd /s /q ""{app}"""') }
Test-Case 'UninstallRun a helper script' $false { param($t) & $beforeDirs $t ('[UninstallRun]' + $nl + 'Filename: "powershell.exe"; Parameters: "-File cleanup.ps1"') }
Test-Case 'Registry section' $false { param($t) & $beforeDirs $t ('[Registry]' + $nl + 'Root: HKLM; Subkey: "Software\X"; Flags: deletekey') }
# paths: a fixed root, then plain names only
Test-Case 'Files into the shared VST3 folder' $false { param($t) & $addFile $t 'Source: "{#DocsDir}\*"; DestDir: "{commoncf64}\VST3"; Flags: ignoreversion' }
Test-Case 'Files into the user data' $false { param($t) & $addFile $t 'Source: "{#DocsDir}\*"; DestDir: "{userappdata}\CHEEBOW\POLYBRISK"; Flags: ignoreversion' }
Test-Case 'Files with a run-time constant after the root (param)' $false { param($t) & $addFile $t 'Source: "{#DocsDir}\*"; DestDir: "{app}\{param:X|a}"; Flags: ignoreversion' }
Test-Case 'Files with a run-time constant after the root (code)' $false { param($t) & $addFile $t 'Source: "{#DocsDir}\*"; DestDir: "{app}\{code:Where}"; Flags: ignoreversion' }
Test-Case 'Files with another constant after the root' $false { param($t) & $addFile $t ('Source: "{#BundleDir}\Plugin.ico"; DestDir: "' + $bundleDest + '\{userappdata}"; Flags: ignoreversion') }
Test-Case 'Files with a preprocessor value after the root' $false { param($t) & $addFile $t 'Source: "{#DocsDir}\*"; DestDir: "{app}\{#OutputName}"; Flags: ignoreversion' }
Test-Case 'Files into the parent folder' $false { param($t) & $addFile $t 'Source: "{#DocsDir}\*"; DestDir: "{app}\..\Other"; Flags: ignoreversion' }
Test-Case 'Files with a wildcard in DestDir' $false { param($t) & $addFile $t 'Source: "{#DocsDir}\*"; DestDir: "{app}\*"; Flags: ignoreversion' }
Test-Case 'Files: the documents into the bundle folder' $false { param($t) & $addFile $t ('Source: "{#DocsDir}\*"; DestDir: "' + $bundleDest + '"; Flags: ignoreversion') }
Test-Case 'Files from a folder that is not the bundle or the documents' $false { param($t) & $addFile $t 'Source: "C:\Windows\System32\*.dll"; DestDir: "{app}"; Flags: ignoreversion' }
Test-Case 'Dirs outside the product' $false { param($t) & $addDir $t 'Name: "{commoncf64}\VST3\Other.vst3"' }
Test-Case 'Dirs with a run-time constant after the root' $false { param($t) & $addDir $t ('Name: "' + $bundleDest + '\{param:X|a}"') }
Test-Case 'Dirs in the parent folder' $false { param($t) & $addDir $t 'Name: "{app}\..\Other"' }
# flags
Test-Case 'Files deleteafterinstall' $false { param($t) $t.Replace('DestDir: "{app}"; Flags: ignoreversion', 'DestDir: "{app}"; Flags: deleteafterinstall ignoreversion') }
Test-Case 'Files restartreplace (replace at the next restart)' $false { param($t) $t.Replace('DestDir: "{app}"; Flags: ignoreversion', 'DestDir: "{app}"; Flags: restartreplace ignoreversion') }
Test-Case 'Files uninsrestartdelete (delete at the next restart)' $false { param($t) $t.Replace('DestDir: "{app}"; Flags: ignoreversion', 'DestDir: "{app}"; Flags: uninsrestartdelete ignoreversion') }
Test-Case 'Files with a flag that is not in the list' $false { param($t) $t.Replace('DestDir: "{app}"; Flags: ignoreversion', 'DestDir: "{app}"; Flags: uninsneveruninstall ignoreversion') }
Test-Case 'Files with Permissions' $false { param($t) & $addFile $t 'Source: "{#DocsDir}\*"; DestDir: "{app}"; Permissions: users-full; Flags: ignoreversion' }
Test-Case 'Dirs with a flag' $false { param($t) & $addDir $t 'Name: "{app}\data"; Flags: uninsalwaysuninstall' }
Test-Case 'Dirs with Permissions' $false { param($t) & $addDir $t 'Name: "{app}\data"; Permissions: users-modify' }
# preprocessor
Test-Case 'include from outside the folder' $false { param($t) & $append $t '#include "..\other.iss"' }
Test-Case 'preprocessor runs a program' $false { param($t) & $append $t '#expr Exec("cmd.exe", "/c rd /s /q x")' }
Test-Case 'preprocessor expression in a line' $false { param($t) $t.Replace('DestDir: "{app}"; Flags', 'DestDir: "{#GetEnv(''TEMP'')}"; Flags') }
Test-Case 'preprocessor name that is not one of the script' $false { param($t) $t.Replace('DestDir: "{app}"; Flags', 'DestDir: "{#Elsewhere}"; Flags') }
Test-Case 'empty bundle name' $false { param($t) $t.Replace('#define BundleName "POLYBRISK.vst3"', '#define BundleName ""') }
Test-Case 'bundle name with a wildcard' $false { param($t) $t.Replace('#define BundleName "POLYBRISK.vst3"', '#define BundleName "*.vst3"') }
Test-Case 'bundle name of another product' $false { param($t) $t.Replace('#define BundleName "POLYBRISK.vst3"', '#define BundleName "POLYBRISK Dev.vst3"') }
Test-Case 'bundle name defined a second time' $false { param($t) & $setLine $t '[Setup]' ('#define BundleName "Other.vst3"' + $lf + '[Setup]') }
Test-Case 'a passed value defined in the script' $false { param($t) & $setLine $t '#define AppName "POLYBRISK"' ('#define AppName "POLYBRISK"' + $lf + '#define DocsDir "C:\Windows"') }
Test-Case 'undef of the bundle name' $false { param($t) & $setLine $t '[Setup]' ('#undef BundleName' + $lf + '[Setup]') }
Test-Case 'the in-use guard switched off by #ifndef' $false { param($t) & $setLine $t '#include "in-use-guard.iss"' ('#ifndef OutputName' + $lf + '#include "in-use-guard.iss"' + $lf + '#endif') }
Test-Case 'a section switched off by #if' $false { param($t) & $setLine $t '[Dirs]' ('#if 0' + $lf + '[Dirs]') }
Test-Case 'lines switched by #ifdef and #else' $false { param($t) & $setLine $t 'RestartApplications=no' ('#ifdef Quiet' + $lf + 'RestartApplications=yes' + $lf + '#else' + $lf + 'RestartApplications=no' + $lf + '#endif') }
Test-Case 'a setting inside #ifndef' $false { param($t) & $setLine $t '#ifndef OutputName' ('#ifndef OutputName' + $lf + 'CloseApplications=force') }
Test-Case 'a preprocessor line in the guard file' $false $null { param($g) $g + $nl + '#define X 1' + $nl }
# [Setup]
Test-Case 'AppId changed' $false { param($t) & $setLine $t 'AppId={{C854B1D9-CCE3-40EB-B330-EEA6935459A1}' 'AppId={{00000000-0000-0000-0000-000000000000}' }
Test-Case 'AppId missing' $false { param($t) & $setLine $t 'AppId={{C854B1D9-CCE3-40EB-B330-EEA6935459A1}' '' }
Test-Case 'DefaultDirName changed' $false { param($t) & $setLine $t 'DefaultDirName={autopf}\CHEEBOW\{#AppName}' 'DefaultDirName={userappdata}\CHEEBOW\{#AppName}' }
Test-Case 'DefaultDirName from the command line' $false { param($t) & $setLine $t 'DefaultDirName={autopf}\CHEEBOW\{#AppName}' 'DefaultDirName={param:WHERE|{autopf}\CHEEBOW\{#AppName}}' }
Test-Case 'DisableDirPage=no' $false { param($t) & $setLine $t 'DisableDirPage=yes' 'DisableDirPage=no' }
Test-Case 'DisableDirPage missing' $false { param($t) & $setLine $t 'DisableDirPage=yes' '' }
Test-Case 'CloseApplications=yes' $false { param($t) & $setLine $t 'CloseApplications=no' 'CloseApplications=yes' }
Test-Case 'CloseApplications=force' $false { param($t) & $setLine $t 'CloseApplications=no' 'CloseApplications=force' }
Test-Case 'CloseApplications missing' $false { param($t) & $setLine $t 'CloseApplications=no' '' }
Test-Case 'CloseApplications set twice' $false { param($t) & $setLine $t 'CloseApplications=no' ('CloseApplications=no' + $lf + 'CloseApplications=force') }
Test-Case 'RestartApplications=yes' $false { param($t) & $setLine $t 'RestartApplications=no' 'RestartApplications=yes' }
Test-Case 'RestartApplications missing' $false { param($t) & $setLine $t 'RestartApplications=no' '' }
Test-Case 'CloseApplicationsFilter that names the plug-in' $false { param($t) & $setLine $t 'RestartApplications=no' ('RestartApplications=no' + $lf + 'CloseApplicationsFilter=*.exe,*.dll,*.chm,*.vst3') }
Test-Case 'installs as 32 bit' $false { param($t) & $setLine $t 'ArchitecturesInstallIn64BitMode=x64compatible' '' }
Test-Case 'another architecture allowed' $false { param($t) & $setLine $t 'ArchitecturesAllowed=x64compatible' 'ArchitecturesAllowed=x86compatible' }
Test-Case 'PrivilegesRequired changed' $false { param($t) & $setLine $t 'PrivilegesRequired=admin' 'PrivilegesRequired=lowest' }
Test-Case 'a setting that is not in the list (UninstallFilesDir)' $false { param($t) & $setLine $t 'RestartApplications=no' ('RestartApplications=no' + $lf + 'UninstallFilesDir={userappdata}\CHEEBOW') }
Test-Case 'a setting that is not in the list (AlwaysRestart)' $false { param($t) & $setLine $t 'RestartApplications=no' ('RestartApplications=no' + $lf + 'AlwaysRestart=yes') }
Test-Case 'product name changed' $false { param($t) & $setLine $t '#define AppName "POLYBRISK"' '#define AppName "POLYBRISK Dev"' }
# [Code]
Test-Case 'Code DelTree' $false { param($t) & $append $t "procedure Wipe(); begin DelTree(ExpandConstant('{app}'), True, True, True); end;" }
Test-Case 'Code DeleteFile' $false { param($t) & $append $t "procedure Wipe(); begin DeleteFile(GuardedBinary()); end;" }
Test-Case 'Code RemoveDir' $false { param($t) & $append $t "procedure Wipe(); begin RemoveDir(ExpandConstant('{app}')); end;" }
Test-Case 'Code Exec' $false { param($t) & $append $t "procedure Wipe(); var R: Integer; begin Exec('cmd.exe', '/c rd /s /q x', '', SW_HIDE, ewWaitUntilTerminated, R); end;" }
Test-Case 'Code hidden in a comment line' $false { param($t) & $append $t "// DelTree(ExpandConstant('{app}'), True, True, True);" }
Test-Case 'Code imports a DLL function' $false { param($t) & $append $t "function DeleteFileW(Name: String): Boolean; external 'DeleteFileW@kernel32.dll stdcall';" }
$inBody = { param($t, $add) $t.Replace("  Result := ExpandConstant('{autopf}\CHEEBOW\{#AppName}');", '  ' + $add + $lf + "  Result := ExpandConstant('{autopf}\CHEEBOW\{#AppName}');") }
Test-Case 'Code copies a file (a function that is not in the list)' $false { param($t) & $inBody $t "FileCopy(GuardedBinary(), GuardedBinary(), False);" }
Test-Case 'Code writes to the registry' $false { param($t) & $inBody $t "RegWriteStringValue(HKLM, 'Software\X', 'a', 'b');" }
Test-Case 'Code writes a file' $false { param($t) & $inBody $t "SaveStringToFile(GuardedBinary(), 'x', False);" }
Test-Case 'Code with another event function' $false { param($t) & $append $t "function InitializeSetup(): Boolean; begin Result := True; end;" }
Test-Case 'Code with an uninstall step' $false { param($t) & $append $t "procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep); begin end;" }
Test-Case 'Code with a path decided at run time' $false { param($t) $t.Replace("ExpandConstant('{autopf}\CHEEBOW\{#AppName}')", "ExpandConstant('{param:WHERE}')") }
Test-Case 'Code guards another file' $false { param($t) $t.Replace("\Contents\x86_64-win\{#BundleName}')", "\Contents\x86_64-win\other.bin')") }
Test-Case 'Code with a brace comment' $false { param($t) & $append $t "{ a comment that could hide the end of a block }" }
Test-Case 'Code builds a constant from pieces' $false { param($t) & $inBody $t "Log(ExpandConstant('{' + 'param:X}'));" }
Test-Case 'Code builds a constant from character codes' $false { param($t) & $inBody $t "Log(ExpandConstant(#123 + 'param:X' + #125));" }
Test-Case 'the guard file deletes the binary' $false $null { param($g) $g.Replace('Stream.Free;', 'Stream.Free; DeleteFile(Binary);') }
Test-Case 'the guard file opens the binary for creating' $false $null { param($g) $g.Replace('fmOpenReadWrite or fmShareExclusive', 'fmCreate') }
Test-Case 'no in-use guard' $false { param($t) & $setLine $t '#include "in-use-guard.iss"' '' }
Test-Case 'the guard without its install folder check' $false $null { param($g) $g.Replace('function InstallDirChanged(): Boolean;', 'function SomethingElse(): Boolean;') }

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
    # The test setup must decide like the product: the same two lines about closing programs, and no filter
    $closeLines = { param($path) (@(Get-Content -LiteralPath $path | Where-Object { $_ -match '^(CloseApplications|RestartApplications|CloseApplicationsFilter)\s*=' } | ForEach-Object { $_.Trim() }) -join ';') }
    $productClose = & $closeLines $productScript
    Add-Result 'guard: the test setup has the CloseApplications and RestartApplications lines of the product (no, no; no filter)' ($productClose -ceq 'CloseApplications=no;RestartApplications=no' -and (& $closeLines $testScript) -ceq $productClose) $productClose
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
        # The same setup with its in-use check looking at a file that is never there: what Setup does on its own
        $setupOffDir = Join-Path $work 'setup guard off'
        & $Iscc "/DPayloadDir=$payload" '/DGuardOffForTest' "/O$setupOffDir" $testScript *> (Join-Path $work 'iscc-guard-off.log')
        $setupOff = Join-Path $setupOffDir 'in-use-guard-test.exe'
        Add-Result 'guard: the second test setup compiles (in-use check looking the wrong way, for the last part)' ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $setupOff))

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

            # Another folder on the command line: refused before anything is written (the folder page is off, /DIR= is not)
            $root = New-Root 'DIR' $false
            $elsewhere = Join-Path $root 'elsewhere'
            New-Item -ItemType Directory -Path $elsewhere | Out-Null
            [IO.File]::WriteAllText((Join-Path $elsewhere 'second.txt'), 'a file of the same name that was already there', $utf8)
            [IO.File]::WriteAllText((Join-Path $elsewhere 'mine.txt'), 'unrelated', $utf8)
            $before = Get-Tree $root
            $elsewhereBefore = Get-Tree $elsewhere
            $code = Invoke-Program $setup ($silent + "/TESTROOT=$root" + "/DIR=$elsewhere" + "/LOG=$(Join-Path $work 'DIR-install.log')")
            Add-Result 'DIR. another folder given with /DIR=: refused, nothing written there or in the fixed folder' ($code -ne 0 -and (Get-Tree $root) -eq $before -and
                (Read-Log 'DIR-install.log') -match 'install folder guard: not the fixed folder' -and (Read-Log 'DIR-install.log') -notmatch 'Starting the installation process') "exit $code"
            $code = Invoke-Program $setup ($silent + "/TESTROOT=$root" + "/DIR=$(Join-Path $root 'app')" + "/LOG=$(Join-Path $work 'DIR-same-install.log')")
            Add-Result 'DIR. the fixed folder itself given with /DIR=: installs' ($code -eq 0 -and (Test-Path -LiteralPath (Get-Target $root)) -and (Get-Tree $elsewhere) -eq $elsewhereBefore -and
                (Read-Log 'DIR-same-install.log') -match 'install folder guard: the fixed folder') "exit $code"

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

            # H. The in-use check did not notice (as when a host loads the plug-in between the check and the copy):
            # Setup must fail on the file and must not close the other process, whatever the command line says.
            if (Test-Path -LiteralPath $setupOff) {
                foreach ($extra in '', '/CLOSEAPPLICATIONS', '/FORCECLOSEAPPLICATIONS') {
                    $tag = if ($extra) { $extra.TrimStart('/').ToLowerInvariant() } else { 'plain' }
                    $root = New-Root "H $tag" $true
                    $holder = Start-Holder (Get-Target $root) 'image' "race-$tag"
                    $unrelatedBefore = Get-Unrelated $root
                    $arguments = $silent + "/TESTROOT=$root" + "/LOG=$(Join-Path $work "H-$tag-install.log")"
                    if ($extra) { $arguments += $extra }
                    $code = Invoke-Program $setupOff $arguments
                    $log = Read-Log "H-$tag-install.log"
                    Add-Result "H. file in use and the check did not notice, silent $extra : Setup fails, the file in use keeps its content" ($holder.Ready -and $code -ne 0 -and (Sha256 (Get-Target $root)) -eq $oldHash -and
                        (Get-Unrelated $root) -eq $unrelatedBefore -and $log -match 'in-use guard: not installed') "exit $code"
                    Add-Result "H. file in use and the check did not notice, silent $extra : the other process is not closed, the Restart Manager is given no file" ((-not $holder.Process.HasExited) -and
                        $log -notmatch 'Shutting down applications' -and $log -notmatch 'Found [1-9][0-9]* files to register with RestartManager')
                    Stop-Holder $holder
                }
            }
        }
    }
}

# ---------------------------------------------------------------------------------------------------------------
# 3. Guards of build-win.ps1 and package-win.ps1, with made-up build folders (nothing is built or compiled)
# ---------------------------------------------------------------------------------------------------------------
Write-Host '==> 3. build-win.ps1 and package-win.ps1 (made-up build folders)' -ForegroundColor Cyan
$pwsh = (Get-Process -Id $PID).Path
$buildScript = Join-Path $PSScriptRoot 'build-win.ps1'
$packageScript = Join-Path $PSScriptRoot 'package-win.ps1'
$part3 = Join-Path $work 'build and package'
New-Item -ItemType Directory -Path $part3 | Out-Null
$pin = 'a' * 40
$gitFound = [bool] (Get-Command git -CommandType Application -ErrorAction SilentlyContinue)
Add-Result 'build/package: git found (the made-up source folder is a small Git work tree)' $gitFound
if ($gitFound) {
    function Invoke-Git([string] $dir, [string[]] $arguments) {
        & git -C $dir -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false -c core.autocrlf=false @arguments *> $null
        if ($LASTEXITCODE -ne 0) { throw "git $($arguments -join ' ') failed in the test folder" }
    }
    # What package-win.ps1 reads from a product folder: the version, the pin, the licence files, the commit
    function New-FakeSource([string] $dir) {
        New-Item -ItemType Directory -Path (Join-Path $dir 'licenses') -Force | Out-Null
        [IO.File]::WriteAllText((Join-Path $dir 'CMakeLists.txt'), "project(PolyBrisk VERSION 0.2.0 LANGUAGES C CXX)`nset(POLYBRISK_KIT_SDK_COMMIT `"$pin`")`n", $utf8)
        [IO.File]::WriteAllText((Join-Path $dir 'LICENSE'), "a licence for the test`n", $utf8)
        [IO.File]::WriteAllText((Join-Path $dir 'THIRD_PARTY_NOTICES.md'), "notices for the test`n", $utf8)
        [IO.File]::WriteAllText((Join-Path $dir 'licenses\ADDITIONAL_THIRD_PARTY_NOTICES.txt'), "more notices`n", $utf8)
        Invoke-Git $dir @('init', '-q')
        Invoke-Git $dir @('add', '-A')
        Invoke-Git $dir @('commit', '-q', '-m', 'test source')
        return (& git -C $dir rev-parse HEAD | Out-String).Trim()
    }
    # A build folder as build-win.ps1 -Distribution leaves it, with a Windows DLL in place of the plug-in
    function New-FakeBuild([string] $dir, [string] $commit, [string] $sourceDir, [string] $config = 'Release') {
        $bundle = Join-Path $dir "PolyBrisk_artefacts\$config\VST3\POLYBRISK.vst3"
        New-Item -ItemType Directory -Path (Join-Path $bundle 'Contents\Resources'), (Join-Path $bundle 'Contents\x86_64-win'), (Join-Path $dir 'cheebow-build-info') -Force | Out-Null
        $bytes = [IO.File]::ReadAllBytes((Join-Path $env:WINDIR 'System32\version.dll')) + [Text.Encoding]::ASCII.GetBytes("about:$($commit.Substring(0, 7))")
        [IO.File]::WriteAllBytes((Join-Path $bundle 'Contents\x86_64-win\POLYBRISK.vst3'), $bytes)
        [IO.File]::WriteAllText((Join-Path $bundle 'Contents\Resources\moduleinfo.json'), '{ "Name": "POLYBRISK", "Version": "0.2.0", }', $utf8)
        [IO.File]::WriteAllText((Join-Path $bundle 'Plugin.ico'), 'icon', $utf8)
        [IO.File]::WriteAllText((Join-Path $bundle 'desktop.ini'), 'ini', $utf8)
        $cache = @('CMAKE_BUILD_TYPE:STRING=Release', 'CHEEBOW_BUILD_KIND:STRING=Trial', 'CHEEBOW_FORBID_PLUGIN_COPY:BOOL=ON', 'POLYBRISK_COPY_PLUGIN:BOOL=OFF', 'POLYBRISK_DEV_IDENTITY:BOOL=OFF',
                   'POLYBRISK_DISTRIBUTION_BUILD:BOOL=ON', "CMAKE_CACHEFILE_DIR:INTERNAL=$($dir.Replace('\', '/'))", "CMAKE_HOME_DIRECTORY:INTERNAL=$($sourceDir.Replace('\', '/'))")
        [IO.File]::WriteAllLines((Join-Path $dir 'CMakeCache.txt'), $cache, $utf8)
        [IO.File]::WriteAllLines((Join-Path $dir 'polybrisk-kit-source.txt'), @('kind=sdk', "head=$pin", 'pinnedSdkVersion=0.0.0', "pinnedSdkCommit=$pin", 'distribution=ON'), $utf8)
        [IO.File]::WriteAllLines((Join-Path $dir 'cheebow-build-info\CheebowBuildInfo.h'), @('#pragma once', '#define CHEEBOW_BUILD_VERSION "0.2.0"', '#define CHEEBOW_BUILD_KIND "Trial"', "#define CHEEBOW_BUILD_COMMIT `"$($commit.Substring(0, 7))`""), $utf8)
        $files = @(Get-ChildItem -LiteralPath $bundle -Recurse -File | Sort-Object FullName | ForEach-Object { [ordered]@{ path = $_.FullName.Substring($bundle.Length + 1).Replace('\', '/'); bytes = $_.Length; sha256 = (Sha256 $_.FullName) } })
        $record = [ordered]@{ format = 1; product = 'POLYBRISK'; bundle = 'POLYBRISK.vst3'; version = '0.2.0'; buildKind = 'Trial'; config = 'Release'; devIdentity = 'OFF'; distribution = 'ON'
                              sourceCommit = $commit; sourceTree = ('0' * 40); aboutCommit = $commit.Substring(0, 7); shared = [ordered]@{ kind = 'sdk'; version = '0.0.0'; commit = $pin; head = $pin }; files = $files }
        [IO.File]::WriteAllText((Join-Path $dir 'polybrisk-distribution-build.json'), ($record | ConvertTo-Json -Depth 5), $utf8)
        return $bundle
    }
    function Edit-Lines([string] $path, [string] $old, [string] $new) {
        $lines = @(Get-Content -LiteralPath $path)
        if ($lines -cnotcontains $old) { throw "the test could not find '$old' in $(Split-Path -Leaf $path)" }
        [IO.File]::WriteAllLines($path, @($lines | ForEach-Object { if ($_ -ceq $old) { $new } else { $_ } } | Where-Object { $_ -ne '' }), $utf8)
    }
    function Edit-Record([string] $dir, [scriptblock] $change) {
        $path = Join-Path $dir 'polybrisk-distribution-build.json'
        $record = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json -AsHashtable
        & $change $record
        [IO.File]::WriteAllText($path, ($record | ConvertTo-Json -Depth 5), $utf8)
    }
    $source = Join-Path $part3 'source'
    $commit = New-FakeSource $source
    $short = $commit.Substring(0, 7)
    $caseNumber = 0

    # ---- package-win.ps1: each case is a fresh made-up build folder with one thing wrong ----
    function Test-Package([string] $name, [string] $expect, [scriptblock] $change = $null, [hashtable] $with = @{}) {
        $script:caseNumber++
        $dir = Join-Path $part3 "p$($script:caseNumber)"
        $build = Join-Path $dir 'build'
        $config = if ($with.ContainsKey('Config')) { $with['Config'] } else { 'Release' }
        $bundle = New-FakeBuild $build $commit $source $config
        $useSource = $source
        if ($with.ContainsKey('OwnSource')) { $useSource = Join-Path $dir 'source'; Copy-Item -LiteralPath $source -Destination $useSource -Recurse }
        $out = Join-Path $dir 'out'
        $context = @{ Dir = $dir; Build = $build; Bundle = $bundle; Source = $useSource; Out = $out }
        if ($change) { & $change $context }
        $kept = if (Test-Path -LiteralPath $out) { Get-Tree $out } else { $null }
        $useCommit = if ($with.ContainsKey('Commit')) { $with['Commit'] } else { $short }
        $logFile = Join-Path $dir 'package-output.txt'
        & $pwsh -NoProfile -File $packageScript -Vst3Path $context.Bundle -Commit $useCommit -OutDir $out -Source $useSource *> $logFile
        $code = $LASTEXITCODE
        $text = (Get-Content -LiteralPath $logFile -Raw) -replace '\s+', ' '
        $untouched = if ($null -eq $kept) { -not (Test-Path -LiteralPath $out) } else { (Get-Tree $out) -eq $kept }
        $line = @($text -split 'package-win: ' | Select-Object -Last 1)[0]
        Add-Result "package: $name" ($code -eq 1 -and $text -match $expect -and $untouched -and @(Get-ChildItem -LiteralPath $dir -Recurse -Filter *.exe).Count -eq $(if ($with.ContainsKey('ExeThere')) { 1 } else { 0 })) $line.Substring(0, [Math]::Min(110, $line.Length))
    }
    # the control: nothing wrong with the record, so the script goes on to the bundle itself, which is a Windows DLL
    Test-Package 'a made-up build that fits its record gets past the build record (and stops at the bundle, a Windows DLL)' 'files : 4, sizes and SHA-256 as recorded by the build.*licence files unchanged.*not POLYBRISK by CHEEBOW'
    Test-Package 'no build record' 'has no polybrisk-distribution-build\.json' { param($c) Remove-Item -LiteralPath (Join-Path $c.Build 'polybrisk-distribution-build.json') }
    Test-Package 'the record of another build next to this bundle (the binary differs)' 'is not the file the build recorded' { param($c) [IO.File]::AppendAllText((Join-Path $c.Bundle 'Contents\x86_64-win\POLYBRISK.vst3'), 'x') }
    Test-Package 'another file of the bundle differs from the record' 'is not the file the build recorded' { param($c) [IO.File]::WriteAllText((Join-Path $c.Bundle 'Plugin.ico'), 'another icon', $utf8) }
    Test-Package 'a file too many in the bundle' 'does not hold exactly the files' { param($c) [IO.File]::WriteAllText((Join-Path $c.Bundle 'extra.txt'), 'x', $utf8) }
    Test-Package 'the bundle copied out of its build folder' 'is not in the build folder that made it' { param($c) $loose = Join-Path $c.Dir 'loose'; New-Item -ItemType Directory -Path $loose | Out-Null; Copy-Item -LiteralPath $c.Bundle -Destination $loose -Recurse; $c.Bundle = Join-Path $loose 'POLYBRISK.vst3' }
    Test-Package 'a Debug build' 'is a Debug build, not a Release build' $null @{ Config = 'Debug' }
    Test-Package 'the cache says Debug' "does not have the line 'CMAKE_BUILD_TYPE:STRING=Release'" { param($c) Edit-Lines (Join-Path $c.Build 'CMakeCache.txt') 'CMAKE_BUILD_TYPE:STRING=Release' 'CMAKE_BUILD_TYPE:STRING=Debug' }
    Test-Package 'the cache says development identity' "does not have the line 'POLYBRISK_DEV_IDENTITY:BOOL=OFF'" { param($c) Edit-Lines (Join-Path $c.Build 'CMakeCache.txt') 'POLYBRISK_DEV_IDENTITY:BOOL=OFF' 'POLYBRISK_DEV_IDENTITY:BOOL=ON' }
    Test-Package 'the cache has no identity line' "does not have the line 'POLYBRISK_DEV_IDENTITY:BOOL=OFF'" { param($c) Edit-Lines (Join-Path $c.Build 'CMakeCache.txt') 'POLYBRISK_DEV_IDENTITY:BOOL=OFF' '' }
    Test-Package 'the cache says no distribution build' "does not have the line 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=ON'" { param($c) Edit-Lines (Join-Path $c.Build 'CMakeCache.txt') 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=ON' 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=OFF' }
    Test-Package 'the cache says another build kind than the record' "does not have the line 'CHEEBOW_BUILD_KIND:STRING=Trial'" { param($c) Edit-Lines (Join-Path $c.Build 'CMakeCache.txt') 'CHEEBOW_BUILD_KIND:STRING=Trial' 'CHEEBOW_BUILD_KIND:STRING=Dev' }
    Test-Package 'the cache of another build folder' 'was written for another build folder' { param($c) Edit-Lines (Join-Path $c.Build 'CMakeCache.txt') "CMAKE_CACHEFILE_DIR:INTERNAL=$($c.Build.Replace('\', '/'))" 'CMAKE_CACHEFILE_DIR:INTERNAL=C:/another/build' }
    Test-Package 'a local shared library in the cache' 'used a local CheebowAudioKit' { param($c) [IO.File]::AppendAllText((Join-Path $c.Build 'CMakeCache.txt'), "FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT:PATH=C:/local/kit`n") }
    Test-Package 'the shared library is a local one (not kind=sdk)' "does not have the line 'kind=sdk'" { param($c) Edit-Lines (Join-Path $c.Build 'polybrisk-kit-source.txt') 'kind=sdk' 'kind=local-kit-matching' }
    Test-Package 'the shared library was not checked as a distribution build' "does not have the line 'distribution=ON'" { param($c) Edit-Lines (Join-Path $c.Build 'polybrisk-kit-source.txt') 'distribution=ON' '' }
    Test-Package 'the shared library is not the pinned commit' "does not have the line 'pinnedSdkCommit=" { param($c) Edit-Lines (Join-Path $c.Build 'polybrisk-kit-source.txt') "pinnedSdkCommit=$pin" ('pinnedSdkCommit=' + ('b' * 40)) }
    Test-Package 'the record says development identity' 'not of the release identity' { param($c) Edit-Record $c.Build { param($r) $r['devIdentity'] = 'ON' } }
    Test-Package 'the record says no distribution build' 'not of a distribution build' { param($c) Edit-Record $c.Build { param($r) $r['distribution'] = 'OFF' } }
    Test-Package 'the record says Debug' 'build, not Release' { param($c) Edit-Record $c.Build { param($r) $r['config'] = 'Debug' } }
    Test-Package 'the record names another shared library' 'does not name the pinned CheebowAudioKit-Shared' { param($c) Edit-Record $c.Build { param($r) $r['shared']['commit'] = 'b' * 40 } }
    Test-Package 'the record without its list of files' "has no 'files'" { param($c) Edit-Record $c.Build { param($r) $r.Remove('files') } }
    Test-Package 'the commit given is not the commit of the build' 'not of 0000000' $null @{ Commit = '0000000' }
    Test-Package 'the About information of the build folder is of another commit' 'CheebowBuildInfo\.h of the build folder' { param($c) Edit-Lines (Join-Path $c.Build 'cheebow-build-info\CheebowBuildInfo.h') ('#define CHEEBOW_BUILD_COMMIT "' + $short + '"') '#define CHEEBOW_BUILD_COMMIT "1234567"' }
    Test-Package 'the About information of the build folder is of another build kind' 'CheebowBuildInfo\.h of the build folder' { param($c) Edit-Lines (Join-Path $c.Build 'cheebow-build-info\CheebowBuildInfo.h') '#define CHEEBOW_BUILD_KIND "Trial"' '#define CHEEBOW_BUILD_KIND "Dev"' }
    Test-Package 'the binary does not hold the commit of its About panel' 'does not hold the commit' { param($c)
        $binary = Join-Path $c.Bundle 'Contents\x86_64-win\POLYBRISK.vst3'
        [IO.File]::WriteAllBytes($binary, [IO.File]::ReadAllBytes((Join-Path $env:WINDIR 'System32\version.dll')))
        Edit-Record $c.Build { param($r) foreach ($f in $r['files']) { if ($f['path'] -ceq 'Contents/x86_64-win/POLYBRISK.vst3') { $f['bytes'] = (Get-Item -LiteralPath $binary).Length; $f['sha256'] = Sha256 $binary } } } }
    Test-Package 'the product folder is at another commit than the build' 'is at commit' { param($c) [IO.File]::WriteAllText((Join-Path $c.Source 'later.txt'), 'x', $utf8); Invoke-Git $c.Source @('add', '-A'); Invoke-Git $c.Source @('commit', '-q', '-m', 'later') } @{ OwnSource = $true }
    Test-Package 'a licence file of the product folder was changed' 'licence files of the product folder are not the ones of commit' { param($c) [IO.File]::AppendAllText((Join-Path $c.Source 'LICENSE'), 'changed') } @{ OwnSource = $true }
    Test-Package 'a file was added to licenses' 'licence files of the product folder are not the ones of commit' { param($c) [IO.File]::WriteAllText((Join-Path $c.Source 'licenses\extra.txt'), 'x', $utf8) } @{ OwnSource = $true }
    # nothing that is already in the output folder is replaced: the installer, its records, the log, a staging folder
    $installerName = "POLYBRISK-0.2.0-Windows-x64-TEST-UNSIGNED-$short"
    foreach ($existing in "$installerName.exe", "$installerName.exe.sha256", "$installerName.exe.files.txt", "$installerName.iscc.log", '_docs\LICENSE.txt', 'something else.txt') {
        $with = if ($existing.EndsWith('.exe')) { @{ ExeThere = $true } } else { @{} }
        Test-Package "the output folder already holds $($existing -replace [regex]::Escape($short), '<commit>')" 'the output folder is not empty' { param($c)
            $path = Join-Path $c.Out $existing
            New-Item -ItemType Directory -Path (Split-Path -Parent $path) -Force | Out-Null
            [IO.File]::WriteAllText($path, 'an earlier result', $utf8) }.GetNewClosure() $with
    }

    # ---- build-win.ps1: a build folder of the other purpose is refused before anything is touched ----
    function Test-Build([string] $name, [string] $expect, [string[]] $cacheLines, [string[]] $arguments) {
        $script:caseNumber++
        $build = Join-Path $part3 "b$($script:caseNumber)"
        if ($null -ne $cacheLines) {
            New-Item -ItemType Directory -Path $build | Out-Null
            if ($cacheLines.Count -gt 0) { [IO.File]::WriteAllLines((Join-Path $build 'CMakeCache.txt'), $cacheLines, $utf8) }
            [IO.File]::WriteAllText((Join-Path $build 'build.ninja'), 'what an earlier build left', $utf8)
        }
        $before = Get-Tree $build
        $logFile = Join-Path $part3 "b$($script:caseNumber)-output.txt"
        & $pwsh -NoProfile -File $buildScript -Source $source -BuildDir $build @arguments *> $logFile
        $code = $LASTEXITCODE
        $text = (Get-Content -LiteralPath $logFile -Raw) -replace '\s+', ' '
        $line = @($text -split 'build-win: ' | Select-Object -Last 1)[0]
        Add-Result "build: $name" ($code -eq 1 -and $text -match $expect -and (Get-Tree $build) -eq $before -and $text -notmatch 'Visual Studio developer environment') $line.Substring(0, [Math]::Min(110, $line.Length))
    }
    $sourceLine = "CMAKE_HOME_DIRECTORY:INTERNAL=$($source.Replace('\', '/'))"
    $distributionCache = @('CMAKE_BUILD_TYPE:STRING=Release', 'CHEEBOW_BUILD_KIND:STRING=Trial', 'POLYBRISK_DEV_IDENTITY:BOOL=OFF', 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=ON', $sourceLine)
    $developmentCache = @('CMAKE_BUILD_TYPE:STRING=Release', 'CHEEBOW_BUILD_KIND:STRING=', 'POLYBRISK_DEV_IDENTITY:BOOL=ON', 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=OFF', $sourceLine)
    Test-Build 'a development build into a folder of a distribution build' 'POLYBRISK_DISTRIBUTION_BUILD=ON, and this is a development build.*one purpose only' $distributionCache @()
    Test-Build 'a distribution build into a folder of a development build' 'POLYBRISK_DISTRIBUTION_BUILD=OFF, and this is a distribution build.*one purpose only' $developmentCache @('-Distribution', '-BuildKind', 'Trial')
    Test-Build 'a development build into a folder that kept the release identity' 'POLYBRISK_DEV_IDENTITY=OFF, and this is a development build' @('CMAKE_BUILD_TYPE:STRING=Release', 'POLYBRISK_DEV_IDENTITY:BOOL=OFF', 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=OFF', $sourceLine) @()
    Test-Build 'a development build into a folder whose identity is not recorded' 'POLYBRISK_DEV_IDENTITY=\(not set\)' @('CMAKE_BUILD_TYPE:STRING=Release', 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=OFF', $sourceLine) @()
    Test-Build 'a distribution build into a folder that kept the development identity' 'POLYBRISK_DEV_IDENTITY=ON, and this is a distribution build' @('CMAKE_BUILD_TYPE:STRING=Release', 'CHEEBOW_BUILD_KIND:STRING=Trial', 'POLYBRISK_DEV_IDENTITY:BOOL=ON', 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=ON', $sourceLine) @('-Distribution', '-BuildKind', 'Trial')
    Test-Build 'a Release-kind build into a folder of a Trial build' 'CHEEBOW_BUILD_KIND=Trial, and this is a distribution build \(CHEEBOW_BUILD_KIND=Release\)' $distributionCache @('-Distribution', '-BuildKind', 'Release')
    Test-Build 'a distribution build into a folder configured as Debug' 'CMAKE_BUILD_TYPE=Debug, and this is a distribution build' @('CMAKE_BUILD_TYPE:STRING=Debug', 'CHEEBOW_BUILD_KIND:STRING=Trial', 'POLYBRISK_DEV_IDENTITY:BOOL=OFF', 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=ON', $sourceLine) @('-Distribution', '-BuildKind', 'Trial')
    Test-Build 'a build folder of another source folder' 'configured for another source folder' @('CMAKE_BUILD_TYPE:STRING=Release', 'POLYBRISK_DEV_IDENTITY:BOOL=ON', 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=OFF', 'CMAKE_HOME_DIRECTORY:INTERNAL=C:/another/source') @()
    Test-Build 'a distribution build into a folder that no build configured' 'a distribution build needs a new folder' @() @('-Distribution', '-BuildKind', 'Trial')
    Test-Build 'a distribution build as Debug' '-Distribution builds the Release configuration only' $null @('-Distribution', '-BuildKind', 'Trial', '-Config', 'Debug')
    Test-Build 'a Release-kind build as RelWithDebInfo' '-Distribution builds the Release configuration only' $null @('-Distribution', '-BuildKind', 'Release', '-Config', 'RelWithDebInfo')
    Test-Build 'a distribution build without a build kind' '-Distribution needs -BuildKind' $null @('-Distribution')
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
else {
    # Only the folder this run made: under the temporary folder, with the name and the random part given above
    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
    if ((Split-Path -Parent $work) -ieq $tempRoot -and (Split-Path -Leaf $work) -cmatch '^polybrisk installer test テスト [0-9a-f]{8}$') { Remove-Item -LiteralPath $work -Recurse -Force }
    else { Write-Host "not removed (not the folder this run made): $work" -ForegroundColor Yellow }
}
exit $(if ($failed.Count) { 1 } else { 0 })
