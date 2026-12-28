; Test only: runs in-use-guard.iss, the code of the POLYBRISK installer that decides whether the plug-in is in
; use, against a folder given on the command line. Compiled and run by scripts\test-win-installer.ps1.
; It is not a product installer and installs nothing of POLYBRISK: two small files into <TESTROOT>\app.
;
; Without /TESTROOT=<folder> it refuses to start, and it installs into <TESTROOT>\app only (the same guard as the
; product refuses another /DIR=). It needs no administrator rights, so it cannot write to Program Files; it
; writes no uninstall entry into the registry, reads nothing from it, and makes no shortcuts.
;
; What the product reads from Windows, this setup reads from <TESTROOT>.aux, a folder the test fills:
;   registered.txt   the folder "an earlier installation registered", as a name under <TESTROOT> in plain
;                    letters (the product reads the whole path from the registry)
;   sys\             the files of the Microsoft Visual C++ runtime (the product reads the system folder)
; and from the command line: /TESTVERSION= (the version this setup installs) and /TESTMINRUNTIME=.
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
english.UnknownBundle=TEST: a bundle that is not this product's own is there: %1. Nothing has been changed.
english.NewerInstalled=TEST: a newer version is installed (installed: %1, this setup: %2). Nothing has been changed.
english.RuntimeMissing=TEST: the runtime %1 or later was not found. Nothing has been changed.

[Files]
Source: "{#PayloadDir}\Guarded.vst3"; DestDir: "{app}\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#PayloadDir}\moduleinfo.json"; DestDir: "{app}\Contents\Resources"; Flags: ignoreversion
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

function BundleFolder(): String;
begin
  Result := ExpandConstant('{param:TESTROOT}\app');
end;

function BundleMarkerFile(): String;
begin
  Result := ExpandConstant('{param:TESTROOT}\app\Contents\Resources\moduleinfo.json');
end;

function BundleMarkerText(): String;
begin
  Result := '"Name": "GUARDTEST",';
end;

// In place of the registry: <TESTROOT>\<the text of <TESTROOT>.aux\registered.txt>, '' when there is no such file.
// The file holds plain letters only: a text file read this way does not keep other characters.
function RegisteredFolder(): String;
var
  Text: AnsiString;
begin
  Result := '';
  if LoadStringFromFile(ExpandConstant('{param:TESTROOT}.aux\registered.txt'), Text) then
    Result := ExpandConstant('{param:TESTROOT}') + '\' + Trim(String(Text));
end;

function IncomingVersion(): String;
begin
  Result := ExpandConstant('{param:TESTVERSION|30000.0.0}');
end;

function RuntimeFolder(): String;
begin
  Result := ExpandConstant('{param:TESTROOT}.aux\sys');
end;

function MinRuntimeVersion(): String;
begin
  Result := ExpandConstant('{param:TESTMINRUNTIME|14.0}');
end;

#include "..\in-use-guard.iss"

function InitializeSetup(): Boolean;
begin
  Result := ExpandConstant('{param:TESTROOT}') <> '';
  if not Result then
    Log('no /TESTROOT: refusing to run');
end;
