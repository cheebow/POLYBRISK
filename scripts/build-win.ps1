#requires -Version 7.0
<#
.SYNOPSIS
    Builds POLYBRISK on Windows (x64, MSVC, Ninja). The Windows counterpart of scripts/build.sh.

.DESCRIPTION
    One call does everything, so that no step is forgotten:
      1. finds Visual Studio (Build Tools) with vswhere and loads the x64 developer environment into this process
      2. shows the versions of MSVC, the Windows SDK, CMake and Ninja
      3. makes Git keep line endings as they are in the repository, for this process and its children only
         (CMake's FetchContent clones CheebowAudioKit-Shared, whose files are checked against SHA-256 values)
      4. configures (the arguments are passed one by one)
      5. checks the result: the shared library is the pinned one (kind=sdk), and nothing copies the built plug-in
      6. builds the targets and shows where the products are

    Nothing is installed or copied out of the build folder. Environment variables are changed in this process only.
    Without -Distribution this is a development build (the plug-in is "POLYBRISK Dev").

    -Distribution makes the distribution build instead: the release identity ("POLYBRISK", the release IDs), the
    pinned CheebowAudioKit-Shared only, every dependency fetched and compared with its pinned content, and a source
    that is exactly one commit (the configuration stops if the source has a changed or untracked file). None of
    these checks is switched off here; they are the same ones scripts/package.sh runs on macOS. The script signs
    nothing, makes no installer and publishes nothing.

    A build folder is used for one purpose only. The identity is passed and checked for both kinds of build
    (POLYBRISK_DEV_IDENTITY=ON for a development build, OFF for a distribution build), and a build folder that
    was configured for the other purpose, for another source folder, or (distribution) for another configuration
    or build kind is refused before anything is touched: what it holds stays as it is. Use another -BuildDir.

    When a distribution build has made the VST3, the script writes polybrisk-distribution-build.json into the
    build folder: the commit and tree of the source, the configuration, the pinned shared library, and the size
    and SHA-256 of every file of the bundle. scripts\package-win.ps1 packages only a bundle that matches it.

.PARAMETER Config
    CMAKE_BUILD_TYPE. The default is Release. A distribution build is Release only.

.PARAMETER BuildDir
    The build folder, relative to the product folder (or absolute). Keep it short: Windows paths are limited to
    260 characters, and Ninja puts the path of the sources into the path of the object files.

.PARAMETER Target
    The targets to build, one after the other.

.PARAMETER Parallel
    The number of parallel jobs. Lower it if the build runs out of memory.

.PARAMETER ConfigureOnly
    Configure and check, but do not build.

.PARAMETER LocalKit
    Development only: the folder of a checkout of the CheebowAudioKit development repository, used instead of the
    pinned CheebowAudioKit-Shared (FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT; the configuration reports it as
    local-kit-...). For trying a change of the shared library with the product before the next Shared is published.
    Without it, the script builds from the pinned Shared only, and stops if the build folder holds a local one.
    Use a build folder of its own for each of the two (the choice stays in CMakeCache.txt).

.PARAMETER Tests
    Also configure the test programs (POLYBRISK_BUILD_TESTS=ON): polybrisk_tests, polybrisk_render, polybrisk_qa.
    Name them with -Target to build them. Not with -Distribution.

.PARAMETER Distribution
    The distribution build (POLYBRISK_DISTRIBUTION_BUILD=ON, POLYBRISK_DEV_IDENTITY=OFF, no test programs). Not with
    -LocalKit or -Tests. The default build folder is build\wd, apart from the development one. Name the targets
    with -Target (the default builds the Standalone and the VST3).

.PARAMETER BuildKind
    With -Distribution only: what the About panel calls the build (CHEEBOW_BUILD_KIND). Trial is a build for the
    developer's own use; Release is for a build that is going to be published. It must be given: the script does
    not choose between them.

.PARAMETER Source
    The product folder to build, when it is not the one this script is in. For a distribution build of a clean
    checkout of one commit with a script that is still being changed in another work tree.

.EXAMPLE
    pwsh -NoProfile -File scripts\build-win.ps1

.EXAMPLE
    pwsh -NoProfile -File scripts\build-win.ps1 -Target PolyBrisk_Standalone -Parallel 2

.EXAMPLE
    pwsh -NoProfile -File scripts\build-win.ps1 -Tests -Target polybrisk_tests,PolyBrisk_Standalone,PolyBrisk_VST3

.EXAMPLE
    pwsh -NoProfile -File scripts\build-win.ps1 -Distribution -BuildKind Trial -Target PolyBrisk_VST3
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug', 'RelWithDebInfo')]
    [string] $Config = 'Release',
    [string] $BuildDir = '',
    [string[]] $Target = @('PolyBrisk_Standalone', 'PolyBrisk_VST3'),
    [ValidateRange(1, 64)]
    [int] $Parallel = 4,
    [switch] $ConfigureOnly,
    [string] $LocalKit = '',
    [switch] $Tests,
    [switch] $Distribution,
    [ValidateSet('', 'Release', 'Trial')]
    [string] $BuildKind = '',
    [string] $Source = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Stop-Build([string] $Message, [int] $Code = 1) {
    Write-Host "build-win: $Message" -ForegroundColor Red
    exit $Code
}

function Step([string] $Message) {
    Write-Host "==> $Message" -ForegroundColor Cyan
}

if (-not $IsWindows) { Stop-Build 'this script is for Windows (use scripts/build.sh on macOS)' }

if ($Distribution) {
    if ($LocalKit) { Stop-Build '-Distribution builds from the pinned CheebowAudioKit-Shared only: not with -LocalKit' }
    if ($Tests) { Stop-Build '-Distribution does not configure the test programs: not with -Tests' }
    if (-not $BuildKind) { Stop-Build '-Distribution needs -BuildKind Trial (for your own use) or -BuildKind Release (to be published)' }
    if ($Config -cne 'Release') { Stop-Build "-Distribution builds the Release configuration only (a package is made from a Release build): not with -Config $Config" }
}
elseif ($BuildKind) { Stop-Build '-BuildKind is for -Distribution only (a development build is always Dev)' }
if (-not $BuildDir) { $BuildDir = if ($Distribution) { 'build\wd' } else { 'build\w' } }

# The product folder is the parent of the folder of this script, unless -Source names another one.
$root = if ($Source) { [System.IO.Path]::GetFullPath($Source) } else { Split-Path -Parent $PSScriptRoot }
if (-not (Test-Path -LiteralPath (Join-Path $root 'CMakeLists.txt'))) { Stop-Build "no CMakeLists.txt in $root" }
$build = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
$build = [System.IO.Path]::GetFullPath($build)
# "pwsh -File" passes "a,b" as one string: split it here
$Target = @($Target | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$localKitPath = ''
if ($LocalKit) {
    if (-not (Test-Path -LiteralPath (Join-Path $LocalKit 'cmake\CheebowProductBuild.cmake'))) { Stop-Build "-LocalKit: no CheebowAudioKit in '$LocalKit'" }
    $localKitPath = ([System.IO.Path]::GetFullPath($LocalKit)).TrimEnd('\').Replace('\', '/')
}
$testsValue = if ($Tests) { 'ON' } else { 'OFF' }
$distributionValue = if ($Distribution) { 'ON' } else { 'OFF' }
$devIdentityValue = if ($Distribution) { 'OFF' } else { 'ON' }
$purpose = if ($Distribution) { 'distribution' } else { 'development' }
$recordName = 'polybrisk-distribution-build.json'

# One build folder, one purpose. A folder that was configured for the other kind of build keeps its cache (the
# release identity would stay in a development build, and the other way round), so it is refused here, before
# the developer environment is loaded and before CMake runs: nothing in it is changed.
$existingCache = Join-Path $build 'CMakeCache.txt'
if (Test-Path -LiteralPath $existingCache -PathType Leaf) {
    $oldCache = Get-Content -LiteralPath $existingCache
    $wanted = [ordered]@{ POLYBRISK_DISTRIBUTION_BUILD = $distributionValue; POLYBRISK_DEV_IDENTITY = $devIdentityValue }
    if ($Distribution) { $wanted['CMAKE_BUILD_TYPE'] = $Config; $wanted['CHEEBOW_BUILD_KIND'] = $BuildKind }
    foreach ($key in $wanted.Keys) {
        $found = @($oldCache | Where-Object { $_ -cmatch ('^' + $key + ':[A-Z]+=') } | ForEach-Object { $_ -replace '^[^=]+=', '' })
        $has = if ($found.Count -eq 1) { $found[0] } else { '(not set)' }
        if ($has -cne $wanted[$key]) {
            Stop-Build "the build folder was configured with $key=$has, and this is a $purpose build ($key=$($wanted[$key])). A build folder is used for one purpose only: name another one with -BuildDir. Nothing was changed in $build"
        }
    }
    $cachedSource = @($oldCache | Where-Object { $_ -cmatch '^CMAKE_HOME_DIRECTORY:INTERNAL=' } | ForEach-Object { $_ -replace '^[^=]+=', '' })
    if ($cachedSource.Count -ne 1 -or [System.IO.Path]::GetFullPath($cachedSource[0]).TrimEnd('\') -ine $root.TrimEnd('\')) {
        Stop-Build "the build folder was configured for another source folder: name another one with -BuildDir. Nothing was changed in $build"
    }
}
elseif ($Distribution -and (Test-Path -LiteralPath $build) -and @(Get-ChildItem -LiteralPath $build -Force | Select-Object -First 1).Count -gt 0) {
    Stop-Build "the build folder exists and was not configured by a build (no CMakeCache.txt): a distribution build needs a new folder. Nothing was changed in $build"
}

# ---------------------------------------------------------------------------------------------------------------
# 1. The x64 developer environment of Visual Studio, in this process only
# ---------------------------------------------------------------------------------------------------------------
Step 'Visual Studio developer environment (x64)'
$programFilesX86 = [System.Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
if (-not $programFilesX86) { Stop-Build 'the environment variable ProgramFiles(x86) is not set' }
$vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) { Stop-Build 'vswhere.exe was not found: install Visual Studio Build Tools 2022 (C++ build tools)' }
$vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0 -or -not $vsPath) { Stop-Build 'no Visual Studio installation with the MSVC x64 tools was found' }
$vsPath = @($vsPath)[0]
$devCmd = Join-Path $vsPath 'Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path -LiteralPath $devCmd)) { Stop-Build "VsDevCmd.bat was not found in $vsPath" }

# Run the batch file in a child cmd.exe and take over the environment it leaves behind (the batch file calls vswhere).
$env:PATH = (Split-Path -Parent $vswhere) + ';' + $env:PATH
$marker = '----build-win-environment----'
$devCmdLine = '"{0}" -no_logo -arch=x64 -host_arch=x64 && echo {1}&& set' -f $devCmd, $marker
$lines = & $env:ComSpec /d /s /c $devCmdLine
if ($LASTEXITCODE -ne 0) { Stop-Build 'the developer environment could not be loaded' }
$seen = $false
foreach ($line in $lines) {
    if (-not $seen) { if ($line.Trim() -eq $marker) { $seen = $true }; continue }
    $at = $line.IndexOf('=')
    if ($at -gt 0) { [System.Environment]::SetEnvironmentVariable($line.Substring(0, $at), $line.Substring($at + 1), 'Process') }
}
if (-not $seen) { Stop-Build 'the developer environment could not be read' }

# ---------------------------------------------------------------------------------------------------------------
# 2. The tools
# ---------------------------------------------------------------------------------------------------------------
Step 'Tools'
foreach ($tool in 'cl', 'link', 'rc', 'mt', 'cmake', 'ninja', 'git') {
    if (-not (Get-Command $tool -CommandType Application -ErrorAction SilentlyContinue)) { Stop-Build "$tool was not found in the developer environment" }
}
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') { Stop-Build "the developer environment targets '$($env:VSCMD_ARG_TGT_ARCH)', not x64" }
if (-not $env:WindowsSDKVersion) { Stop-Build 'no Windows SDK was found in the developer environment' }
$clBanner = (& cl 2>&1 | ForEach-Object { "$_" } | Where-Object { $_ -match '\d+\.\d+\.\d+' } | Select-Object -First 1 | Out-String).Trim()
Write-Host "  Visual Studio : $($env:VSCMD_VER) ($vsPath)"
Write-Host "  MSVC          : $($env:VCToolsVersion) / $clBanner"
Write-Host "  Windows SDK   : $($env:WindowsSDKVersion.TrimEnd('\'))"
Write-Host "  CMake         : $((& cmake --version | Select-Object -First 1)) ($((Get-Command cmake -CommandType Application | Select-Object -First 1).Source))"
Write-Host "  Ninja         : $(& ninja --version)"
Write-Host "  Git           : $(& git --version)"
Write-Host "  Product       : $root"
Write-Host "  Build folder  : $build"

# ---------------------------------------------------------------------------------------------------------------
# 3. Git keeps line endings as they are (this process and its children only)
# ---------------------------------------------------------------------------------------------------------------
# Git for Windows converts LF to CRLF on checkout when core.autocrlf is true (the default of its installer). The
# files of CheebowAudioKit-Shared are checked against the SHA-256 values of its manifest, byte for byte, so the
# clone that CMake makes must not convert them. GIT_CONFIG_COUNT / GIT_CONFIG_KEY_n / GIT_CONFIG_VALUE_n add a
# setting for the Git processes that inherit this environment; entries that are already there are kept (ours is
# added after them, so it wins).
$count = 0
if ($env:GIT_CONFIG_COUNT) {
    if (-not [int]::TryParse($env:GIT_CONFIG_COUNT, [ref] $count) -or $count -lt 0) { Stop-Build "GIT_CONFIG_COUNT is '$($env:GIT_CONFIG_COUNT)', not a number" }
}
[System.Environment]::SetEnvironmentVariable("GIT_CONFIG_KEY_$count", 'core.autocrlf', 'Process')
[System.Environment]::SetEnvironmentVariable("GIT_CONFIG_VALUE_$count", 'false', 'Process')
$env:GIT_CONFIG_COUNT = [string] ($count + 1)
$autocrlf = (& git config --get core.autocrlf | Out-String).Trim()
if ($autocrlf -ne 'false') { Stop-Build "core.autocrlf is '$autocrlf' for the child processes, not false" }
Write-Host '  core.autocrlf : false (for this build only)'

# ---------------------------------------------------------------------------------------------------------------
# 4. Configure (each argument on its own: never several -D options in one string)
# ---------------------------------------------------------------------------------------------------------------
Step "Configure ($Config)"
$cmakeArgs = @(
    '-S', $root,
    '-B', $build,
    '-G', 'Ninja',
    "-DCMAKE_BUILD_TYPE=$Config",
    '-DCMAKE_C_COMPILER=cl',
    '-DCMAKE_CXX_COMPILER=cl',
    "-DPOLYBRISK_BUILD_TESTS=$testsValue",
    '-DPOLYBRISK_COPY_PLUGIN=OFF',
    "-DPOLYBRISK_DISTRIBUTION_BUILD=$distributionValue",
    '-DJUCE_COPY_PLUGIN_AFTER_BUILD=OFF',
    "-DPOLYBRISK_DEV_IDENTITY=$devIdentityValue",
    '-DCHEEBOW_FORBID_PLUGIN_COPY=ON'
)
# The identity is always passed, never left to the cache or to the default: ON (POLYBRISK Dev) for a development
# build, OFF (the release identity) for a distribution build.
if ($Distribution) { $cmakeArgs += "-DCHEEBOW_BUILD_KIND=$BuildKind" }
if ($localKitPath) { $cmakeArgs += "-DFETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT=$localKitPath" }
& cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { Stop-Build 'the configuration failed' $LASTEXITCODE }

# ---------------------------------------------------------------------------------------------------------------
# 5. Checks before anything is built
# ---------------------------------------------------------------------------------------------------------------
Step 'Checks'
$cachePath = Join-Path $build 'CMakeCache.txt'
if (-not (Test-Path -LiteralPath $cachePath)) { Stop-Build 'CMakeCache.txt is missing' }
$cache = Get-Content -LiteralPath $cachePath

# Exactly these lines (a value with anything after it does not count).
$expected = @('POLYBRISK_COPY_PLUGIN:BOOL=OFF', "POLYBRISK_DISTRIBUTION_BUILD:BOOL=$distributionValue", "POLYBRISK_BUILD_TESTS:BOOL=$testsValue",
              "POLYBRISK_DEV_IDENTITY:BOOL=$devIdentityValue", 'CHEEBOW_FORBID_PLUGIN_COPY:BOOL=ON', 'CMAKE_GENERATOR:INTERNAL=Ninja')
if ($Distribution) { $expected += @("CHEEBOW_BUILD_KIND:STRING=$BuildKind", "CMAKE_BUILD_TYPE:STRING=$Config") }
foreach ($line in $expected) {
    if ($cache -cnotcontains $line) { Stop-Build "CMakeCache.txt does not have the line '$line': stop (nothing was built)" }
}
if (@($cache | Where-Object { $_ -match '^JUCE_COPY_PLUGIN_AFTER_BUILD:[A-Z]+=' -and $_ -cne 'JUCE_COPY_PLUGIN_AFTER_BUILD:BOOL=OFF' }).Count -gt 0) {
    Stop-Build 'JUCE_COPY_PLUGIN_AFTER_BUILD is not OFF: stop (nothing was built)'
}
$cachedKit = @($cache | Where-Object { $_ -match '^FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT:[A-Z]+=.+' })
if (-not $localKitPath -and $cachedKit.Count -gt 0) {
    Stop-Build 'the build folder uses a local CheebowAudioKit (FETCHCONTENT_SOURCE_DIR_CHEEBOWAUDIOKIT): without -LocalKit this script builds from the pinned one only. Use another build folder'
}
if ($localKitPath -and ($cachedKit.Count -ne 1 -or ($cachedKit[0] -replace '^[^=]+=', '') -cne $localKitPath)) {
    Stop-Build "the build folder does not use the CheebowAudioKit given with -LocalKit ($localKitPath)"
}
Write-Host '  auto-copy     : OFF (CMakeCache.txt)'

# No step that copies the built plug-in was generated (JUCE's copy step runs copyDir.cmake).
$ninjaFiles = @(Get-ChildItem -LiteralPath $build -Filter '*.ninja' -File -Recurse)
if ($ninjaFiles.Count -eq 0) { Stop-Build 'no build.ninja was generated' }
$copySteps = @($ninjaFiles | Select-String -SimpleMatch -Pattern 'copyDir.cmake', 'Common Files/VST3', 'Common Files\VST3', 'Audio/Plug-Ins')
if ($copySteps.Count -gt 0) {
    $copySteps | Select-Object -First 5 | ForEach-Object { Write-Host "  $($_.Path):$($_.LineNumber)" }
    Stop-Build 'a plug-in copy step was generated: stop (nothing was built)'
}
Write-Host "  copy steps    : none ($($ninjaFiles.Count) Ninja file(s) searched)"

# The shared library: the pinned export, checked file by file by the configuration.
$kitPath = Join-Path $build 'polybrisk-kit-source.txt'
if (-not (Test-Path -LiteralPath $kitPath)) { Stop-Build 'polybrisk-kit-source.txt is missing: the shared library was not checked' }
$kit = Get-Content -LiteralPath $kitPath
$kit | ForEach-Object { Write-Host "  kit           : $_" }
if ($localKitPath) {
    # A local development checkout was asked for: it must be the one that was configured, and nothing else
    if (@($kit | Where-Object { $_ -cmatch '^kind=local-kit-(matching|different)$' }).Count -ne 1) { Stop-Build 'the shared library is not a local CheebowAudioKit (kind=local-kit-... expected with -LocalKit)' }
    $kitPathLine = @($kit | Where-Object { $_ -cmatch '^path=' })
    if ($kitPathLine.Count -ne 1 -or ([System.IO.Path]::GetFullPath(($kitPathLine[0] -replace '^path=', ''))).TrimEnd('\').Replace('\', '/') -ne $localKitPath) {
        Stop-Build "the configured CheebowAudioKit is not the one given with -LocalKit ($localKitPath)"
    }
    Write-Host '  kit           : LOCAL development checkout (not the pinned Shared): a development build only' -ForegroundColor Yellow
}
elseif ($kit -cnotcontains 'kind=sdk') {
    Stop-Build 'the shared library is not the pinned CheebowAudioKit-Shared (kind=sdk expected). If its files have CRLF line endings, remove external\_deps\cheebowaudiokit-src, -subbuild and -build and run this script again'
}

if ($Distribution) {
    if ($kit -cnotcontains 'distribution=ON') { Stop-Build 'the configuration did not record a distribution build (distribution=ON expected in polybrisk-kit-source.txt)' }
    Write-Host "  distribution  : ON, release identity, About says $BuildKind"
}
else { Write-Host '  identity      : POLYBRISK Dev (development build)' }

# The source of a distribution build is exactly one commit (the configuration has checked that it is clean).
$sourceCommit = ''
$sourceTree = ''
$recordPath = Join-Path $build $recordName
if ($Distribution) {
    $sourceCommit = (& git -C $root rev-parse --verify 'HEAD^{commit}' 2>$null | Out-String).Trim()
    $sourceTree = (& git -C $root rev-parse --verify 'HEAD^{tree}' 2>$null | Out-String).Trim()
    if ($sourceCommit -cnotmatch '^[0-9a-f]{40}$' -or $sourceTree -cnotmatch '^[0-9a-f]{40}$') { Stop-Build 'the source of a distribution build must be a Git work tree: its commit could not be read' }
    if (@(& git -C $root status --porcelain --untracked-files=all).Count -ne 0) { Stop-Build 'the source has changed or untracked files: a distribution build is made from exactly one commit' }
    Write-Host "  source        : $sourceCommit"
    # The record of an earlier build of this folder does not describe what is built now
    if (Test-Path -LiteralPath $recordPath -PathType Leaf) { Remove-Item -LiteralPath $recordPath }
}

if ($ConfigureOnly) {
    Step 'Configured and checked (-ConfigureOnly: nothing was built)'
    exit 0
}

# ---------------------------------------------------------------------------------------------------------------
# 6. Build
# ---------------------------------------------------------------------------------------------------------------
foreach ($name in $Target) {
    Step "Build $name (--parallel $Parallel)"
    & cmake --build $build --target $name --parallel $Parallel
    if ($LASTEXITCODE -ne 0) { Stop-Build "the build of $name failed" $LASTEXITCODE }
}

Step 'Products'
$artefacts = Join-Path $build "PolyBrisk_artefacts\$Config"
$products = @()
if (Test-Path -LiteralPath $artefacts) {
    $products += @(Get-ChildItem -LiteralPath $artefacts -Filter '*.exe' -File -Recurse)
    $products += @(Get-ChildItem -LiteralPath $artefacts -Filter '*.vst3' -Directory -Recurse)
}
if ($products.Count -eq 0) { Write-Host "  (none found in $artefacts)" }
$products | ForEach-Object { Write-Host "  $($_.FullName)" }
if ($Distribution) {
    $wrong = @($products | Where-Object { [System.IO.Path]::GetFileNameWithoutExtension($_.Name) -cne 'POLYBRISK' })
    if ($wrong.Count -gt 0) { Stop-Build "a product does not have the release name POLYBRISK: $($wrong[0].Name)" }

    # The record package-win.ps1 asks for: which commit, which configuration, which shared library, which bytes.
    # Written only here, after a distribution build of this folder made the bundle. No paths of this PC in it.
    $bundle = Join-Path $artefacts 'VST3\POLYBRISK.vst3'
    if (Test-Path -LiteralPath $bundle -PathType Container) {
        if ((& git -C $root rev-parse --verify 'HEAD^{commit}' | Out-String).Trim() -cne $sourceCommit -or @(& git -C $root status --porcelain --untracked-files=all).Count -ne 0) {
            Stop-Build 'the source changed while it was built: no build record was written'
        }
        $infoPath = Join-Path $build 'cheebow-build-info\CheebowBuildInfo.h'
        if (-not (Test-Path -LiteralPath $infoPath -PathType Leaf)) { Stop-Build 'CheebowBuildInfo.h is missing: no build record was written' }
        $about = @{ VERSION = ''; KIND = ''; COMMIT = '' }
        foreach ($line in Get-Content -LiteralPath $infoPath) { if ($line -cmatch '^#define CHEEBOW_BUILD_(VERSION|KIND|COMMIT) "([^"]*)"$') { $about[$Matches[1]] = $Matches[2] } }
        if ($about['KIND'] -cne $BuildKind -or -not $about['COMMIT'] -or -not $sourceCommit.StartsWith($about['COMMIT'])) {
            Stop-Build "the About information of the build ($($about['KIND']) $($about['COMMIT'])) is not $BuildKind of $sourceCommit : no build record was written"
        }
        $kitValue = @{ kind = ''; pinnedSdkVersion = ''; pinnedSdkCommit = ''; head = '' }
        foreach ($line in $kit) { if ($line -cmatch '^([A-Za-z]+)=(.*)$') { $kitValue[$Matches[1]] = $Matches[2] } }
        $files = @(Get-ChildItem -LiteralPath $bundle -Recurse -File -Force | Sort-Object { $_.FullName.Substring($bundle.Length + 1) } | ForEach-Object {
            [ordered]@{ path = $_.FullName.Substring($bundle.Length + 1).Replace('\', '/'); bytes = $_.Length; sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant() } })
        $record = [ordered]@{
            format = 1; product = 'POLYBRISK'; bundle = 'POLYBRISK.vst3'; version = $about['VERSION']; buildKind = $BuildKind; config = $Config
            devIdentity = 'OFF'; distribution = 'ON'; sourceCommit = $sourceCommit; sourceTree = $sourceTree; aboutCommit = $about['COMMIT']
            shared = [ordered]@{ kind = $kitValue['kind']; version = $kitValue['pinnedSdkVersion']; commit = $kitValue['pinnedSdkCommit']; head = $kitValue['head'] }
            files = $files
        }
        [System.IO.File]::WriteAllText($recordPath, (($record | ConvertTo-Json -Depth 5) -replace "`r`n", "`n") + "`n", [System.Text.UTF8Encoding]::new($false))
        Write-Host "  build record  : $recordPath ($($files.Count) files of the bundle)"
    }
    else { Write-Host '  build record  : not written (the VST3 was not built)' }
}
Write-Host 'Nothing was installed: the products stay in the build folder.'
exit 0
