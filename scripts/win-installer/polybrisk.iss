; POLYBRISK for Windows: Inno Setup script of the VST3 installer (x64).
;
; Do not compile this file by hand: scripts\package-win.ps1 checks the bundle, stages the documents and passes
; every value below with /D. The installer holds a built VST3 bundle as it is; nothing is built or changed here.
;
; What it installs
;   {commoncf64}\VST3\POLYBRISK.vst3\...   the VST3 bundle, folder by folder (C:\Program Files\Common Files\VST3)
;   {app}\...                              LICENSE.txt, THIRD_PARTY_NOTICES.md, licenses\ and the uninstaller
;                                          ({app} = C:\Program Files\CHEEBOW\POLYBRISK; the uninstaller must not
;                                          be inside the bundle, where a host would see foreign files)
; What it never touches
;   the user's presets and settings (%APPDATA%\CHEEBOW\POLYBRISK and others): not installed, not removed
;   "POLYBRISK Dev.vst3" (the development build: another folder name and other class IDs) and every other plug-in
;   the Start menu and the desktop: no shortcuts, no file associations, nothing is started after the installation
;
; Updating and removing (only the standard mechanisms of Inno Setup)
;   An installation over an existing one replaces the files it installs, one by one. Setup writes each file under
;   a temporary name first and swaps it in, so a file that cannot be replaced keeps its old content. The bundle
;   folder is never deleted beforehand, and files Setup did not install are never deleted: not here, not by the
;   uninstaller (it removes the files in its own log, and a folder only when that left it empty).
;   This script deletes nothing by name: there is no [InstallDelete] and no [UninstallDelete], and
;   check-installer-safety.ps1 refuses both. If a later version no longer has a file of an older one, that file
;   may be named there only after the check has been changed on purpose, one fixed file at a time, each one
;   shown by the file list of the version that installed it. Never a folder, never a wildcard, never {app}.
; The folder of the documents and the uninstaller is fixed
;   {app} is always {autopf}\CHEEBOW\POLYBRISK. The page that asks for a folder is off, and a folder given on the
;   command line (/DIR=) is refused before anything is written (in-use-guard.iss): Setup would otherwise replace
;   files of the same name there, and the uninstaller would remove them later.
; A host that has the plug-in loaded
;   Setup and the uninstaller stop before they change anything and ask the user to close the host
;   (in-use-guard.iss). Setup never closes a program and never restarts one: CloseApplications=no and
;   RestartApplications=no, also in silent mode, and there is no CloseApplicationsFilter, so that the Restart
;   Manager is never pointed at the plug-in, whatever the command line says. If a host loads the plug-in in the
;   moment between the check and the copy, that one file cannot be replaced and Setup stops with an error.
;
; The rule of the CHEEBOW plug-in series for installers (2026-12-26): never delete in bulk. No folder, no
; wildcard, no recursive deletion, no removal of the old version before an update; the uninstaller removes only
; what this product installed, and a folder only when it is empty; never close a host by force.
; check-installer-safety.ps1 reads this file and refuses what breaks the rule, before anything is compiled;
; scripts\test-win-installer.ps1 tests that check and the in-use guard.
;
; AppId identifies the product for updates and for the uninstaller. It is the same for every version of the
; Windows installer of POLYBRISK and must never be changed or reused for another product: a new version with the
; same AppId updates the installed one in place.

#ifndef BundleDir
  #error BundleDir is not defined: use scripts\package-win.ps1
#endif
#ifndef DocsDir
  #error DocsDir is not defined: use scripts\package-win.ps1
#endif
#ifndef AppVersion
  #error AppVersion is not defined: use scripts\package-win.ps1
#endif
#ifndef OutputName
  #error OutputName is not defined: use scripts\package-win.ps1
#endif
#ifndef VersionLabel
  #define VersionLabel AppVersion
#endif

#define AppName "POLYBRISK"
#define BundleName "POLYBRISK.vst3"

[Setup]
AppId={{C854B1D9-CCE3-40EB-B330-EEA6935459A1}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#VersionLabel}
AppPublisher=CHEEBOW
AppPublisherURL=https://cheebow.info/AudioPlugins/polybrisk/
AppSupportURL=https://cheebow.info/AudioPlugins/polybrisk/
VersionInfoVersion={#AppVersion}
VersionInfoProductName={#AppName}
VersionInfoDescription={#AppName} {#VersionLabel} Setup
UninstallDisplayName={#AppName}
DefaultDirName={autopf}\CHEEBOW\{#AppName}
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
MinVersion=10.0
LicenseFile={#DocsDir}\LICENSE.txt
OutputBaseFilename={#OutputName}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupLogging=yes
; Setup never asks the Restart Manager to close a program: the in-use guard stops first, and a file that is in
; use is not replaced. No CloseApplicationsFilter: the default one does not match *.vst3.
CloseApplications=no
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[CustomMessages]
english.PluginInUse=POLYBRISK is in use by another program (a DAW or another plug-in host).%n%nSave your work, quit that program, and then run this again.%n%nNothing has been changed.
japanese.PluginInUse=POLYBRISK が、ほかのプログラム（DAW などのホスト）で使用中です。%n%n作業を保存してそのプログラムを終了してから、もう一度実行してください。%n%n何も変更していません。
english.InstallDirChanged=POLYBRISK is installed into a fixed folder. Another folder (/DIR=) cannot be chosen.%n%nRun this again without it.%n%nNothing has been changed.
japanese.InstallDirChanged=POLYBRISK は、決まったフォルダーにインストールします。インストール先の指定（/DIR=）はできません。%n%n指定を外して、もう一度実行してください。%n%n何も変更していません。

[Dirs]
; The bundle folder has the System attribute, as the build leaves it (Explorer then reads desktop.ini for the icon).
Name: "{commoncf64}\VST3\{#BundleName}"; Attribs: system

[Files]
Source: "{#BundleDir}\Contents\*"; DestDir: "{commoncf64}\VST3\{#BundleName}\Contents"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#BundleDir}\Plugin.ico"; DestDir: "{commoncf64}\VST3\{#BundleName}"; Flags: ignoreversion
Source: "{#BundleDir}\desktop.ini"; DestDir: "{commoncf64}\VST3\{#BundleName}"; Attribs: system; Flags: ignoreversion
Source: "{#DocsDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Code]
// The installed plug-in binary: the file a host keeps loaded while it uses POLYBRISK.
function GuardedBinary(): String;
begin
  Result := ExpandConstant('{commoncf64}\VST3\{#BundleName}\Contents\x86_64-win\{#BundleName}');
end;

// The one folder of the documents and the uninstaller (the same text as DefaultDirName).
function ExpectedInstallDir(): String;
begin
  Result := ExpandConstant('{autopf}\CHEEBOW\{#AppName}');
end;

// PrepareToInstall and InitializeUninstall: stop before any change while a host has the plug-in loaded, or
// when another folder was given on the command line.
#include "in-use-guard.iss"
