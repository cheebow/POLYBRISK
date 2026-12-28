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
    product installer is made or run (the product script is compiled once with made-up files and with the
    output switched off, to see that its code compiles: no installer file comes out of that).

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
# The guards of M11.1-8b: whose bundle it is, the version, the Microsoft Visual C++ runtime. They only read.
$dropCall = { param($g, $line) $g.Replace('  ' + $line + $lf, '  ' + ($line -replace '\(.*\)', '(X)' -replace '^(else )?if \w+', '$1if False') + $lf) }
Test-Case 'PrepareToInstall does not ask whose bundle it is' $false $null { param($g) $g.Replace("  else if ExistingBundleUnknown() then$lf    Result := FmtMessage(CustomMessage('UnknownBundle'), [BundleFolder()])$lf", '') }
Test-Case 'PrepareToInstall does not ask for the installed version' $false $null { param($g) $g.Replace("  else if NewerVersionInstalled(InstalledText) then$lf    Result := FmtMessage(CustomMessage('NewerInstalled'), [InstalledText, IncomingVersion()])$lf", '') }
Test-Case 'PrepareToInstall does not ask for the runtime' $false $null { param($g) $g.Replace("  else if RuntimeUnusable() then$lf    Result := FmtMessage(CustomMessage('RuntimeMissing'), [MinRuntimeVersion()])$lf", '') }
Test-Case 'PrepareToInstall does not ask whether the plug-in is in use' $false $null { param($g) $g.Replace("  else if GuardedBinaryInUse() then$lf    Result := CustomMessage('PluginInUse');", ';') }
Test-Case 'PrepareToInstall asks the guards in another order' $false $null { param($g) $g.Replace('else if ExistingBundleUnknown() then', 'else if TEMP() then').Replace('else if RuntimeUnusable() then', 'else if ExistingBundleUnknown() then').Replace('else if TEMP() then', 'else if RuntimeUnusable() then') }
Test-Case 'the ownership guard is missing' $false $null { param($g) $g.Replace('function ExistingBundleUnknown(): Boolean;', 'function SomethingElse(): Boolean;') }
Test-Case 'the runtime guard skips one file of the runtime' $false $null { param($g) $g.Replace("  if RuntimeFileUnusable('msvcp140.dll') then$lf    Result := True;$lf", '') }
Test-Case 'the runtime guard looks at another file' $false $null { param($g) $g.Replace("RuntimeFileUnusable('vcruntime140_1.dll')", "RuntimeFileUnusable('kernel32.dll')") }
Test-Case 'the ownership guard moves the unknown bundle away' $false $null { param($g) $g.Replace("  Result := True;$lf  if not DirExists(Folder) then", "  Result := True;$lf  RenameFile(Folder, Folder + '.old');$lf  if not DirExists(Folder) then") }
Test-Case 'the ownership guard deletes the unknown bundle' $false $null { param($g) $g.Replace("  Result := True;$lf  if not DirExists(Folder) then", "  Result := True;$lf  DelTree(Folder, True, True, True);$lf  if not DirExists(Folder) then") }
Test-Case 'the runtime guard downloads the runtime' $false $null { param($g) $g.Replace("  Result := RuntimeFileUnusable('vcruntime140.dll');", "  DownloadTemporaryFile('https://example.invalid/vc_redist.x64.exe', 'vc.exe', '', nil);$lf  Result := RuntimeFileUnusable('vcruntime140.dll');") }
Test-Case 'the runtime guard starts a program' $false $null { param($g) $g.Replace("  Result := RuntimeFileUnusable('vcruntime140.dll');", "  ShellExec('open', 'https://example.invalid/', '', '', SW_SHOW, ewNoWait, ErrorCode);$lf  Result := RuntimeFileUnusable('vcruntime140.dll');") }
Test-Case 'the runtime is looked for in a folder decided at run time' $false { param($t) $t.Replace("ExpandConstant('{sys}')", "ExpandConstant('{param:SYS}')") }
Test-Case 'the runtime is looked for in the 32-bit system folder' $false { param($t) $t.Replace("ExpandConstant('{sys}')", "ExpandConstant('{syswow64}')") }
$registryLine = "  if not RegQueryStringValue(HKLM, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{C854B1D9-CCE3-40EB-B330-EEA6935459A1}_is1', 'Inno Setup: App Path', Result) then"
Add-Result 'static: the registry line of the test is the line of the product' ([IO.File]::ReadAllText($productScript).Contains($lf + $registryLine + $lf))
Test-Case 'the registry is read under another product' $false { param($t) $t.Replace('{C854B1D9-CCE3-40EB-B330-EEA6935459A1}_is1', '{00000000-0000-0000-0000-000000000000}_is1') }
Test-Case 'the registry is read under a key without the AppId' $false { param($t) $t.Replace('\{C854B1D9-CCE3-40EB-B330-EEA6935459A1}_is1', '') }
Test-Case 'another value of the registry is read' $false { param($t) $t.Replace("'Inno Setup: App Path'", "'UninstallString'") }
Test-Case 'the registry of the user is read (HKCU)' $false { param($t) $t.Replace('RegQueryStringValue(HKLM, ', 'RegQueryStringValue(HKCU, ') }
Test-Case 'the registry is read a second time' $false { param($t) $t.Replace($registryLine + $lf, $registryLine + $lf + "    Result := '';" + $lf + $registryLine + $lf) }
Test-Case 'the registry is not read (every bundle would count as unknown, or none)' $false { param($t) $t.Replace($registryLine + $lf + "    Result := '';" + $lf, '') }
Test-Case 'the registry is written' $false { param($t) $t.Replace($registryLine + $lf, "  RegWriteStringValue(HKLM, 'Software\X', 'a', 'b');" + $lf + $registryLine + $lf) }
Test-Case 'a registry key is deleted' $false { param($t) $t.Replace($registryLine + $lf, "  RegDeleteKeyIncludingSubkeys(HKLM, 'Software\X');" + $lf + $registryLine + $lf) }
Test-Case 'the bundle is recognised by another text' $false { param($t) $t.Replace("Result := '""Name"": ""{#AppName}"",';", "Result := '{#AppName}';") }
Test-Case 'the bundle folder of the guard is another folder' $false { param($t) $t.Replace("  Result := ExpandConstant('{commoncf64}\VST3\{#BundleName}');", "  Result := ExpandConstant('{commoncf64}\VST3');") }
Test-Case 'the needed runtime version is not passed (MinRuntime with a default)' $false { param($t) & $setLine $t '  #error MinRuntime is not defined: use scripts\package-win.ps1' '  #define MinRuntime "0"' }
Test-Case 'a message this installer does not have' $false { param($t) & $setLine $t '[Dirs]' ('english.Extra=x' + $lf + $lf + '[Dirs]') }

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
        [IO.File]::WriteAllText((Join-Path $payload 'moduleinfo.json'), '{ "Name": "GUARDTEST", "Version": "new", }', $utf8)
        # The versions of the two dummy files, as Setup reads them (four numbers)
        $versionOf = { param($path) $v = (Get-Item -LiteralPath $path).VersionInfo; [int[]] @($v.FileMajorPart, $v.FileMinorPart, $v.FileBuildPart, $v.FilePrivatePart) }
        $oldVersion = & $versionOf $oldSource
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
        # The product script itself: does its code compile? Made-up files, and /O- (no output): no installer file is
        # written, so nothing that could install into the real plug-in folder exists afterwards.
        $productTry = Join-Path $work 'product compile'
        New-Item -ItemType Directory -Path (Join-Path $productTry 'bundle\Contents\x86_64-win'), (Join-Path $productTry 'bundle\Contents\Resources'), (Join-Path $productTry 'docs\licenses'), (Join-Path $productTry 'out') -Force | Out-Null
        foreach ($madeUp in 'bundle\Contents\x86_64-win\POLYBRISK.vst3', 'bundle\Contents\Resources\moduleinfo.json', 'bundle\Plugin.ico', 'bundle\desktop.ini', 'docs\LICENSE.txt', 'docs\README-Windows.md', 'docs\licenses\notices.txt') {
            [IO.File]::WriteAllText((Join-Path $productTry $madeUp), 'made up for the compile test', $utf8)
        }
        $productLog = Join-Path $work 'iscc-product.log'
        & $Iscc "/DBundleDir=$(Join-Path $productTry 'bundle')" "/DDocsDir=$(Join-Path $productTry 'docs')" '/DAppVersion=0.0.0' '/DVersionLabel=0.0.0 (compile test)' '/DMinRuntime=14.0' '/DOutputName=compile-test' '/O-' $productScript *> $productLog
        $productCode = $LASTEXITCODE
        Add-Result 'product script: polybrisk.iss compiles with the guards (made-up files, output off: no installer file is written)' ($productCode -eq 0 -and (Get-Content -LiteralPath $productLog -Raw) -match 'Successful compile' -and
            @(Get-ChildItem -LiteralPath $work -Recurse -Filter 'compile-test*').Count -eq 0 -and @(Get-ChildItem -LiteralPath (Join-Path $installerDir '.') -Recurse -Filter '*.exe').Count -eq 0) "exit $productCode"
        & $Iscc "/DBundleDir=$(Join-Path $productTry 'bundle')" "/DDocsDir=$(Join-Path $productTry 'docs')" '/DAppVersion=0.0.0' '/DOutputName=compile-test' '/O-' $productScript *> (Join-Path $work 'iscc-product-no-runtime.log')
        Add-Result 'product script: without the needed runtime version (MinRuntime) it does not compile' ($LASTEXITCODE -ne 0 -and (Get-Content -LiteralPath (Join-Path $work 'iscc-product-no-runtime.log') -Raw) -match 'MinRuntime is not defined')

        if (Test-Path -LiteralPath $setup) {
            $silent = '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
            # <root>.aux stands for what the product reads from Windows: the runtime files (here: copies of a Windows
            # DLL under the three names, so the test does not depend on what this PC has installed) and the folder
            # an earlier installation registered. It lies next to the root, so that Get-Tree of the root shows only
            # what a setup may change.
            $runtimeNames = 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll'
            function Get-Aux([string] $root) { $root + '.aux' }
            # the registered folder is given as a name under the root, in plain letters (see the test setup)
            function Set-Registered([string] $root, [string] $name) { [IO.File]::WriteAllText((Join-Path (Get-Aux $root) 'registered.txt'), $name + "`r`n", $utf8) }
            function New-Root([string] $name, [bool] $withOldFiles) {
                $root = Join-Path $work "root $name"
                New-Item -ItemType Directory -Path $root | Out-Null
                New-Item -ItemType Directory -Path (Join-Path (Get-Aux $root) 'sys') -Force | Out-Null
                foreach ($runtimeName in $runtimeNames) { Copy-Item -LiteralPath $oldSource -Destination (Join-Path (Get-Aux $root) "sys\$runtimeName") }
                if ($withOldFiles) {
                    Set-Registered $root 'app'
                    New-Item -ItemType Directory -Path (Join-Path $root 'app\Contents\x86_64-win'), (Join-Path $root 'app\Contents\Resources') -Force | Out-Null
                    [IO.File]::WriteAllText((Join-Path $root 'app\Contents\Resources\moduleinfo.json'), '{ "Name": "GUARDTEST", "Version": "old", }', $utf8)
                    Copy-Item -LiteralPath $oldSource -Destination (Join-Path $root 'app\Contents\x86_64-win\Guarded.vst3')
                    [IO.File]::WriteAllText((Join-Path $root 'app\second.txt'), 'OLD second file', $utf8)
                    [IO.File]::WriteAllText((Join-Path $root 'app\user-note.txt'), 'a file the installer does not know', $utf8)
                    [IO.File]::WriteAllText((Join-Path $root 'app\Contents\x86_64-win\user-preset.json'), '{"mine": true}', $utf8)
                }
                return $root
            }
            function Get-Target([string] $root) { Join-Path $root 'app\Contents\x86_64-win\Guarded.vst3' }
            # the fake runtime files have the version of a Windows DLL, so "needed" is 1.0 unless a test says otherwise
            function Invoke-Setup([string] $root, [string] $log, [string[]] $extra = @()) {
                $arguments = $silent + "/TESTROOT=$root" + "/LOG=$(Join-Path $work $log)"
                if (@($extra | Where-Object { $_ -like '/TESTMINRUNTIME=*' }).Count -eq 0) { $arguments += '/TESTMINRUNTIME=1.0' }
                Invoke-Program $setup ($arguments + $extra)
            }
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
            $code = Invoke-Program $setup ($silent + "/TESTROOT=$root" + '/TESTMINRUNTIME=1.0' + "/DIR=$elsewhere" + "/LOG=$(Join-Path $work 'DIR-install.log')")
            Add-Result 'DIR. another folder given with /DIR=: refused, nothing written there or in the fixed folder' ($code -ne 0 -and (Get-Tree $root) -eq $before -and
                (Read-Log 'DIR-install.log') -match 'install folder guard: not the fixed folder' -and (Read-Log 'DIR-install.log') -notmatch 'Starting the installation process') "exit $code"
            $code = Invoke-Program $setup ($silent + "/TESTROOT=$root" + '/TESTMINRUNTIME=1.0' + "/DIR=$(Join-Path $root 'app')" + "/LOG=$(Join-Path $work 'DIR-same-install.log')")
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

            # ---- M11.1-8b: whose bundle it is, the installed version, the Microsoft Visual C++ runtime ----
            # Each refusal: Setup ends with an error, the root is exactly as before, the installation never started.
            function Test-Refused([string] $name, [string] $root, [string] $log, [string] $expect, [string[]] $extra = @()) {
                $before = Get-Tree $root
                $auxBefore = Get-Tree (Get-Aux $root)
                $code = Invoke-Setup $root $log $extra
                $text = Read-Log $log
                Add-Result $name ($code -ne 0 -and (Get-Tree $root) -eq $before -and (Get-Tree (Get-Aux $root)) -eq $auxBefore -and $text -match $expect -and $text -notmatch 'Starting the installation process' -and
                    $text -notmatch 'in-use guard:') "exit $code"
            }
            function Test-Installed([string] $name, [string] $root, [string] $log, [string] $expect, [string[]] $extra = @()) {
                $code = Invoke-Setup $root $log $extra
                Add-Result $name ($code -eq 0 -and (Sha256 (Get-Target $root)) -eq $newHash -and (Read-Log $log) -match $expect) "exit $code"
            }
            $bundleFiles = 'app\Contents\x86_64-win\Guarded.vst3', 'app\Contents\Resources\moduleinfo.json'

            # O. Whose bundle is it? A bundle that cannot be shown to be this product's own is never replaced.
            $root = New-Root 'O1 not registered' $true
            Remove-Item -LiteralPath (Join-Path (Get-Aux $root) 'registered.txt')
            Test-Refused 'O1. a bundle is there and no installation of this product is registered: refused, nothing changed' $root 'O1-install.log' 'ownership guard: UNKNOWN, no installation of this product is registered'
            $root = New-Root 'O2 other folder' $true
            Set-Registered $root 'another place'
            Test-Refused 'O2. a bundle is there and the registered installation is in another folder: refused' $root 'O2-install.log' 'ownership guard: UNKNOWN, no installation of this product is registered'
            $root = New-Root 'O3 no marker' $true
            Remove-Item -LiteralPath (Join-Path $root 'app\Contents\Resources\moduleinfo.json')
            Test-Refused 'O3. registered, but the bundle has no file that names the product: refused' $root 'O3-install.log' 'ownership guard: UNKNOWN, the bundle has no file that names the product'
            $root = New-Root 'O4 other product' $true
            [IO.File]::WriteAllText((Join-Path $root 'app\Contents\Resources\moduleinfo.json'), '{ "Name": "GUARDTEST Dev", "Version": "old", }', $utf8)
            Test-Refused 'O4. registered, but the bundle names another product (a name that only begins like ours): refused' $root 'O4-install.log' 'ownership guard: UNKNOWN, the bundle does not name this product'
            $root = New-Root 'O5 a file' $false
            [IO.File]::WriteAllText((Join-Path $root 'app'), 'a file where the bundle folder would be', $utf8)
            Test-Refused 'O5. a file is in the place of the bundle folder: refused' $root 'O5-install.log' 'ownership guard: UNKNOWN, a file is in the place of the bundle folder'
            $root = New-Root 'O6 empty folder' $false
            New-Item -ItemType Directory -Path (Join-Path $root 'app') | Out-Null
            Test-Refused 'O6. an empty bundle folder nobody registered: refused (the safe side; the user removes the empty folder)' $root 'O6-install.log' 'ownership guard: UNKNOWN, no installation of this product is registered'
            $root = New-Root 'O7 no version' $true
            [IO.File]::WriteAllText((Get-Target $root), 'not a program file', $utf8)
            Test-Refused 'O7. registered and named, but the binary has no version (not a program file): refused' $root 'O7-install.log' 'ownership guard: UNKNOWN, the binary of the bundle has no version'
            $root = New-Root 'O8 someone elses files' $true
            Remove-Item -LiteralPath (Join-Path (Get-Aux $root) 'registered.txt')
            $elseBefore = ($bundleFiles | ForEach-Object { Sha256 (Join-Path $root $_) }) -join ';'
            Test-Refused 'O8. an unregistered bundle with files of the same names: none of them is replaced' $root 'O8-install.log' 'ownership guard: UNKNOWN'
            Add-Result 'O8. the files of the unregistered bundle have their content' ((($bundleFiles | ForEach-Object { Sha256 (Join-Path $root $_) }) -join ';') -eq $elseBefore)
            Add-Result 'O8. the message names the folder and says nothing was changed' ((Read-Log 'O8-install.log') -match 'TEST: a bundle that is not this product''s own is there: .*root O8 someone elses files\\app\. Nothing has been changed')
            # ours: registered for the fixed folder (written in another case), named, with a version
            $root = New-Root 'O9 ours' $true
            Set-Registered $root 'APP'
            Test-Installed 'O9. registered (folder written in capitals), named, with a version: it is updated' $root 'O9-install.log' 'ownership guard: installed by this product'
            $root = New-Root 'O10 binary gone' $true
            Remove-Item -LiteralPath (Get-Target $root)
            Test-Installed 'O10. our bundle whose binary is gone: it is installed again' $root 'O10-install.log' 'ownership guard: installed by this product'
            $root = New-Root 'O11 registered only' $false
            Set-Registered $root 'app'
            Test-Installed 'O11. registered, but no bundle folder (removed by hand): it is installed' $root 'O11-install.log' 'ownership guard: nothing there yet'
            # the uninstaller is not hindered by a lost registration or a missing runtime: it removes what it installed
            $root = New-Root 'O12 uninstall' $false
            $code = Invoke-Setup $root 'O12-install.log'
            Remove-Item -LiteralPath (Join-Path (Get-Aux $root) 'sys\msvcp140.dll')
            $code2 = Invoke-Uninstall $root 'O12-uninstall.log'
            Add-Result 'O12. the uninstaller works without a registration and without the runtime' ($code -eq 0 -and $code2 -eq 0 -and -not (Test-Path -LiteralPath (Get-Target $root))) "exit $code, $code2"

            # V. An older Setup never replaces a newer plug-in. The installed dummy has the version of a Windows DLL.
            $oldText = $oldVersion -join '.'
            Add-Result "V. the installed dummy has a version the test can go below ($oldText)" ($oldVersion[0] -ge 1 -and $oldVersion[0] -lt 30000)
            $lower = @((@(($oldVersion[0] - 1), 65535, 65535, 65535) -join '.'), "$($oldVersion[0]).0", '0.0.1')
            if ($oldVersion[3] -gt 0) { $lower += (@($oldVersion[0], $oldVersion[1], $oldVersion[2], ($oldVersion[3] - 1)) -join '.') }
            if ($oldVersion[2] -gt 0) { $lower += (@($oldVersion[0], $oldVersion[1], ($oldVersion[2] - 1), 65535) -join '.') }
            $number = 0
            foreach ($version in $lower) {
                $number++
                $root = New-Root "V1 lower $number" $true
                Test-Refused "V1. this setup is version $version, installed is $oldText : refused (no downgrade), nothing changed" $root "V1-$number-install.log" 'version guard: NEWER INSTALLED' @("/TESTVERSION=$version")
            }
            Add-Result 'V1. the message names both versions' ((Read-Log 'V1-1-install.log') -match ('TEST: a newer version is installed \(installed: ' + [regex]::Escape($oldText) + ', this setup: ' + [regex]::Escape($lower[0]) + '\)'))
            $root = New-Root 'V2 same' $true
            Test-Installed "V2. the same version ($oldText): installed again" $root 'V2-install.log' 'version guard: installed .* not a downgrade' @("/TESTVERSION=$oldText")
            $higher = @((@($oldVersion[0], $oldVersion[1], $oldVersion[2], ($oldVersion[3] + 1)) -join '.'), "$($oldVersion[0] + 1).0.0")
            $number = 0
            foreach ($version in $higher) {
                $number++
                $root = New-Root "V3 higher $number" $true
                Test-Installed "V3. this setup is version $version, installed is $oldText : updated" $root "V3-$number-install.log" 'version guard: installed .* not a downgrade' @("/TESTVERSION=$version")
            }
            $root = New-Root 'V4 unreadable' $true
            Test-Refused 'V4. the version of this setup cannot be read: refused (the safe side)' $root 'V4-install.log' 'version guard: the version of this Setup cannot be read' @('/TESTVERSION=1.x.0')
            # A first number of 32768 or more: Setup compares the packed versions as signed numbers, so such a
            # version counts as lower than every ordinary one. An installed plug-in then looks newer and Setup
            # stops: the safe side. (No version of this product comes near that number.)
            $root = New-Root 'V4b huge' $true
            Test-Refused 'V4b. this setup has a first version number of 40000: refused (compared as a signed number; the safe side)' $root 'V4b-install.log' 'version guard: NEWER INSTALLED' @('/TESTVERSION=40000.0.0')
            $root = New-Root 'V5 new' $false
            Test-Installed 'V5. nothing installed: any version is installed (a low one here)' $root 'V5-install.log' 'version guard: not installed' @('/TESTVERSION=0.0.1')
            # after a newer setup, the older one is refused; the newer file stays
            $root = New-Root 'V6 round' $false
            $newVersion = & $versionOf $newSource
            $code = Invoke-Setup $root 'V6-install.log' @("/TESTVERSION=$($newVersion -join '.')")
            Set-Registered $root 'app'
            Test-Refused "V6. installed by a setup of $($newVersion -join '.'), then a setup of 0.9.0: refused, the newer file stays" $root 'V6-older-install.log' 'version guard: NEWER INSTALLED' @('/TESTVERSION=0.9.0')
            Add-Result 'V6. the newer file is still there' ($code -eq 0 -and (Sha256 (Get-Target $root)) -eq $newHash)

            # R. The Microsoft Visual C++ runtime: Setup looks, says what is missing and installs nothing.
            foreach ($runtimeName in $runtimeNames) {
                foreach ($fresh in $true, $false) {
                    $kind = if ($fresh) { 'new' } else { 'update' }
                    $root = New-Root "R1 $runtimeName $kind" (-not $fresh)
                    Remove-Item -LiteralPath (Join-Path (Get-Aux $root) "sys\$runtimeName")
                    Test-Refused "R1. $runtimeName is missing ($kind installation): refused, nothing written" $root "R1-$runtimeName-$kind-install.log" ('runtime guard: MISSING: .*' + [regex]::Escape($runtimeName))
                }
            }
            $root = New-Root 'R2 none' $false
            foreach ($runtimeName in $runtimeNames) { Remove-Item -LiteralPath (Join-Path (Get-Aux $root) "sys\$runtimeName") }
            Test-Refused 'R2. no runtime at all: refused' $root 'R2-install.log' 'runtime guard: MISSING'
            Add-Result 'R2. the log names each of the three files; the message names the needed version' (@([regex]::Matches((Read-Log 'R2-install.log'), 'runtime guard: MISSING')).Count -eq 3 -and
                (Read-Log 'R2-install.log') -match 'TEST: the runtime 1\.0 or later was not found' -and -not (Test-Path -LiteralPath (Join-Path $root 'app')))
            $root = New-Root 'R3 too old' $false
            $tooNew = "$($oldVersion[0]).$($oldVersion[1]).$($oldVersion[2]).$($oldVersion[3] + 1)"
            Test-Refused "R3. the runtime is older than needed (needed $tooNew, found $oldText): refused" $root 'R3-install.log' 'runtime guard: TOO OLD' @("/TESTMINRUNTIME=$tooNew")
            $root = New-Root 'R4 exact' $false
            Test-Installed "R4. the runtime is exactly the needed version ($oldText): installed" $root 'R4-install.log' 'runtime guard: found' @("/TESTMINRUNTIME=$oldText")
            $root = New-Root 'R5 no version' $false
            [IO.File]::WriteAllText((Join-Path (Get-Aux $root) 'sys\vcruntime140.dll'), 'not a program file', $utf8)
            Test-Refused 'R5. a runtime file without a version (not a program file): refused' $root 'R5-install.log' 'runtime guard: NO VERSION'
            $root = New-Root 'R6 unreadable need' $false
            Test-Refused 'R6. the needed version cannot be read: refused (the safe side)' $root 'R6-install.log' 'runtime guard: the needed version cannot be read' @('/TESTMINRUNTIME=fourteen')
            $root = New-Root 'R7 then installed' $false
            Remove-Item -LiteralPath (Join-Path (Get-Aux $root) 'sys\msvcp140.dll')
            Test-Refused 'R7. the runtime is missing: refused' $root 'R7-first-install.log' 'runtime guard: MISSING'
            Copy-Item -LiteralPath $oldSource -Destination (Join-Path (Get-Aux $root) 'sys\msvcp140.dll')
            Test-Installed 'R7. after the runtime was installed: the same setup installs' $root 'R7-second-install.log' 'runtime guard: found'
            # nothing is downloaded or started: the log of a refusal has no trace of either
            Add-Result 'R. a refused setup downloads nothing and starts nothing' ((Read-Log 'R2-install.log') -notmatch '(?i)download|Exec|ShellExec|Spawning')

            # H. The in-use check did not notice (as when a host loads the plug-in between the check and the copy):
            # Setup must fail on the file and must not close the other process, whatever the command line says.
            if (Test-Path -LiteralPath $setupOff) {
                foreach ($extra in '', '/CLOSEAPPLICATIONS', '/FORCECLOSEAPPLICATIONS') {
                    $tag = if ($extra) { $extra.TrimStart('/').ToLowerInvariant() } else { 'plain' }
                    $root = New-Root "H $tag" $true
                    $holder = Start-Holder (Get-Target $root) 'image' "race-$tag"
                    $unrelatedBefore = Get-Unrelated $root
                    $arguments = $silent + "/TESTROOT=$root" + '/TESTMINRUNTIME=1.0' + "/LOG=$(Join-Path $work "H-$tag-install.log")"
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
        [IO.File]::WriteAllText((Join-Path $dir 'licenses\WINDOWS_INSTALLER_NOTICES.txt'), "notices of the installer`n", $utf8)
        New-Item -ItemType Directory -Path (Join-Path $dir 'docs') -Force | Out-Null
        [IO.File]::WriteAllText((Join-Path $dir 'docs\WINDOWS_INSTALL.md'), "how to install`n", $utf8)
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
    # What scripts\verify-win.ps1 leaves after pluginval passed on this binary: summary.json and the log next to it
    function New-FakeSummary([string] $dir, [string] $binary) {
        New-Item -ItemType Directory -Path (Join-Path $dir 'pluginval') -Force | Out-Null
        [IO.File]::WriteAllLines((Join-Path $dir 'pluginval\stdout.txt'), @('Started validating: POLYBRISK.vst3', 'Random seed: 0x1', 'Validation started', 'Strictness level: 10', 'Starting tests in: pluginval / Editor...', 'Completed tests in pluginval / Editor', '', 'SUCCESS', ''), $utf8)
        $pv = [ordered]@{ ok = $true; version = '1.0.4'; expectedVersion = '1.0.4'; pluginval = 'pluginval.exe'; pluginvalFoundBy = 'test'; pluginvalSha256 = ('c' * 64); target = 'POLYBRISK.vst3'; targetBinary = $binary
                          targetSha256 = (Sha256 $binary); plugin = 'VST3-POLYBRISK'; strictness = 10; guiTestsRequested = $true; guiTestsRun = $true; randomSeed = '0x1'; testsStarted = 25; testsCompleted = 25
                          tests = @('Editor'); skippedByPluginval = @(); failures = 0; timedOut = $false; timeoutSec = 1800; exit = 0; seconds = 16; reasons = @(); logFolder = (Join-Path $dir 'pluginval') }
        $summary = [ordered]@{ level = 'Deep'; onlyPluginval = $true; steps = @(); pluginval = $pv; userDataUnchanged = $true; pluginvalOwnFilesUnchanged = $true; allPassed = $true }
        [IO.File]::WriteAllText((Join-Path $dir 'summary.json'), ($summary | ConvertTo-Json -Depth 6), $utf8)
        return (Join-Path $dir 'summary.json')
    }
    function Edit-Summary([string] $path, [scriptblock] $change) {
        $summary = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json -AsHashtable
        & $change $summary
        [IO.File]::WriteAllText($path, ($summary | ConvertTo-Json -Depth 6), $utf8)
    }
    # A made-up build of the kind Release: the record, the cache and the About information all say so
    function Set-ReleaseKind($c) {
        Edit-Record $c.Build { param($r) $r['buildKind'] = 'Release' }
        Edit-Lines (Join-Path $c.Build 'CMakeCache.txt') 'CHEEBOW_BUILD_KIND:STRING=Trial' 'CHEEBOW_BUILD_KIND:STRING=Release'
        Edit-Lines (Join-Path $c.Build 'cheebow-build-info\CheebowBuildInfo.h') '#define CHEEBOW_BUILD_KIND "Trial"' '#define CHEEBOW_BUILD_KIND "Release"'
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
        $context = @{ Dir = $dir; Build = $build; Bundle = $bundle; Source = $useSource; Out = $out; Binary = (Join-Path $bundle 'Contents\x86_64-win\POLYBRISK.vst3') }
        $context.Summary = New-FakeSummary (Join-Path $dir 'verify') $context.Binary
        if ($change) { & $change $context }
        $kept = if (Test-Path -LiteralPath $out) { Get-Tree $out } else { $null }
        $useCommit = if ($with.ContainsKey('Commit')) { $with['Commit'] } else { $short }
        $logFile = Join-Path $dir 'package-output.txt'
        $arguments = @('-Vst3Path', $context.Bundle, '-Commit', $useCommit, '-OutDir', $out, '-Source', $useSource)
        if ($context.Summary) { $arguments += @('-PluginvalSummary', $context.Summary) }
        if ($with.ContainsKey('Extra')) { $arguments += $with['Extra'] }
        & $pwsh -NoProfile -File $packageScript @arguments *> $logFile
        $code = $LASTEXITCODE
        $text = (Get-Content -LiteralPath $logFile -Raw) -replace '\s+', ' '
        $untouched = if ($null -eq $kept) { -not (Test-Path -LiteralPath $out) } else { (Get-Tree $out) -eq $kept }
        $line = @($text -split 'package-win: ' | Select-Object -Last 1)[0]
        Add-Result "package: $name" ($code -eq 1 -and $text -match $expect -and $untouched -and @(Get-ChildItem -LiteralPath $dir -Recurse -Filter *.exe).Count -eq $(if ($with.ContainsKey('ExeThere')) { 1 } else { 0 })) $line.Substring(0, [Math]::Min(110, $line.Length))
    }
    # the control: nothing wrong with the record, so the script goes on to the bundle itself, which is a Windows DLL
    Test-Package 'a made-up build that fits its record and its pluginval record gets past both (and stops at the bundle, a Windows DLL)' 'files : 4, sizes and SHA-256 as recorded by the build.*licence files unchanged.*pluginval : 1\.0\.4, strictness 10, passed with the editor tests, on the binary of this bundle.*not POLYBRISK by CHEEBOW'
    # ---- the pluginval record (M11.1-8b): the binary that is packaged is the binary pluginval passed ----
    $unchecked = 'cannot be shown to have passed pluginval, so nothing is packaged'
    Test-Package 'no pluginval record given' "no pluginval record was given.*$unchecked" { param($c) $c.Summary = '' }
    Test-Package 'the pluginval record does not exist' "the pluginval record was not found.*$unchecked" { param($c) $c.Summary = Join-Path $c.Dir 'no such\summary.json' }
    Test-Package 'the pluginval record is not JSON' "the pluginval record cannot be read.*$unchecked" { param($c) [IO.File]::WriteAllText($c.Summary, 'passed, honestly', $utf8) }
    Test-Package 'the verification ran without pluginval' "has no pluginval part.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval'] = $null } }
    Test-Package 'the pluginval record is of another binary' "is of another binary.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['targetSha256'] = 'd' * 64 } }
    Test-Package 'the binary was built again after pluginval (the build record fits the new binary, the pluginval record the old one)' "is of another binary.*$unchecked" { param($c)
        [IO.File]::AppendAllText($c.Binary, 'rebuilt')
        Edit-Record $c.Build { param($r) foreach ($f in $r['files']) { if ($f['path'] -ceq 'Contents/x86_64-win/POLYBRISK.vst3') { $f['bytes'] = (Get-Item -LiteralPath $c.Binary).Length; $f['sha256'] = Sha256 $c.Binary } } }.GetNewClosure() }
    Test-Package 'the pluginval record of the development build (another binary of the same source)' "is of another binary.*$unchecked" { param($c)
        $other = Join-Path $c.Dir 'POLYBRISK Dev.vst3'; Copy-Item -LiteralPath (Join-Path $env:WINDIR 'System32\wsock32.dll') -Destination $other
        $c.Summary = New-FakeSummary (Join-Path $c.Dir 'verify dev') $other }
    Test-Package 'pluginval failed' "is not of a run that passed.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['ok'] = $false } }
    Test-Package 'pluginval ended with an error code' "is not of a run that passed.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['exit'] = 1 } }
    Test-Package 'pluginval did not run (no exit code)' "is not of a run that passed.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['exit'] = $null } }
    Test-Package 'pluginval was stopped after the time limit' "is not of a run that passed.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['timedOut'] = $true } }
    Test-Package 'pluginval had a failure line' "is not of a run that passed.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['failures'] = 1 } }
    Test-Package 'ok written as a word, not as true' "is not of a run that passed.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['ok'] = 'true' } }
    Test-Package 'the verification as a whole did not pass' "did not pass as a whole.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['allPassed'] = $false } }
    Test-Package 'the user''s data changed during the verification' "does not say that the user's data was unchanged.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['userDataUnchanged'] = $false } }
    Test-Package 'pluginval at strictness 5' "is of strictness 5; 10 is needed.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['strictness'] = 5 } }
    Test-Package 'pluginval at strictness 9' "is of strictness 9; 10 is needed.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['strictness'] = 9 } }
    Test-Package 'pluginval without the editor tests' "without the editor tests.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['guiTestsRun'] = $false } }
    Test-Package 'pluginval started more tests than it completed' "not of a complete run.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['testsCompleted'] = 24 } }
    Test-Package 'another version of pluginval than expected' "does not name the expected version of pluginval.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['version'] = '1.0.3' } }
    Test-Package 'the record does not name the pluginval program' "does not name the pluginval program.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval']['pluginvalSha256'] = $null } }
    Test-Package 'the record without its strictness' "has no 'strictness'.*$unchecked" { param($c) Edit-Summary $c.Summary { param($s) $s['pluginval'].Remove('strictness') } }
    Test-Package 'the log of pluginval is not next to the record' "the log of pluginval is not next to its record.*$unchecked" { param($c) Remove-Item -LiteralPath (Join-Path (Split-Path -Parent $c.Summary) 'pluginval\stdout.txt') }
    Test-Package 'the log of pluginval does not end with SUCCESS' "does not show that run passing.*$unchecked" { param($c) [IO.File]::AppendAllText((Join-Path (Split-Path -Parent $c.Summary) 'pluginval\stdout.txt'), "FAILURE`n") }
    Test-Package 'the log of pluginval is of another strictness' "does not show that run passing.*$unchecked" { param($c) $p = Join-Path (Split-Path -Parent $c.Summary) 'pluginval\stdout.txt'; [IO.File]::WriteAllText($p, [IO.File]::ReadAllText($p).Replace('Strictness level: 10', 'Strictness level: 5'), $utf8) }
    Test-Package 'the log of pluginval has a failure line' "does not show that run passing.*$unchecked" { param($c) $p = Join-Path (Split-Path -Parent $c.Summary) 'pluginval\stdout.txt'; [IO.File]::WriteAllText($p, "!!! Test 1 failed`n" + [IO.File]::ReadAllText($p), $utf8) }
    # ---- the name of a published installer (-Public) ----
    Test-Package '-Public with a Trial build' '-Public is for a build of the kind Release; this one is Trial' $null @{ Extra = @('-Public') }
    Test-Package '-Public with -Label' '-Label belongs to a trial installer: not with -Public' $null @{ Extra = @('-Public', '-Label', 'x') }
    Test-Package '-Public with a Release build gets past the records (and stops at the bundle, a Windows DLL)' 'record : Release, Release, release identity.*pluginval : 1\.0\.4.*not POLYBRISK by CHEEBOW' { param($c) Set-ReleaseKind $c } @{ Extra = @('-Public') }
    Test-Package '-Public with a Release build, but no pluginval record' "no pluginval record was given.*$unchecked" { param($c) Set-ReleaseKind $c; $c.Summary = '' } @{ Extra = @('-Public') }
    Test-Package '-Public: an installer of the published name is already in the output folder' 'the output folder is not empty' { param($c) Set-ReleaseKind $c; New-Item -ItemType Directory -Path $c.Out | Out-Null; [IO.File]::WriteAllText((Join-Path $c.Out 'POLYBRISK-0.2.0-Windows-x64-Setup.exe'), 'an earlier result', $utf8) } @{ Extra = @('-Public'); ExeThere = $true }
    Test-Package 'the guide of the product folder was changed (it goes into the installer)' 'licence files of the product folder are not the ones of commit' { param($c) [IO.File]::AppendAllText((Join-Path $c.Source 'docs\WINDOWS_INSTALL.md'), 'changed') } @{ OwnSource = $true }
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
