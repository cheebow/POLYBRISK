// POLYBRISK for Windows: the "is the plug-in in use?" guard of the installer and the uninstaller.
//
// Included in the [Code] section of polybrisk.iss, and of test\in-use-guard-test.iss, which runs this same code
// against a folder of its own (scripts\test-win-installer.ps1). Keep everything that decides in this file, so
// that the test runs what the installer runs.
//
// The including script defines, before the #include:
//   function GuardedBinary(): String;        the full path of the installed plug-in binary
//   function ExpectedInstallDir(): String;   the one folder Setup may use as its own
//   function BundleFolder(): String;         the folder of the plug-in bundle
//   function BundleMarkerFile(): String;     a text file of the bundle that names the product
//   function BundleMarkerText(): String;     the text that file holds when the bundle is this product
//   function RegisteredFolder(): String;     the folder an earlier installation of this product registered, or ''
//   function IncomingVersion(): String;      the version this Setup installs
//   function RuntimeFolder(): String;        where Windows keeps the Microsoft Visual C++ runtime
//   function MinRuntimeVersion(): String;    the oldest runtime the plug-in can use
// and the custom messages PluginInUse, InstallDirChanged, UnknownBundle, NewerInstalled and RuntimeMissing.
//
// What it does: before Setup or the uninstaller changes anything, it tries to open the installed binary for
// reading and writing with no sharing. A host that has the plug-in loaded, or any program that has the file
// open, makes that fail. Then nothing is installed or removed: the user quits the host and starts again.
// Nothing is written through the handle, no program is closed. A file that cannot be opened for another reason
// (read-only, no permission) also stops here: stopping is the safe side.
//
// It also stops Setup when its own folder is not the expected one. The page that asks for a folder is off, but
// /DIR= on the command line still changes it; Setup would then replace files of the same name in that folder
// and the uninstaller would remove them later. A folder written in another way (a short name, a trailing dot)
// counts as another folder: stopping is the safe side.
//
// Three more checks before Setup changes anything (2026-12-29). None of them deletes, moves, closes, downloads
// or starts anything; each one only reads, and stops Setup with a message.
//   Whose bundle is it?  A bundle folder that is already there is replaced only when it can be shown to be this
//       product's own: an installation of this product is registered for the fixed folder, the bundle names this
//       product, and its binary has a version. Anything else (a folder somebody copied there, another product
//       of the same name, a file in the place of the folder) is left alone: Setup stops and says so.
//   Is a newer version installed?  The version of the installed binary is compared with the version of this
//       Setup. An older Setup never replaces a newer plug-in.
//   Is the Microsoft Visual C++ runtime there?  The plug-in needs it and Setup does not bring it. When a file of
//       it is missing or too old, Setup stops and names where Microsoft offers it.

function GuardedBinaryInUse(): Boolean;
var
  Binary: String;
  Stream: TFileStream;
begin
  Result := False;
  Binary := GuardedBinary();
  if not FileExists(Binary) then
  begin
    Log('in-use guard: not installed, nothing to guard: ' + Binary);
    Exit;
  end;
  try
    Stream := TFileStream.Create(Binary, fmOpenReadWrite or fmShareExclusive);
    Stream.Free;
    Log('in-use guard: free: ' + Binary);
  except
    Result := True;
    Log('in-use guard: IN USE, stopping before any change: ' + Binary + ' (' + GetExceptionMessage + ')');
  end;
end;

function InstallDirChanged(): Boolean;
begin
  Result := CompareText(ExpandConstant('{app}'), ExpectedInstallDir()) <> 0;
  if Result then
    Log('install folder guard: not the fixed folder, stopping before any change: ' + ExpandConstant('{app}'))
  else
    Log('install folder guard: the fixed folder: ' + ExpandConstant('{app}'));
end;

// True when something is in the place of the bundle that cannot be shown to be this product's own.
function ExistingBundleUnknown(): Boolean;
var
  Folder: String;
  Content: AnsiString;
  Version: Int64;
