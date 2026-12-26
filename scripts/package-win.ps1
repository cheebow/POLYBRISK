#requires -Version 7.0
<#
.SYNOPSIS
    Makes the Windows installer of the POLYBRISK VST3 (x64) from a bundle that is already built. A local trial:
    the installer is not signed and its file name says TEST.

.DESCRIPTION
    Takes a VST3 bundle made by scripts\build-win.ps1 -Distribution and wraps it with Inno Setup
    (scripts\win-installer\polybrisk.iss). It builds nothing and changes nothing in the bundle: the files that were
    checked (pluginval) are the files that go into the installer, and their SHA-256 values are written next to it.

      1. checks the bundle: the release name and class names (never "POLYBRISK Dev"), one x64 binary, the version of
         CMakeLists.txt, nothing but the files a VST3 bundle has, and that it is not an installed one
      2. stages the documents from the product folder: LICENSE.txt (LICENSE followed by THIRD_PARTY_NOTICES.md, as
         the macOS installer shows it), THIRD_PARTY_NOTICES.md and licenses\
      3. compiles the installer with ISCC.exe
      4. writes <installer>.sha256 and <installer>.files.txt (every file of the bundle and the documents, with sizes
         and SHA-256 values, and the binary's hash before and after the compilation)

    The installer is never started here, nothing is installed, signed or published. Installing it is the user's step.

.PARAMETER Vst3Path
    The built bundle (...\PolyBrisk_artefacts\Release\VST3\POLYBRISK.vst3).

.PARAMETER Commit
    The commit the bundle was built from (7 or more hexadecimal characters); it goes into the file name.

.PARAMETER OutDir
    Where the installer is written. A new or empty folder outside the product folder.

.PARAMETER Source
    The product folder the documents and the version are read from, when it is not the one this script is in.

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

function Stop-Package([string] $Message) { Write-Host "package-win: $Message" -ForegroundColor Red; exit 1 }
function Step([string] $Message) { Write-Host "==> $Message" -ForegroundColor Cyan }
function Sha256([string] $Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

if (-not $IsWindows) { Stop-Package 'this script is for Windows (use scripts/package.sh on macOS)' }
$root = if ($Source) { [IO.Path]::GetFullPath($Source) } else { Split-Path -Parent $PSScriptRoot }
$script = Join-Path $PSScriptRoot 'win-installer\polybrisk.iss'
if (-not (Test-Path -LiteralPath $script -PathType Leaf)) { Stop-Package "the Inno Setup script is missing ($script)" }
# The installer must never delete in bulk and never close a host by force: refused before anything else is done
& (Join-Path $PSScriptRoot 'win-installer\check-installer-safety.ps1') -Script $script
if ($LASTEXITCODE -ne 0) { Stop-Package 'polybrisk.iss was refused by check-installer-safety.ps1: nothing was compiled' }
$cmake = Join-Path $root 'CMakeLists.txt'
if (-not (Test-Path -LiteralPath $cmake -PathType Leaf)) { Stop-Package "no CMakeLists.txt in $root" }
$versionLine = @(Get-Content -LiteralPath $cmake | Where-Object { $_ -match '^project\(PolyBrisk VERSION ([0-9]+\.[0-9]+\.[0-9]+)' })
if ($versionLine.Count -ne 1 -or $versionLine[0] -notmatch 'VERSION ([0-9]+\.[0-9]+\.[0-9]+)') { Stop-Package 'the version could not be read from CMakeLists.txt' }
$version = $Matches[1]

# ---------------------------------------------------------------------------------------------------------------
# 1. The bundle
# ---------------------------------------------------------------------------------------------------------------
Step 'Bundle'
if (-not (Test-Path -LiteralPath $Vst3Path -PathType Container)) { Stop-Package "the VST3 bundle was not found ($Vst3Path)" }
$bundle = (Resolve-Path -LiteralPath $Vst3Path).Path.TrimEnd('\')
if ((Split-Path -Leaf $bundle) -cne 'POLYBRISK.vst3') { Stop-Package "the bundle is not POLYBRISK.vst3 (the release identity): $(Split-Path -Leaf $bundle)" }
foreach ($installed in $env:CommonProgramFiles, [Environment]::GetEnvironmentVariable('CommonProgramFiles(x86)')) {
    if ($installed -and $bundle.StartsWith((Join-Path $installed 'VST3'), [StringComparison]::OrdinalIgnoreCase)) { Stop-Package 'the bundle is an installed one; only a built one is packaged' }
}
$expectedFiles = @('Contents\Resources\moduleinfo.json', 'Contents\x86_64-win\POLYBRISK.vst3', 'Plugin.ico', 'desktop.ini')
$bundleFiles = @(Get-ChildItem -LiteralPath $bundle -Recurse -File -Force | ForEach-Object { $_.FullName.Substring($bundle.Length + 1) } | Sort-Object)
$difference = @(Compare-Object $expectedFiles $bundleFiles)
if ($difference.Count -gt 0) { Stop-Package "the bundle does not hold exactly the files of a VST3 bundle: $(($difference | ForEach-Object { $_.SideIndicator + ' ' + $_.InputObject }) -join ', ')" }
$binary = Join-Path $bundle 'Contents\x86_64-win\POLYBRISK.vst3'
$header = [IO.File]::ReadAllBytes($binary)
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
# 2. Output folder and documents
# ---------------------------------------------------------------------------------------------------------------
Step 'Documents'
$out = [IO.Path]::GetFullPath($OutDir)
if ($out.StartsWith($root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) -and -not $out.StartsWith((Join-Path $root 'build') + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Stop-Package 'the output folder is inside the product folder (outside build\): choose another one'
}
New-Item -ItemType Directory -Force -Path $out | Out-Null
$test = if ($Label) { "TEST-$Label" } else { 'TEST' }
$name = "POLYBRISK-$version-Windows-x64-$test-UNSIGNED-$($Commit.Substring(0, 7))"
$installer = Join-Path $out ($name + '.exe')
if (Test-Path -LiteralPath $installer) { Stop-Package "the installer is already there ($installer): it is not replaced" }
$docs = Join-Path $out '_docs'
if (Test-Path -LiteralPath $docs) { Stop-Package "the staging folder is already there ($docs)" }
New-Item -ItemType Directory -Path $docs, (Join-Path $docs 'licenses') | Out-Null
foreach ($needed in 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'licenses\ADDITIONAL_THIRD_PARTY_NOTICES.txt') {
    if (-not (Test-Path -LiteralPath (Join-Path $root $needed) -PathType Leaf)) { Stop-Package "the product folder has no $needed" }
}
$utf8 = [Text.UTF8Encoding]::new($false)
$license = [IO.File]::ReadAllText((Join-Path $root 'LICENSE'), $utf8)
$notices = [IO.File]::ReadAllText((Join-Path $root 'THIRD_PARTY_NOTICES.md'), $utf8)
# The same text the macOS installer shows: the licence, a rule, the notices
[IO.File]::WriteAllText((Join-Path $docs 'LICENSE.txt'), $license + "`n`n==========================================================================`n`n" + $notices, $utf8)
Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination $docs
Get-ChildItem -LiteralPath (Join-Path $root 'licenses') -File | ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $docs 'licenses') }
Get-ChildItem -LiteralPath $docs -Recurse -File | ForEach-Object { Write-Host "  $($_.FullName.Substring($docs.Length + 1)) ($($_.Length) bytes)" }

# ---------------------------------------------------------------------------------------------------------------
# 3. Compile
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
$log = Join-Path $out ($name + '.iscc.log')
& $Iscc @isccArgs *> $log
$code = $LASTEXITCODE
Get-Content -LiteralPath $log | Select-Object -Last 4 | ForEach-Object { Write-Host "  $_" }
if ($code -ne 0) { Stop-Package "ISCC failed (exit $code); see $log" }
if (-not (Test-Path -LiteralPath $installer -PathType Leaf)) { Stop-Package 'ISCC reported success but the installer is missing' }

# ---------------------------------------------------------------------------------------------------------------
# 4. Records
# ---------------------------------------------------------------------------------------------------------------
Step 'Records'
if ((Sha256 $binary) -ne $binaryHash) { Stop-Package 'the binary changed while the installer was made' }
$installerHash = Sha256 $installer
[IO.File]::WriteAllText($installer + '.sha256', "$installerHash  $name.exe`n", $utf8)
$lines = @("# $name.exe", "installer sha256: $installerHash", "installer bytes: $((Get-Item -LiteralPath $installer).Length)",
           "installer signature: $((Get-AuthenticodeSignature -LiteralPath $installer).Status)", "commit: $Commit", "version: $version",
           "script sha256 (polybrisk.iss): $(Sha256 $script)",
           "binary sha256 (before and after the compilation): $binaryHash", '',
           '# bundle -> {commoncf64}\VST3\POLYBRISK.vst3 (bytes, sha256, path)')
foreach ($file in $bundleFiles) { $full = Join-Path $bundle $file; $lines += '{0,9}  {1}  {2}' -f (Get-Item -LiteralPath $full -Force).Length, (Sha256 $full), $file }
$lines += @('', '# documents -> {app} = {autopf}\CHEEBOW\POLYBRISK (bytes, sha256, path)')
Get-ChildItem -LiteralPath $docs -Recurse -File | Sort-Object FullName | ForEach-Object { $lines += '{0,9}  {1}  {2}' -f $_.Length, (Sha256 $_.FullName), $_.FullName.Substring($docs.Length + 1) }
[IO.File]::WriteAllText($installer + '.files.txt', ($lines -join "`n") + "`n", $utf8)
Remove-Item -LiteralPath $docs -Recurse -Force   # the staged copies; their hashes are in the list above
Write-Host "  $installer"
Write-Host "  sha256 $installerHash, $((Get-Item -LiteralPath $installer).Length) bytes, not signed"
Write-Host 'A local trial: not signed, not to be distributed. Nothing was installed.'
exit 0
