// POLYBRISK for Windows: the "is the plug-in in use?" guard of the installer and the uninstaller.
//
// Included in the [Code] section of polybrisk.iss, and of test\in-use-guard-test.iss, which runs this same code
// against a folder of its own (scripts\test-win-installer.ps1). Keep everything that decides in this file, so
// that the test runs what the installer runs.
//
// The including script defines, before the #include:
//   function GuardedBinary(): String;        the full path of the installed plug-in binary
//   function ExpectedInstallDir(): String;   the one folder Setup may use as its own
// and the custom messages PluginInUse and InstallDirChanged.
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

// Setup shows the returned text on the "Preparing to Install" page and installs nothing.
// This runs before Setup writes anything.
function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if InstallDirChanged() then
    Result := CustomMessage('InstallDirChanged')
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