begin
  Result := False;
  Folder := BundleFolder();
  if (not DirExists(Folder)) and (not FileExists(Folder)) then
  begin
    Log('ownership guard: nothing there yet: ' + Folder);
    Exit;
  end;
  Result := True;
  if not DirExists(Folder) then
    Log('ownership guard: UNKNOWN, a file is in the place of the bundle folder, stopping before any change: ' + Folder)
  else if CompareText(RegisteredFolder(), ExpectedInstallDir()) <> 0 then
    Log('ownership guard: UNKNOWN, no installation of this product is registered for the fixed folder, stopping before any change: ' + Folder)
  else if not LoadStringFromFile(BundleMarkerFile(), Content) then
    Log('ownership guard: UNKNOWN, the bundle has no file that names the product, stopping before any change: ' + BundleMarkerFile())
  else if Pos(BundleMarkerText(), String(Content)) = 0 then
    Log('ownership guard: UNKNOWN, the bundle does not name this product, stopping before any change: ' + BundleMarkerFile())
  else if FileExists(GuardedBinary()) and (not GetPackedVersion(GuardedBinary(), Version)) then
    Log('ownership guard: UNKNOWN, the binary of the bundle has no version, stopping before any change: ' + GuardedBinary())
  else
  begin
    Result := False;
    Log('ownership guard: installed by this product: ' + Folder);
  end;
end;

// True when the installed plug-in is newer than this Setup, or when the two versions cannot be compared.
// InstalledText then holds the installed version for the message.
function NewerVersionInstalled(var InstalledText: String): Boolean;
var
  Installed, Incoming: Int64;
begin
  Result := False;
  InstalledText := '';
  if not FileExists(GuardedBinary()) then
  begin
    Log('version guard: not installed, nothing to compare');
    Exit;
  end;
  Result := True;
  InstalledText := '?';
  if not StrToVersion(IncomingVersion(), Incoming) then
    Log('version guard: the version of this Setup cannot be read, stopping before any change: ' + IncomingVersion())
  else if not GetPackedVersion(GuardedBinary(), Installed) then
    Log('version guard: the installed version cannot be read, stopping before any change: ' + GuardedBinary())
  else
  begin
    InstalledText := VersionToStr(Installed);
    Result := ComparePackedVersion(Installed, Incoming) > 0;
    if Result then
      Log('version guard: NEWER INSTALLED, stopping before any change: installed ' + InstalledText + ', this Setup ' + VersionToStr(Incoming))
    else
      Log('version guard: installed ' + InstalledText + ', this Setup ' + VersionToStr(Incoming) + ': not a downgrade');
  end;
end;

// True when one file of the Microsoft Visual C++ runtime is missing or older than the plug-in needs.
function RuntimeFileUnusable(Name: String): Boolean;
var
  Path: String;
  Found, Needed: Int64;
begin
  Result := True;
  Path := RuntimeFolder() + '\' + Name;
  if not StrToVersion(MinRuntimeVersion(), Needed) then
    Log('runtime guard: the needed version cannot be read: ' + MinRuntimeVersion())
  else if not FileExists(Path) then
    Log('runtime guard: MISSING: ' + Path)
  else if not GetPackedVersion(Path, Found) then
    Log('runtime guard: NO VERSION: ' + Path)
  else if ComparePackedVersion(Found, Needed) < 0 then
    Log('runtime guard: TOO OLD: ' + Path + ' is ' + VersionToStr(Found) + ', needed ' + VersionToStr(Needed))
  else
  begin
    Result := False;
    Log('runtime guard: found: ' + Path + ' ' + VersionToStr(Found));
  end;
end;

// Every file is looked at, so that the log names each one that is missing.
function RuntimeUnusable(): Boolean;
begin
  Result := RuntimeFileUnusable('vcruntime140.dll');
  if RuntimeFileUnusable('vcruntime140_1.dll') then
    Result := True;
  if RuntimeFileUnusable('msvcp140.dll') then
    Result := True;
end;

// Setup shows the returned text on the "Preparing to Install" page and installs nothing.
// This runs before Setup writes anything. The order: the folder, whose bundle it is, the version, the runtime,
// and last the check that opens the binary.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  InstalledText: String;
begin
  Result := '';
  if InstallDirChanged() then
    Result := CustomMessage('InstallDirChanged')
  else if ExistingBundleUnknown() then
    Result := FmtMessage(CustomMessage('UnknownBundle'), [BundleFolder()])
  else if NewerVersionInstalled(InstalledText) then
    Result := FmtMessage(CustomMessage('NewerInstalled'), [InstalledText, IncomingVersion()])
  else if RuntimeUnusable() then
    Result := FmtMessage(CustomMessage('RuntimeMissing'), [MinRuntimeVersion()])
  else if GuardedBinaryInUse() then
    Result := CustomMessage('PluginInUse');
end;

// False ends the uninstaller before it removes anything.
function InitializeUninstall(): Boolean;
begin
  Result := True;
  if GuardedBinaryInUse() then
  begin
    SuppressibleMsgBox(CustomMessage('PluginInUse'), mbError, MB_OK, IDOK);
    Result := False;
  end;
end;
