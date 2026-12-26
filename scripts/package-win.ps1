#requires -Version 7.0
<#
.SYNOPSIS
    Makes the Windows installer of the POLYBRISK VST3 (x64) from a bundle that is already built. A local trial:
    the installer is not signed and its file name says TEST.

.DESCRIPTION
    Takes a VST3 bundle made by scripts\build-win.ps1 -Distribution and wraps it with Inno Setup
    (scripts\win-installer\polybrisk.iss). It builds nothing and changes nothing in the bundle: the files that were
    checked (pluginval) are the files that go into the installer, and their SHA-256 values are written next to it.

      1. checks the installer script (check-installer-safety.ps1) and the output folder: a new or an empty one,
         so that no installer, .sha256, .files.txt, .iscc.log or staging folder that is already there is touched
      2. checks where the bundle comes from. It must lie in the build folder that made it
         (<build>\PolyBrisk_artefacts\Release\VST3\POLYBRISK.vst3), and that folder must hold the record
         build-win.ps1 -Distribution wrote (polybrisk-distribution-build.json). The record, CMakeCache.txt,
         polybrisk-kit-source.txt and CheebowBuildInfo.h must all say the same: the release identity
         (POLYBRISK_DEV_IDENTITY=OFF), a distribution build, Release, the pinned CheebowAudioKit-Shared
         (kind=sdk, distribution=ON, no local one), the commit given with -Commit; and every file of the bundle
         must have the size and SHA-256 of the record, so a record copied from another build does not fit
      3. checks the bundle itself: the release name and class names (never "POLYBRISK Dev"), one x64 binary, the
         version of CMakeLists.txt, nothing but the files a VST3 bundle has, and that it is not an installed one
      4. checks the product folder the documents are read from: it is at the commit of the build and its licence
         files are unchanged; stages LICENSE.txt (LICENSE followed by THIRD_PARTY_NOTICES.md, as the macOS
         installer shows it), THIRD_PARTY_NOTICES.md and licenses\
      5. compiles the installer with ISCC.exe
      6. writes <installer>.sha256 and <installer>.files.txt (every file of the bundle and the documents, with sizes
         and SHA-256 values, and the binary's hash before and after the compilation)

    A bundle that cannot be shown to be a distribution build of that commit is not packaged: the script says what
    is missing and stops before it writes anything. A bundle built before the record existed has none, and none is
    made for it afterwards; build it again.
    The record is not a signature: someone who edits it and the build folder by hand can make them agree. It
    keeps builds from being mixed up, and it is what the installer's file list refers to.

    The installer is never started here, nothing is installed, signed or published. Installing it is the user's step.
    What this run staged is removed at the end, file by file; no folder is ever deleted with its content.

.PARAMETER Vst3Path
    The built bundle (...\PolyBrisk_artefacts\Release\VST3\POLYBRISK.vst3), in the build folder that made it.

.PARAMETER Commit
    The commit the bundle was built from (7 or more hexadecimal characters); it goes into the file name and must
    be the commit of the build record.

.PARAMETER OutDir
    Where the installer is written. A folder that does not exist yet, or an empty one, outside the product folder.

.PARAMETER Source
    The product folder the bundle was built from (the documents and the version are read from it), when it is not
    the one this script is in. It must be at the commit of the build.

.PARAMETER Label
    A word that tells trial installers of the same commit apart (letters and digits); it goes into the file name
    after TEST.

.PARAMETER Iscc
    ISCC.exe of Inno Setup 6. Default: the per-user and the per-machine installation folders.

.EXAMPLE
    pwsh -NoProfile -File scripts\package-win.ps1 -Vst3Path build\wd\PolyBrisk_artefacts\Release\VST3\POLYBRISK.vst3 -Commit d4ffb71 -OutDir ..\out
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Vst3Path,
    [Parameter(Mandatory)] [ValidatePattern('^[0-9a-f]{7,40}$')] [string] $Commit,
    [Parameter(Mandatory)] [string] $OutDir,
    [string] $Source = '',
    [string] $Iscc = '',
    [ValidatePattern('^[A-Za-z0-9]*$')] [string] $Label = ''
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$staged = [Collections.Generic.List[string]]::new()       # the files this run copied into its staging folder
$stagedDirs = [Collections.Generic.List[string]]::new()   # the folders this run made for them, innermost first
# Removes what this run staged: each file by its name, and a folder only when that left it empty
function Remove-Staged {
    foreach ($file in $staged) { if (Test-Path -LiteralPath $file -PathType Leaf) { Remove-Item -LiteralPath $file -Force } }
    foreach ($dir in $stagedDirs) {
        if ((Test-Path -LiteralPath $dir -PathType Container) -and @(Get-ChildItem -LiteralPath $dir -Force | Select-Object -First 1).Count -eq 0) { Remove-Item -LiteralPath $dir }
    }
}
function Stop-Package([string] $Message) { Remove-Staged; Write-Host "package-win: $Message" -ForegroundColor Red; exit 1 }
function Step([string] $Message) { Write-Host "==> $Message" -ForegroundColor Cyan }
function Sha256([string] $Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

if (-not $IsWindows) { Stop-Package 'this script is for Windows (use scripts/package.sh on macOS)' }
$root = if ($Source) { [IO.Path]::GetFullPath($Source) } else { Split-Path -Parent $PSScriptRoot }
$root = $root.TrimEnd('\')
$script = Join-Path $PSScriptRoot 'win-installer\polybrisk.iss'
if (-not (Test-Path -LiteralPath $script -PathType Leaf)) { Stop-Package "the Inno Setup script is missing ($script)" }
# The installer must never delete in bulk and never close a host: refused before anything else is done
& (Join-Path $PSScriptRoot 'win-installer\check-installer-safety.ps1') -Script $script
if ($LASTEXITCODE -ne 0) { Stop-Package 'polybrisk.iss was refused by check-installer-safety.ps1: nothing was compiled' }
$cmake = Join-Path $root 'CMakeLists.txt'
if (-not (Test-Path -LiteralPath $cmake -PathType Leaf)) { Stop-Package "no CMakeLists.txt in $root" }
$cmakeLines = Get-Content -LiteralPath $cmake
$versionLine = @($cmakeLines | Where-Object { $_ -match '^project\(PolyBrisk VERSION ([0-9]+\.[0-9]+\.[0-9]+)' })
if ($versionLine.Count -ne 1 -or $versionLine[0] -notmatch 'VERSION ([0-9]+\.[0-9]+\.[0-9]+)') { Stop-Package 'the version could not be read from CMakeLists.txt' }
$version = $Matches[1]
$pinLine = @($cmakeLines | Where-Object { $_ -cmatch '^set\(POLYBRISK_KIT_SDK_COMMIT "([0-9a-f]{40})"\)' })
if ($pinLine.Count -ne 1 -or $pinLine[0] -cnotmatch '"([0-9a-f]{40})"') { Stop-Package 'the pinned commit of CheebowAudioKit-Shared could not be read from CMakeLists.txt' }
$pinned = $Matches[1]

# ---------------------------------------------------------------------------------------------------------------
# 1. The output folder: new or empty, so that nothing that is already there can be replaced
# ---------------------------------------------------------------------------------------------------------------
Step 'Output folder'
$out = [IO.Path]::GetFullPath($OutDir).TrimEnd('\')
if (($out + '\').StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase) -and -not $out.StartsWith((Join-Path $root 'build') + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Stop-Package 'the output folder is inside the product folder (outside build\): choose another one'
}
if (Test-Path -LiteralPath $out -PathType Leaf) { Stop-Package "the output folder is a file ($out)" }
if (Test-Path -LiteralPath $out -PathType Container) {
    $there = @(Get-ChildItem -LiteralPath $out -Force | Select-Object -First 3 | ForEach-Object { $_.Name })
    if ($there.Count -gt 0) { Stop-Package "the output folder is not empty ($out holds $($there -join ', ') ...). Earlier installers and their records are never replaced: name a new folder with -OutDir. Nothing was changed" }
}
$test = if ($Label) { "TEST-$Label" } else { 'TEST' }
$name = "POLYBRISK-$version-Windows-x64-$test-UNSIGNED-$($Commit.Substring(0, 7))"
$installer = Join-Path $out ($name + '.exe')
$log = Join-Path $out ($name + '.iscc.log')
$docs = Join-Path $out '_docs'
Write-Host "  $out (new or empty)"

# ---------------------------------------------------------------------------------------------------------------
# 2. Where the bundle comes from
# ---------------------------------------------------------------------------------------------------------------
Step 'Build record'
if (-not (Test-Path -LiteralPath $Vst3Path -PathType Container)) { Stop-Package "the VST3 bundle was not found ($Vst3Path)" }
$bundle = (Resolve-Path -LiteralPath $Vst3Path).Path.TrimEnd('\')
if ((Split-Path -Leaf $bundle) -cne 'POLYBRISK.vst3') { Stop-Package "the bundle is not POLYBRISK.vst3 (the release identity): $(Split-Path -Leaf $bundle)" }
foreach ($installed in $env:CommonProgramFiles, [Environment]::GetEnvironmentVariable('CommonProgramFiles(x86)')) {
    if ($installed -and $bundle.StartsWith((Join-Path $installed 'VST3'), [StringComparison]::OrdinalIgnoreCase)) { Stop-Package 'the bundle is an installed one; only a built one is packaged' }
}
$remedy = "The bundle cannot be shown to be a distribution build of commit $Commit, so nothing is packaged and nothing was written. " +
          'Build it with scripts\build-win.ps1 -Distribution -BuildKind <Trial|Release> -Target PolyBrisk_VST3 -Source <a clean checkout of the commit> in a new build folder, ' +
          'and pass <build folder>\PolyBrisk_artefacts\Release\VST3\POLYBRISK.vst3 here, with -Source <the same checkout>'
function Stop-Unverified([string] $Why) { Stop-Package "$Why. $remedy" }
$vst3Dir = Split-Path -Parent $bundle
$configDir = Split-Path -Parent $vst3Dir
$artefactsDir = Split-Path -Parent $configDir
if ((Split-Path -Leaf $vst3Dir) -cne 'VST3' -or (Split-Path -Leaf $artefactsDir) -cne 'PolyBrisk_artefacts') { Stop-Unverified 'the bundle is not in the build folder that made it (...\PolyBrisk_artefacts\Release\VST3\POLYBRISK.vst3)' }
if ((Split-Path -Leaf $configDir) -cne 'Release') { Stop-Unverified "the bundle is a $(Split-Path -Leaf $configDir) build, not a Release build" }
$buildDir = Split-Path -Parent $artefactsDir
$recordPath = Join-Path $buildDir 'polybrisk-distribution-build.json'
$cachePath = Join-Path $buildDir 'CMakeCache.txt'
$kitPath = Join-Path $buildDir 'polybrisk-kit-source.txt'
$infoPath = Join-Path $buildDir 'cheebow-build-info\CheebowBuildInfo.h'
if (-not (Test-Path -LiteralPath $recordPath -PathType Leaf)) { Stop-Unverified 'the build folder has no polybrisk-distribution-build.json (the record build-win.ps1 -Distribution writes when it has made the VST3; a bundle built before that record existed has none, and none is made for it afterwards)' }
foreach ($needed in $cachePath, $kitPath, $infoPath) { if (-not (Test-Path -LiteralPath $needed -PathType Leaf)) { Stop-Unverified "the build folder has no $(Split-Path -Leaf $needed)" } }
try { $record = Get-Content -LiteralPath $recordPath -Raw | ConvertFrom-Json -AsHashtable } catch { Stop-Unverified 'polybrisk-distribution-build.json cannot be read' }
foreach ($key in 'format', 'product', 'bundle', 'version', 'buildKind', 'config', 'devIdentity', 'distribution', 'sourceCommit', 'sourceTree', 'aboutCommit', 'shared', 'files') {
    if ($record -isnot [Collections.IDictionary] -or -not $record.Contains($key)) { Stop-Unverified "polybrisk-distribution-build.json has no '$key'" }
}
if ($record['format'] -ne 1 -or $record['product'] -cne 'POLYBRISK' -or $record['bundle'] -cne 'POLYBRISK.vst3') { Stop-Unverified 'the build record is not one of POLYBRISK.vst3' }
if ($record['devIdentity'] -cne 'OFF') { Stop-Unverified 'the build record is not of the release identity (POLYBRISK_DEV_IDENTITY=OFF)' }
if ($record['distribution'] -cne 'ON') { Stop-Unverified 'the build record is not of a distribution build (POLYBRISK_DISTRIBUTION_BUILD=ON)' }
if ($record['config'] -cne 'Release') { Stop-Unverified "the build record is of a $($record['config']) build, not Release" }
if ($record['buildKind'] -cnotin 'Trial', 'Release') { Stop-Unverified "the build record has the build kind '$($record['buildKind'])'" }
if ($record['version'] -cne $version) { Stop-Unverified "the build record is of version $($record['version']), CMakeLists.txt says $version" }
$sourceCommit = [string] $record['sourceCommit']
if ($sourceCommit -cnotmatch '^[0-9a-f]{40}$' -or -not $sourceCommit.StartsWith($Commit)) { Stop-Unverified "the build record is of commit $sourceCommit, not of $Commit" }

# CMakeCache.txt of the same folder: exactly these lines
$cache = Get-Content -LiteralPath $cachePath
foreach ($line in 'POLYBRISK_DEV_IDENTITY:BOOL=OFF', 'POLYBRISK_DISTRIBUTION_BUILD:BOOL=ON', 'POLYBRISK_COPY_PLUGIN:BOOL=OFF', 'CMAKE_BUILD_TYPE:STRING=Release', "CHEEBOW_BUILD_KIND:STRING=$($record['buildKind'])") {
    if ($cache -cnotcontains $line) { Stop-Unverified "CMakeCache.txt of the build folder does not have the line '$line'" }
}
if (@($cache | Where-Object { $_ -match '^FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT:[A-Z]+=.+' }).Count -gt 0) { Stop-Unverified 'the build folder used a local CheebowAudioKit, not the pinned CheebowAudioKit-Shared' }
$cacheDir = @($cache | Where-Object { $_ -cmatch '^CMAKE_CACHEFILE_DIR:INTERNAL=' } | ForEach-Object { $_ -replace '^[^=]+=', '' })
if ($cacheDir.Count -ne 1 -or [IO.Path]::GetFullPath($cacheDir[0]).TrimEnd('\') -ine $buildDir.TrimEnd('\')) { Stop-Unverified 'CMakeCache.txt was written for another build folder' }
# The shared library: the pinned export, and the pin of this CMakeLists.txt
$kit = Get-Content -LiteralPath $kitPath
foreach ($line in 'kind=sdk', 'distribution=ON', "pinnedSdkCommit=$pinned", "head=$pinned") {
    if ($kit -cnotcontains $line) { Stop-Unverified "polybrisk-kit-source.txt does not have the line '$line' (the pinned CheebowAudioKit-Shared of CMakeLists.txt, as a distribution build)" }
}
$shared = $record['shared']
if ($shared -isnot [Collections.IDictionary] -or $shared['kind'] -cne 'sdk' -or $shared['commit'] -cne $pinned -or $shared['head'] -cne $pinned) { Stop-Unverified 'the build record does not name the pinned CheebowAudioKit-Shared of CMakeLists.txt' }
# What the About panel of the binary was compiled with
$about = @{ VERSION = ''; KIND = ''; COMMIT = '' }
foreach ($line in Get-Content -LiteralPath $infoPath) { if ($line -cmatch '^#define CHEEBOW_BUILD_(VERSION|KIND|COMMIT) "([^"]*)"$') { $about[$Matches[1]] = $Matches[2] } }
if ($about['VERSION'] -cne $version -or $about['KIND'] -cne $record['buildKind'] -or -not $about['COMMIT'] -or $about['COMMIT'] -cne $record['aboutCommit'] -or -not $sourceCommit.StartsWith($about['COMMIT'])) {
    Stop-Unverified "CheebowBuildInfo.h of the build folder ($($about['VERSION']) $($about['KIND']) $($about['COMMIT'])) is not $version $($record['buildKind']) of $sourceCommit"
}
# The bytes: every file of the bundle is the file the build recorded
$expectedFiles = @('Contents\Resources\moduleinfo.json', 'Contents\x86_64-win\POLYBRISK.vst3', 'Plugin.ico', 'desktop.ini')
$bundleFiles = @(Get-ChildItem -LiteralPath $bundle -Recurse -File -Force | ForEach-Object { $_.FullName.Substring($bundle.Length + 1) } | Sort-Object)
$difference = @(Compare-Object $expectedFiles $bundleFiles)
if ($difference.Count -gt 0) { Stop-Package "the bundle does not hold exactly the files of a VST3 bundle: $(($difference | ForEach-Object { $_.SideIndicator + ' ' + $_.InputObject }) -join ', ')" }
$recorded = @{}
foreach ($entry in @($record['files'])) { if ($entry -is [Collections.IDictionary] -and $entry.Contains('path')) { $recorded[([string] $entry['path']).Replace('/', '\')] = $entry } }
if ($recorded.Count -ne $bundleFiles.Count) { Stop-Unverified 'the build record does not list exactly the files of the bundle' }
foreach ($file in $bundleFiles) {
    $full = Join-Path $bundle $file
    if (-not $recorded.ContainsKey($file) -or $recorded[$file]['bytes'] -ne (Get-Item -LiteralPath $full -Force).Length -or $recorded[$file]['sha256'] -cne (Sha256 $full)) {
        Stop-Unverified "$file is not the file the build recorded (another size or SHA-256): the record belongs to another build, or the bundle was changed"
    }
}
$binary = Join-Path $bundle 'Contents\x86_64-win\POLYBRISK.vst3'
$header = [IO.File]::ReadAllBytes($binary)
if (-not [Text.Encoding]::Latin1.GetString($header).Contains($about['COMMIT'])) { Stop-Unverified "the binary does not hold the commit $($about['COMMIT']) its About panel should show" }
# The product folder the version, the pin and the documents are read from: at the commit of the build, unchanged
if (-not (Get-Command git -CommandType Application -ErrorAction SilentlyContinue)) { Stop-Package 'git was not found: the commit of the product folder cannot be read' }
$head = (& git -C $root rev-parse --verify 'HEAD^{commit}' 2>$null | Out-String).Trim()
if ($head -cne $sourceCommit) { Stop-Unverified "the product folder the documents are read from ($root) is at commit '$head', the bundle was built from $sourceCommit" }
$changed = @(& git -C $root status --porcelain --untracked-files=all -- CMakeLists.txt LICENSE THIRD_PARTY_NOTICES.md licenses)
if ($changed.Count -gt 0) { Stop-Unverified "the licence files of the product folder are not the ones of commit $sourceCommit ($($changed[0].Trim()))" }
Write-Host "  record        : $($record['buildKind']), Release, release identity, distribution build of $sourceCommit"
Write-Host "  shared        : CheebowAudioKit-Shared $($shared['version']) $pinned (kind=sdk)"
Write-Host "  files         : $($bundleFiles.Count), sizes and SHA-256 as recorded by the build"
Write-Host "  documents     : from the product folder at $sourceCommit, licence files unchanged"

# ---------------------------------------------------------------------------------------------------------------
# 3. The bundle
# ---------------------------------------------------------------------------------------------------------------
Step 'Bundle'
$pe = [BitConverter]::ToInt32($header, 0x3c)
if ($header[0] -ne 0x4d -or $header[1] -ne 0x5a -or [BitConverter]::ToUInt32($header, $pe) -ne 0x4550) { Stop-Package 'the binary is not a Windows program file' }
if ([BitConverter]::ToUInt16($header, $pe + 4) -ne 0x8664) { Stop-Package 'the binary is not x64' }
$info = (Get-Item -LiteralPath $binary).VersionInfo
if ($info.ProductName -cne 'POLYBRISK' -or $info.CompanyName -cne 'CHEEBOW') { Stop-Package "the binary is '$($info.ProductName)' by '$($info.CompanyName)', not POLYBRISK by CHEEBOW" }
if ($info.ProductVersion -ne $version) { Stop-Package "the binary is version $($info.ProductVersion), CMakeLists.txt says $version" }
$module = Get-Content -LiteralPath (Join-Path $bundle 'Contents\Resources\moduleinfo.json') -Raw
if ($module -match 'POLYBRISK Dev') { Stop-Package 'moduleinfo.json names POLYBRISK Dev: this is a development build' }
if ($module -notmatch '"Name": "POLYBRISK",' -or $module -notmatch ('"Version": "' + [regex]::Escape($version) + '",')) { Stop-Package 'moduleinfo.json does not name POLYBRISK with the version of CMakeLists.txt' }
$binaryHash = Sha256 $binary
Write-Host "  bundle        : $bundle"
Write-Host "  binary        : x64, POLYBRISK $version, sha256 $binaryHash"
$signature = Get-AuthenticodeSignature -LiteralPath $binary
Write-Host "  signature     : $($signature.Status)"

# ---------------------------------------------------------------------------------------------------------------
# 4. The documents (the product folder was checked above: it is at the commit of the build)
# ---------------------------------------------------------------------------------------------------------------
Step 'Documents'
foreach ($needed in 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'licenses\ADDITIONAL_THIRD_PARTY_NOTICES.txt') {
    if (-not (Test-Path -LiteralPath (Join-Path $root $needed) -PathType Leaf)) { Stop-Package "the product folder has no $needed" }
}
# From here on the script writes: the output folder, the staging folder in it, the log, the installer, the records
New-Item -ItemType Directory -Force -Path $out | Out-Null
if (@(Get-ChildItem -LiteralPath $out -Force | Select-Object -First 1).Count -gt 0) { Stop-Package "the output folder is not empty any more ($out)" }
New-Item -ItemType Directory -Path $docs | Out-Null
New-Item -ItemType Directory -Path (Join-Path $docs 'licenses') | Out-Null
$stagedDirs.Add((Join-Path $docs 'licenses')); $stagedDirs.Add($docs)
$utf8 = [Text.UTF8Encoding]::new($false)
$license = [IO.File]::ReadAllText((Join-Path $root 'LICENSE'), $utf8)
$notices = [IO.File]::ReadAllText((Join-Path $root 'THIRD_PARTY_NOTICES.md'), $utf8)
# The same text the macOS installer shows: the licence, a rule, the notices
$staged.Add((Join-Path $docs 'LICENSE.txt'))
[IO.File]::WriteAllText((Join-Path $docs 'LICENSE.txt'), $license + "`n`n==========================================================================`n`n" + $notices, $utf8)
$staged.Add((Join-Path $docs 'THIRD_PARTY_NOTICES.md'))
Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination $docs
Get-ChildItem -LiteralPath (Join-Path $root 'licenses') -File | ForEach-Object { $staged.Add((Join-Path $docs "licenses\$($_.Name)")); Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $docs 'licenses') }
Get-ChildItem -LiteralPath $docs -Recurse -File | ForEach-Object { Write-Host "  $($_.FullName.Substring($docs.Length + 1)) ($($_.Length) bytes)" }

# ---------------------------------------------------------------------------------------------------------------
# 5. Compile
# ---------------------------------------------------------------------------------------------------------------
Step 'Inno Setup'
if (-not $Iscc) {
    $Iscc = @((Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
              (Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Inno Setup 6\ISCC.exe'),
              (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe')) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (-not $Iscc -or -not (Test-Path -LiteralPath $Iscc -PathType Leaf)) { Stop-Package 'ISCC.exe was not found: install Inno Setup 6 (winget: JRSoftware.InnoSetup) or name it with -Iscc' }
Write-Host "  ISCC          : $Iscc"
$isccArgs = @(
    "/DBundleDir=$bundle",
    "/DDocsDir=$docs",
    "/DAppVersion=$version",
    "/DVersionLabel=$version ($test $($Commit.Substring(0, 7)), unsigned)",
    "/DOutputName=$name",
    "/O$out",
    $script
)
& $Iscc @isccArgs *> $log
$code = $LASTEXITCODE
Get-Content -LiteralPath $log | Select-Object -Last 4 | ForEach-Object { Write-Host "  $_" }
if ($code -ne 0) { Stop-Package "ISCC failed (exit $code); see $log" }
if (-not (Test-Path -LiteralPath $installer -PathType Leaf)) { Stop-Package 'ISCC reported success but the installer is missing' }

# ---------------------------------------------------------------------------------------------------------------
# 6. Records
# ---------------------------------------------------------------------------------------------------------------
Step 'Records'
if ((Sha256 $binary) -ne $binaryHash) { Stop-Package 'the binary changed while the installer was made' }
$installerHash = Sha256 $installer
[IO.File]::WriteAllText($installer + '.sha256', "$installerHash  $name.exe`n", $utf8)
$lines = @("# $name.exe", "installer sha256: $installerHash", "installer bytes: $((Get-Item -LiteralPath $installer).Length)",
           "installer signature: $((Get-AuthenticodeSignature -LiteralPath $installer).Status)", "commit: $sourceCommit", "version: $version",
           "build: $($record['buildKind']), Release, release identity, distribution build", "shared: CheebowAudioKit-Shared $($shared['version']) $pinned",
           "build record sha256 (polybrisk-distribution-build.json): $(Sha256 $recordPath)",
           "script sha256 (polybrisk.iss): $(Sha256 $script)",
           "binary sha256 (before and after the compilation): $binaryHash", '',
           '# bundle -> {commoncf64}\VST3\POLYBRISK.vst3 (bytes, sha256, path)')
foreach ($file in $bundleFiles) { $full = Join-Path $bundle $file; $lines += '{0,9}  {1}  {2}' -f (Get-Item -LiteralPath $full -Force).Length, (Sha256 $full), $file }
$lines += @('', '# documents -> {app} = {autopf}\CHEEBOW\POLYBRISK (bytes, sha256, path)')
Get-ChildItem -LiteralPath $docs -Recurse -File | Sort-Object FullName | ForEach-Object { $lines += '{0,9}  {1}  {2}' -f $_.Length, (Sha256 $_.FullName), $_.FullName.Substring($docs.Length + 1) }
[IO.File]::WriteAllText($installer + '.files.txt', ($lines -join "`n") + "`n", $utf8)
Remove-Staged   # the staged copies, file by file; their hashes are in the list above
Write-Host "  $installer"
Write-Host "  sha256 $installerHash, $((Get-Item -LiteralPath $installer).Length) bytes, not signed"
Write-Host 'A local trial: not signed, not to be distributed. Nothing was installed.'
exit 0
