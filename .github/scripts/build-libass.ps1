#requires -Version 7.4
[CmdletBinding()]
param(
    [ValidateSet('static', 'shared')]
    [string] $LibraryType = 'shared',
    [string] $InstallPrefix,
    [string] $WorkingDirectory,
    [string] $DependencyPrefix,
    [string] $PackageOutputDirectory,
    [ValidateSet('x64')]
    [string] $Architecture = 'x64'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$repositoryRoot = (Resolve-Path "$PSScriptRoot/../..").Path
$versionsFile = Join-Path $repositoryRoot '.github/dependency-versions.env'
foreach ($line in Get-Content -LiteralPath $versionsFile) {
    if ($line -match '^([A-Z][A-Z0-9_]*)=(.+)$') {
        [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}
$requiredVersions = @(
    'NASM_MIN_VERSION', 'MESON_VERSION', 'FREETYPE_VERSION', 'HARFBUZZ_VERSION',
    'FRIBIDI_VERSION', 'LIBPNG_VERSION', 'ZLIB_VERSION', 'LIBASS_VERSION'
    if ($IsWindows) { 'MSVC_ABI_VERSION', 'MSVC_RUNTIME' } else { 'FONTCONFIG_VERSION' }
)
foreach ($name in $requiredVersions) {
    if ([string]::IsNullOrWhiteSpace([Environment]::GetEnvironmentVariable($name))) {
        throw "Missing $name in $versionsFile"
    }
}

if ($PackageOutputDirectory -and $LibraryType -ne 'shared') {
    throw 'Packaging is only supported for shared libass builds.'
}
if ($env:JOBS -and $env:JOBS -notmatch '^[1-9][0-9]*$') { throw 'Invalid JOBS' }

# Linux reuses bare repositories across clean builds. Windows also accepts the
# versioned source checkouts used by the static and shared workflows.
function Initialize-GitSource($Name, $Project, $Tag, $Commit, $Destination) {
    $url = "https://github.com/$Project.git"
    if ($IsLinux) {
        $bare = Join-Path $cache "$Name.git"
        if (!(Test-Path -LiteralPath $bare)) { git init --quiet --bare $bare }
        if (!(git -C $bare tag --list $Tag)) { git -C $bare fetch --depth=1 $url tag $Tag }
        if ((git -C $bare rev-parse "refs/tags/$Tag^{commit}") -ne $Commit) {
            throw "Unexpected $Project revision for $Tag"
        }
        "$Name.commit=$Commit" | Add-Content -LiteralPath "$work/versions"
        if ($Name -ne 'libass') {
            git -C $bare archive "--prefix=$Name/" $Commit | tar xf - -C $sources
            return
        }
        # libass embeds git describe in its runtime diagnostics.
        $url = $bare
    }
    if (!(Test-Path -LiteralPath $Destination)) {
        git -c core.longpaths=true init --quiet $Destination
        git -C $Destination -c core.longpaths=true fetch --quiet --depth=1 $url tag $Tag
        git -C $Destination -c core.longpaths=true checkout --quiet --detach $Commit
    }
    if (!(Test-Path -LiteralPath "$Destination/.git") -or
        (git -C $Destination rev-parse HEAD) -ne $Commit -or
        (git -C $Destination rev-parse "refs/tags/$Tag^{commit}") -ne $Commit) {
        throw "Expected $Project $Tag ($Commit) at $Destination"
    }
}

function Expand-SourceArchive($Name, $Version, $Url, $Hash, $Destination = "$sources/$Name") {
    $extension = [IO.Path]::GetExtension($Url)
    $file = Join-Path $cache "$Name-$Version.tar$extension"
    $download = !(Test-Path -LiteralPath $file)
    $inputFile = if ($download) { "$work/$Name.tar$extension" } else { $file }
    if ($download) { curl -fLSs --retry 2 --connect-timeout 15 --max-time 180 $Url -o $inputFile }
    if ((Get-FileHash -LiteralPath $inputFile -Algorithm SHA256).Hash -ne $Hash) {
        throw "Unexpected SHA-256 for $inputFile"
    }
    if ($download) { Move-Item -LiteralPath $inputFile -Destination $file }
    New-Item -ItemType Directory -Path $Destination | Out-Null
    tar xf $file --strip-components=1 -C $Destination
    "$Name.sha256=$Hash" | Add-Content -LiteralPath "$work/versions"
}

function Invoke-MesonBuild($Source, $Build, $Type, $Options, [switch] $DevelOnly) {
    $setup = @('setup', $Build, $Source, "--prefix=$installRoot", '--buildtype=release',
               "--default-library=$Type", '-Db_ndebug=true')
    if ($IsLinux) { $setup += '--libdir=lib', '-Db_staticpic=true' }
    if (Test-Path -LiteralPath "$Build/meson-private") { $setup += '--wipe' }
    & $meson @setup @Options
    $compile = @('compile', '-C', $Build)
    if ($env:JOBS) { $compile += '-j', $env:JOBS }
    & $meson @compile
    $install = @('install', '-C', $Build, '--no-rebuild')
    # Fontconfig must look in /etc/fonts at runtime, but never install files there.
    if ($DevelOnly) { $install += '--tags', 'devel' }
    & $meson @install
}

if ($IsWindows) {
    if (!$InstallPrefix -or !$PSBoundParameters.ContainsKey('LibraryType')) {
        throw 'Windows builds require -LibraryType and -InstallPrefix.'
    }
    if ($env:VCToolsVersion -notmatch '^(\d+)\.' -or $Matches[1] -ne $env:MSVC_ABI_VERSION) {
        throw "Initialize an MSVC $env:MSVC_ABI_VERSION developer shell before building."
    }
    if ($env:MSVC_RUNTIME -ne 'MT') { throw 'Expected the static MSVC runtime (MT).' }
    $work = if ($WorkingDirectory) { [IO.Path]::GetFullPath($WorkingDirectory) } else { $PWD.Path }
    $installRoot = [IO.Path]::GetFullPath($InstallPrefix)
    $sourceRoot = Join-Path $work "libass-$env:LIBASS_VERSION"
    $sources = Join-Path $sourceRoot 'subprojects'
    $wrapSources = $sources
    $buildRoot = Join-Path $sourceRoot "build-$LibraryType"
    $meson = 'meson'
} elseif ($IsLinux -and (uname -m) -eq 'x86_64') {
    if ($InstallPrefix -or $DependencyPrefix -or $LibraryType -ne 'shared') {
        throw 'Linux builds the standalone shared package with private dependencies. Use -WorkingDirectory for its build root.'
    }
    $root = if ($WorkingDirectory) { [IO.Path]::GetFullPath($WorkingDirectory) } else { "$repositoryRoot/build/libass-linux" }
    $cache = Join-Path $root 'cache'
    New-Item -ItemType Directory -Force -Path $cache | Out-Null
    $work = mktemp -d "$root/build.XXXXXXXX"
    Write-Output "Working in $work"
    $sources = "$work/src"
    $sourceRoot = "$sources/libass"
    $wrapSources = "$sources/freetype2/subprojects"
    $buildRoot = "$work/build-libass"
    $installRoot = "$work/prefix"
    if (!$PackageOutputDirectory) { $PackageOutputDirectory = "$root/dist" }
    $env:JOBS = $env:JOBS ?? '3'
    $env:LC_ALL = 'C'
    $xclangVersion = '23.1.6.1'
    $env:XCLANG_ROOT = "$work/xclang"
    Expand-SourceArchive xclang $xclangVersion `
        "https://github.com/clice-io/xclang/releases/download/$xclangVersion/xclang-$xclangVersion-x86_64-unknown-linux-gnu.tar.xz" `
        '6d46d5fc5b56c88f2529d7318f886b3dfa790e384a8ec42dfbc33d58af10eb7e' $env:XCLANG_ROOT
    $env:PATH = "$env:XCLANG_ROOT/bin:$env:PATH"
    $env:AR = 'llvm-ar'
    $env:CC = 'clang'
    $env:CXX = 'clang++'
    $env:CFLAGS = "-march=x86-64 -ffile-prefix-map=$work=."
    $env:CXXFLAGS = $env:CFLAGS
    $env:PKG_CONFIG_LIBDIR = "$installRoot/lib/pkgconfig"
    $env:PKG_CONFIG_PATH = ''
    $env:MESON_PACKAGE_CACHE_DIR = $cache
    $meson = "$sources/meson/meson.py"
} else {
    throw 'This build supports Windows x64 and Linux x86-64.'
}

$nasmVersionOutput = nasm -v
if ($nasmVersionOutput -notmatch 'NASM version (\d+\.\d+(?:\.\d+)?)' -or
    [version]$Matches[1] -lt [version]$env:NASM_MIN_VERSION) {
    throw "Expected NASM >= $env:NASM_MIN_VERSION. Found $nasmVersionOutput."
}
$nasmVersionText = $Matches[1]

New-Item -ItemType Directory -Force -Path $work | Out-Null
Initialize-GitSource libass libass/libass $env:LIBASS_VERSION '4a05d8127f525943ebf45fdc6497c9e665947f0d' $sourceRoot
if ($DependencyPrefix) {
    $dependencyPkgConfig = Join-Path ([IO.Path]::GetFullPath($DependencyPrefix)) 'lib/pkgconfig'
    if (!(Test-Path -LiteralPath "$dependencyPkgConfig/freetype2.pc")) {
        throw "Prebuilt dependency package is incomplete: $DependencyPrefix"
    }
    $env:PKG_CONFIG_PATH = $dependencyPkgConfig
} else {
    New-Item -ItemType Directory -Force -Path $sources | Out-Null
    $freetypeTag = 'VER-' + $env:FREETYPE_VERSION.Replace('.', '-')
    Initialize-GitSource freetype2 freetype/freetype $freetypeTag '0a0221a1347e2f1e07c395263540026e9a0aa7c7' "$sources/freetype2"
    Initialize-GitSource fribidi fribidi/fribidi "v$env:FRIBIDI_VERSION" '68162babff4f39c4e2dc164a5e825af93bda9983' "$sources/fribidi"
    Initialize-GitSource harfbuzz harfbuzz/harfbuzz $env:HARFBUZZ_VERSION '56feae4035bdd48f62ba2b8d8c16232d4d89b3a4' "$sources/harfbuzz"
    foreach ($pair in "libpng-$env:LIBPNG_VERSION", "zlib-$env:ZLIB_VERSION") {
        $wrap = "$sources/freetype2/subprojects/$($pair.Split('-')[0]).wrap"
        if ((Get-Content -LiteralPath $wrap) -notcontains "directory = $pair") {
            throw "$wrap does not describe $pair. Update it together with dependency-versions.env."
        }
    }
}

if ($IsLinux) {
    $env:SOURCE_DATE_EPOCH = git -C $sourceRoot log -1 --format=%ct
    $expatVersion = '2.11.0'
    Expand-SourceArchive meson $env:MESON_VERSION "https://files.pythonhosted.org/packages/source/m/meson/meson-$env:MESON_VERSION.tar.gz" `
        '698feae069cef3ecd4d7aaf281d7df359bdfcf555a9a1564383d3b913fa8a736'
    Expand-SourceArchive fontconfig $env:FONTCONFIG_VERSION `
        "https://gitlab.freedesktop.org/fontconfig/fontconfig/-/archive/$env:FONTCONFIG_VERSION/fontconfig-$env:FONTCONFIG_VERSION.tar.gz" `
        '82e73b26adad651b236e5f5d4b3074daf8ff0910188808496326bd3449e5261d'
    Expand-SourceArchive expat $expatVersion "https://github.com/libexpat/libexpat/archive/R_$($expatVersion.Replace('.', '_')).tar.gz" `
        '4b85df712560046e50a272887c0d558ad0c58528dd49fd40cae3630993d4e813'
}
if ((& $meson --version) -ne $env:MESON_VERSION) { throw "Expected Meson $env:MESON_VERSION." }

# The Windows fallback builds these as Meson subprojects. Linux needs separate
# archives so Fontconfig and libass use the same FreeType and can be relinked.
$dependencyOptions = [ordered]@{
    freetype2 = @('harfbuzz=disabled', 'brotli=disabled', 'bzip2=disabled', 'png=enabled', 'zlib=enabled')
    fribidi = @('bin=false', 'docs=false', 'tests=false')
    harfbuzz = @('tests=disabled', 'introspection=disabled', 'docs=disabled', 'utilities=disabled',
                 'cairo=disabled', 'chafa=disabled', 'glib=disabled', 'gobject=disabled', 'icu=disabled',
                 'freetype=disabled', 'png=disabled', 'zlib=disabled', 'subset=disabled', 'raster=disabled',
                 'vector=disabled', 'gpu=disabled')
}
$ltoEnabled = if ($LibraryType -eq 'shared') { 'true' } else { 'false' }
$options = @('-Dc_std=c11', "-Db_lto=$ltoEnabled", '-Dasm=enabled', '-Dlarge-tiles=false',
             '-Dlibunibreak=disabled', '-Dtest=disabled', '-Dcompare=disabled', '-Dprofile=disabled',
             '-Dfuzz=disabled', '-Dcheckasm=disabled')
if ($IsWindows) {
    $options += '-Db_vscrt=static_from_buildtype', '-Dfontconfig=disabled', '-Ddirectwrite=enabled'
    if ($DependencyPrefix) {
        $options += '--wrap-mode=nofallback'
    } else {
        $options += '--wrap-mode=forcefallback'
        foreach ($project in @($dependencyOptions.Keys) + 'zlib' + 'libpng') {
            $options += "-D${project}:default_library=static", "-D${project}:b_lto=false"
            foreach ($setting in $dependencyOptions[$project]) { $options += "-D${project}:$setting" }
        }
    }
} else {
    foreach ($project in $dependencyOptions.Keys) {
        $argsForProject = foreach ($setting in $dependencyOptions[$project]) { "-D$setting" }
        if ($project -eq 'freetype2') { $argsForProject += '--force-fallback-for=zlib,libpng' }
        else { $argsForProject += '--wrap-mode=nofallback' }
        if ($project -eq 'harfbuzz') { $argsForProject += '-Dauto_features=disabled' }
        Invoke-MesonBuild "$sources/$project" "$work/build-$project" static $argsForProject
    }
    cmake -S "$sources/expat/expat" -B "$work/build-expat" -G Ninja -DCMAKE_BUILD_TYPE=Release `
        "-DCMAKE_INSTALL_PREFIX=$installRoot" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POSITION_INDEPENDENT_CODE=ON `
        -DEXPAT_SHARED_LIBS=OFF -DEXPAT_BUILD_DOCS=OFF -DEXPAT_BUILD_TESTS=OFF `
        -DEXPAT_BUILD_EXAMPLES=OFF -DEXPAT_BUILD_TOOLS=OFF
    cmake --build "$work/build-expat" --parallel $env:JOBS --target install
    Invoke-MesonBuild "$sources/fontconfig" "$work/build-fontconfig" static @(
        '--wrap-mode=nofallback', '-Dauto_features=disabled', '-Dcache-build=disabled',
        '-Dxml-backend=expat', '-Diconv=enabled', '-Dbaseconfig-dir=/etc/fonts',
        '-Dcache-dir=/var/cache/fontconfig', '-Dtemplate-dir=/usr/share/fontconfig/conf.avail'
    ) -DevelOnly
    $options += '--wrap-mode=nofallback', '-Dfontconfig=enabled', '-Ddirectwrite=disabled'
}
$mesonLibrary = if ($IsLinux) { 'static' } else { $LibraryType }
Invoke-MesonBuild $sourceRoot $buildRoot $mesonLibrary $options

if ($IsWindows) {
    $pkgConfigRoot = Join-Path $installRoot "lib/pkgconfig"
    if (Test-Path -LiteralPath $pkgConfigRoot) {
        foreach ($pcFile in Get-ChildItem -LiteralPath $pkgConfigRoot -Filter "*.pc") {
            $content = Get-Content -LiteralPath $pcFile.FullName -Raw
            $content = [Regex]::Replace($content, '(?m)^prefix=.*$', 'prefix=${pcfiledir}/../..')
            Set-Content -LiteralPath $pcFile.FullName -Value $content -Encoding utf8NoBOM -NoNewline
        }
    }
}

$installedLicenses = Join-Path $installRoot 'LICENSES'
New-Item -ItemType Directory -Force -Path $installedLicenses | Out-Null
Copy-Item -LiteralPath "$sourceRoot/COPYING" -Destination "$installedLicenses/libass.txt" -Force
if (!$DependencyPrefix) {
    $licenses = @{
        'freetype' = "$sources/freetype2/LICENSE.TXT"
        'harfbuzz' = "$sources/harfbuzz/COPYING"
        'fribidi' = "$sources/fribidi/COPYING"
        'libpng' = "$wrapSources/libpng-$env:LIBPNG_VERSION/LICENSE"
        'zlib' = "$wrapSources/zlib-$env:ZLIB_VERSION/LICENSE"
    }
    if ($IsLinux) {
        $licenses += @{
            'fontconfig' = "$sources/fontconfig/COPYING"
            'expat' = "$sources/expat/expat/COPYING"
            'fribidi-authors' = "$sources/fribidi/AUTHORS"
            'freetype-FTL' = "$sources/freetype2/docs/FTL.TXT"
            'freetype-bdf' = "$sources/freetype2/src/bdf/README"
            'freetype-pcf' = "$sources/freetype2/src/pcf/README"
        }
    }
    foreach ($license in $licenses.GetEnumerator()) {
        Copy-Item -LiteralPath $license.Value -Destination "$installedLicenses/$($license.Key).txt" -Force
    }
}
if (!$PackageOutputDirectory) { return }

$outputRoot = [IO.Path]::GetFullPath($PackageOutputDirectory)
$platform = if ($IsWindows) { 'windows' } else { 'linux' }
$packageName = "libass-$env:LIBASS_VERSION-$platform-$Architecture"
$packageRoot = if ($IsWindows) { Join-Path $outputRoot $packageName } else { Join-Path $work $packageName }
if (Test-Path -LiteralPath $packageRoot) {
    Remove-Item -LiteralPath $packageRoot -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $outputRoot, "$packageRoot/include/ass", "$packageRoot/LICENSES" | Out-Null
foreach ($header in 'ass.h', 'ass_types.h') {
    $path = "$installRoot/include/ass/$header"
    $target = "$packageRoot/include/ass/$header"
    if ($IsLinux) {
        # Match the Windows SDK bytes used to generate the Aegisub loader.
        [IO.File]::WriteAllText($target, [IO.File]::ReadAllText($path).ReplaceLineEndings("`r`n"))
    } else {
        Copy-Item -LiteralPath $path -Destination $target
    }
}
Copy-Item -LiteralPath "$installedLicenses/libass.txt" -Destination "$packageRoot/LICENSES"
$dependencyLicenses = if ($DependencyPrefix) { Join-Path $DependencyPrefix 'LICENSES' } else { $installedLicenses }
Get-ChildItem -LiteralPath $dependencyLicenses -Filter '*.txt' |
    Where-Object Name -ne 'libass.txt' |
    Copy-Item -Destination "$packageRoot/LICENSES"

$versions = [ordered]@{
    libass = $env:LIBASS_VERSION
    freetype = $env:FREETYPE_VERSION
    harfbuzz = $env:HARFBUZZ_VERSION
    fribidi = $env:FRIBIDI_VERSION
    libpng = $env:LIBPNG_VERSION
    zlib = $env:ZLIB_VERSION
    meson = $env:MESON_VERSION
}
if ($IsLinux) {
    $versions.fontconfig = $env:FONTCONFIG_VERSION
    $versions.expat = $expatVersion
    foreach ($project in 'libass', 'harfbuzz', 'fribidi', 'fontconfig', 'expat', 'libpng', 'zlib') {
        $version = pkg-config --modversion $project
        if ($version -ne $versions[$project]) { throw "Unexpected $project version $version" }
        "$project=$version" | Add-Content -LiteralPath "$work/versions"
    }
    "freetype=$($versions.freetype)", "meson=$($versions.meson)", "nasm=$nasmVersionOutput" |
        Add-Content -LiteralPath "$work/versions"
    bash "$PSScriptRoot/package-libass-linux.sh" $work $packageName $outputRoot $repositoryRoot
    return
}

New-Item -ItemType Directory -Path "$packageRoot/bin" | Out-Null
$installedDlls = @(Get-ChildItem -LiteralPath (Join-Path $installRoot "bin") -Filter "ass*.dll")
if ($installedDlls.Count -ne 1) {
    throw "Expected exactly one installed libass DLL; found $($installedDlls.Count)."
}
Copy-Item -LiteralPath $installedDlls[0].FullName -Destination (Join-Path $packageRoot "bin/ass.dll")

@(
    foreach ($entry in $versions.GetEnumerator()) { "$($entry.Key)=$($entry.Value)" }
    "nasm=$nasmVersionText",
    "msvc_abi=$env:MSVC_ABI_VERSION",
    "msvc_toolset=$env:VCToolsVersion",
    "msvc_runtime=$env:MSVC_RUNTIME",
    "windows_sdk=$env:WindowsSDKVersion",
    "architecture=$Architecture",
    "configuration=release,libass-lto=$ltoEnabled,dependency-lto=false,nasm,directwrite,static-runtime,static-dependencies"
) | Set-Content -LiteralPath (Join-Path $packageRoot "VERSIONS.txt") -Encoding utf8

$dllPath = Join-Path $packageRoot "bin/ass.dll"
$handle = [Runtime.InteropServices.NativeLibrary]::Load($dllPath)
try {
    foreach ($export in @("ass_library_init", "ass_renderer_init", "ass_render_frame")) {
        $address = [IntPtr]::Zero
        if (-not [Runtime.InteropServices.NativeLibrary]::TryGetExport($handle, $export, [ref] $address)) {
            throw "Missing required export '$export' in $dllPath"
        }
    }
}
finally {
    [Runtime.InteropServices.NativeLibrary]::Free($handle)
}

$dependencies = (& dumpbin /nologo /dependents $dllPath | Out-String)
if ($LASTEXITCODE -ne 0) {
    throw "dumpbin failed while checking $dllPath"
}

$forbiddenDependencies = "freetype|harfbuzz|fribidi|libpng|zlib|libgcc|libstdc\+\+|msvcp|vcruntime|ucrtbase|api-ms-win-crt"
if ($dependencies -match $forbiddenDependencies) {
    throw "ass.dll has a forbidden dynamic dependency:`n$dependencies"
}

$packagedDlls = @(Get-ChildItem -LiteralPath $packageRoot -Recurse -Filter "*.dll")
if ($packagedDlls.Count -ne 1) {
    throw "The package must contain exactly one DLL; found $($packagedDlls.Count)."
}

$archivePath = Join-Path $outputRoot "$packageName.zip"
Compress-Archive -Force -Path (Join-Path $packageRoot "*") -DestinationPath $archivePath -CompressionLevel Optimal
Write-Output $archivePath

if (-not [string]::IsNullOrWhiteSpace($env:GITHUB_OUTPUT)) {
    "asset_path=$archivePath" | Add-Content -LiteralPath $env:GITHUB_OUTPUT
    "asset_name=$packageName.zip" | Add-Content -LiteralPath $env:GITHUB_OUTPUT
}