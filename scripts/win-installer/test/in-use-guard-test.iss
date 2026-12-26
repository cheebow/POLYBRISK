; Test only: runs in-use-guard.iss, the code of the POLYBRISK installer that decides whether the plug-in is in
; use, against a folder given on the command line. Compiled and run by scripts\test-win-installer.ps1.
; It is not a product installer and installs nothing of POLYBRISK: two small files into <TESTROOT>\app.
;
; Without /TESTROOT=<folder> it refuses to start, and it installs into <TESTROOT>\app only (the same guard as the
; product refuses another /DIR=). It needs no administrator rights, so it cannot write to Program Files; it
; writes no uninstall entry into the registry and makes no shortcuts.
;
; /DGuardOffForTest compiles a second setup whose in-use check looks at a file that is never there. The test
; uses it to see what Setup itself does when a file is in use and the check did not notice (a host that loads
; the plug-in between the check and the copy): it must not close the other program.

#ifndef PayloadDir
  #error PayloadDir is not defined: use scripts\test-win-installer.ps1
#endif

[Setup]
AppId=PolybriskInUseGuardTest
AppName=POLYBRISK in-use guard test
AppVersion=0
DefaultDirName={param:TESTROOT|C:\polybrisk-in-use-guard-test-needs-TESTROOT}\app
UsePreviousAppDir=no
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
CreateUninstallRegKey=no
Uninstallable=yes
OutputBaseFilename=in-use-guard-test
Compression=none
; the same two lines as polybrisk.iss (the test compares them), and no CloseApplicationsFilter
CloseApplications=no
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
english.PluginInUse=TEST: the guarded file is in use. Nothing has been changed.
english.InstallDirChanged=TEST: another folder was given. Nothing has been changed.

[Files]
Source: "{#PayloadDir}\Guarded.vst3"; DestDir: "{app}\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#PayloadDir}\second.txt"; DestDir: "{app}"; Flags: ignoreversion

[Code]
function GuardedBinary(): String;
begin
#ifdef GuardOffForTest
  Result := ExpandConstant('{app}\Contents\x86_64-win\no-such-file');
#else
  Result := ExpandConstant('{app}\Contents\x86_64-win\Guarded.vst3');
#endif
end;

function ExpectedInstallDir(): String;
begin
  Result := ExpandConstant('{param:TESTROOT}\app');
end;

#include "..\in-use-guard.iss"

function InitializeSetup(): Boolean;
begin
  Result := ExpandConstant('{param:TESTROOT}') <> '';
  if not Result then
    Log('no /TESTROOT: refusing to run');
end;
