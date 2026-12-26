; Test only: runs in-use-guard.iss, the code of the POLYBRISK installer that decides whether the plug-in is in
; use, against a folder given on the command line. Compiled and run by scripts\test-win-installer.ps1.
; It is not a product installer and installs nothing of POLYBRISK: two small files into <TESTROOT>\app.
;
; Without /TESTROOT=<folder> it refuses to start. It needs no administrator rights, writes no uninstall entry
; into the registry, makes no shortcuts.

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
; the same three lines as polybrisk.iss
CloseApplications=yes
CloseApplicationsFilter=*.exe,*.dll,*.chm,*.vst3
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
english.PluginInUse=TEST: the guarded file is in use. Nothing has been changed.

[Files]
Source: "{#PayloadDir}\Guarded.vst3"; DestDir: "{app}\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#PayloadDir}\second.txt"; DestDir: "{app}"; Flags: ignoreversion

[Code]
function GuardedBinary(): String;
begin
  Result := ExpandConstant('{app}\Contents\x86_64-win\Guarded.vst3');
end;

#include "..\in-use-guard.iss"

function InitializeSetup(): Boolean;
begin
  Result := ExpandConstant('{param:TESTROOT}') <> '';
  if not Result then
    Log('no /TESTROOT: refusing to run');
end;
