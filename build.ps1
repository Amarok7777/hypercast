# Builds Hypercast into dist\Hypercast, then release\Hypercast-<version>-win64.zip and release\Hypercast-Setup.exe.
# Needs Visual Studio 2022 (C++ desktop) and the Windows SDK. Nothing is downloaded.
#   .\build.ps1            build
#   .\build.ps1 -Debug     build with debug information and no optimisation
#   .\build.ps1 -Compile   only check that the C++ compiles
# version.txt holds the version, update-repo.txt the GitHub repository ("owner/name") updates come from.
param([switch]$Debug, [switch]$Compile)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$out = Join-Path $root 'build'
$dist = Join-Path $root 'dist\Hypercast'
$release = Join-Path $root 'release'
New-Item -ItemType Directory -Force $out, "$out\cso", $dist, "$dist\engine", $release | Out-Null
$version = if (Test-Path "$root\version.txt") { (Get-Content "$root\version.txt" -Raw).Trim() } else { '1.1.0' }
$repo = if (Test-Path "$root\update-repo.txt") { (Get-Content "$root\update-repo.txt" -Raw).Trim() } else { '' }

# --- tools -------------------------------------------------------------------------------
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with C++ is needed.' }
$sdk = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory | Where-Object Name -match '^10\.' | Sort-Object Name -Descending | Select-Object -First 1
$fxc = Join-Path $sdk.FullName 'x64\fxc.exe'
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>nul && set" | ForEach-Object { if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] } }

# --- release key: the private half stays in the user profile, never in the project -----------------
$keyDir = Join-Path $env:USERPROFILE '.hypercast-release'
$key = Join-Path $keyDir 'update-key.bin'
$signer = Join-Path $out 'signer.exe'
if (-not (Test-Path $signer) -or (Get-Item "$root\tools\signer.cpp").LastWriteTime -gt (Get-Item $signer).LastWriteTime) {
    Push-Location $out
    cl /nologo /O2 /EHsc "$root\tools\signer.cpp" "/Fe$signer" | Out-Null
    Pop-Location
    if ($LASTEXITCODE) { throw 'signer failed' }
}
if (-not (Test-Path "$root\src\update_key.h")) {
    New-Item -ItemType Directory -Force $keyDir | Out-Null
    & $signer genkey $key "$root\src\update_key.h"
    if ($LASTEXITCODE) { throw 'could not make the release key' }
    "made a new release key: $key (keep it safe; updates are signed with it)"
}

# --- shaders --------------------------------------------------------------------------------
$shaders = @(
    @('nv12', 'nv12.hlsl', 'cs_5_0', ''), @('half', 'half.hlsl', 'cs_5_0', ''), @('motion', 'motion.hlsl', 'cs_5_0', ''),
    @('median', 'median.hlsl', 'cs_5_0', ''), @('stat', 'stat.hlsl', 'cs_5_0', ''), @('interp', 'interp.hlsl', 'cs_5_0', ''),
    @('resample', 'resample.hlsl', 'cs_5_0', ''), @('blur', 'blur.hlsl', 'cs_5_0', ''), @('vcam', 'vcam.hlsl', 'cs_5_0', ''),
    @('easu', 'fsr.hlsl', 'cs_5_0', 'EASU'), @('rcas', 'fsr.hlsl', 'cs_5_0', ''),
    @('stage_ps', 'stage.hlsl', 'ps_5_0', ''), @('full_vs', 'full.hlsl', 'vs_5_0', ''),
    @('touch_vs', 'touch.hlsl', 'vs_5_0', 'VERTEX'), @('touch_ps', 'touch.hlsl', 'ps_5_0', '')
)
Get-ChildItem "$root\shaders\gen" -Filter 'a4k_*.hlsl' | ForEach-Object { $shaders += , @($_.BaseName, "gen\$($_.Name)", 'cs_5_0', '') }

# Version details shown in the file's properties.
$vn = (($version.Split('.') + @('0', '0', '0'))[0..3]) -join ','
function VersionInfo($desc, $file) {
    @('1 VERSIONINFO', "FILEVERSION $vn", "PRODUCTVERSION $vn", 'FILEOS 0x40004', 'FILETYPE 0x1', 'BEGIN', ' BLOCK "StringFileInfo"', ' BEGIN', '  BLOCK "040904b0"', '  BEGIN',
      "   VALUE `"CompanyName`", `"Hypercast`"", "   VALUE `"FileDescription`", `"$desc`"", "   VALUE `"FileVersion`", `"$version`"", "   VALUE `"InternalName`", `"$file`"",
      "   VALUE `"OriginalFilename`", `"$file`"", "   VALUE `"ProductName`", `"Hypercast`"", "   VALUE `"ProductVersion`", `"$version`"", "   VALUE `"LegalCopyright`", `"Open source, see the licenses folder`"",
      '  END', ' END', ' BLOCK "VarFileInfo"', ' BEGIN', '  VALUE "Translation", 0x409, 1200', ' END', 'END')
}

# The panel with its languages built in: English first, every other language falls back to it.
$panel = [IO.File]::ReadAllText("$root\ui\index.html")
$langs = @('en') + (Get-ChildItem "$root\ui\lang\*.js" | Where-Object BaseName -ne 'en' | Sort-Object BaseName | ForEach-Object BaseName)
$panel = $panel.Replace('/*LANGS*/', (($langs | ForEach-Object { [IO.File]::ReadAllText("$root\ui\lang\$_.js") }) -join "`n"))
[IO.File]::WriteAllText("$out\panel.html", $panel, (New-Object Text.UTF8Encoding $false))
$rc = @('#include <windows.h>', '1 RT_MANIFEST "app.manifest"', 'APPICON ICON "app.ico"', 'PANEL RCDATA "panel.html"') + (VersionInfo 'Hypercast' 'Hypercast.exe')
$failed = 0
foreach ($s in $shaders) {
    $name, $file, $profile, $define = $s
    $cso = "$out\cso\$name.cso"
    $src = "$root\shaders\$file"
    if (-not (Test-Path $cso) -or (Get-Item $src).LastWriteTime -gt (Get-Item $cso).LastWriteTime -or ($file -eq 'fsr.hlsl')) {
        $fa = @('/nologo', '/O3', '/T', $profile, '/E', 'main', '/Fo', $cso, $src)
        if ($define) { $fa += @('/D', "$define=1") }
        $ErrorActionPreference = 'Continue'      # the shader compiler prints warnings on the error stream
        $msg = & $fxc @fa 2>&1 | ForEach-Object { "$_" } | Where-Object { $_ -match 'error|warning X(?!3571|3557|3550|3556|4000|3203)' }
        $code = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($code) { Write-Host "shader $name failed:" -ForegroundColor Red; $msg | ForEach-Object { "  $_" }; $failed++; continue }
        $msg | ForEach-Object { "  $name : $_" }
    }
    $rc += "$($name.ToUpper()) RCDATA `"cso/$name.cso`""
}
if ($failed) { throw "$failed shader(s) failed" }
Copy-Item "$root\src\app.manifest", "$root\src\app.ico" $out -Force
Set-Content "$out\resources.rc" ($rc -join "`r`n") -Encoding ascii
Push-Location $out
rc /nologo /fo resources.res resources.rc
if ($LASTEXITCODE) { Pop-Location; throw 'resources failed' }

# --- program ----------------------------------------------------------------------------------
$defines = @("/DAPP_VERSION=\`"$version\`"", "/DUPDATE_REPO=\`"$repo\`"")
$flags = @('/nologo', '/std:c++20', '/EHsc', '/utf-8', '/W3', '/MP', '/D_CRT_SECURE_NO_WARNINGS', "/I$root\third_party\webview2") + $defines
$flags += if ($Debug) { @('/Od', '/Zi', '/MTd') } else { @('/O2', '/Oi', '/GL', '/MT', '/DNDEBUG') }
$libs = 'd3d11.lib dxgi.lib d2d1.lib dwrite.lib mfplat.lib mfuuid.lib mf.lib mfreadwrite.lib wmcodecdspuuid.lib strmiids.lib ole32.lib oleaut32.lib shell32.lib shlwapi.lib ws2_32.lib setupapi.lib avrt.lib windowscodecs.lib user32.lib gdi32.lib advapi32.lib dwmapi.lib version.lib xinput.lib winhttp.lib crypt32.lib bcrypt.lib comctl32.lib hid.lib dbghelp.lib cfgmgr32.lib' -split ' '
$sources = Get-ChildItem "$root\src\*.cpp" | ForEach-Object FullName
if ($Compile) { cl @flags /c @sources; $code = $LASTEXITCODE; Pop-Location; if ($code) { throw 'compile failed' }; return }
cl @flags @sources resources.res "/Fe$dist\Hypercast.exe" /link /SUBSYSTEM:WINDOWS @libs "$root\third_party\webview2\WebView2LoaderStatic.lib" $(if ($Debug) { '/DEBUG' } else { '/LTCG' })
$code = $LASTEXITCODE
Pop-Location
if ($code) { throw 'build failed' }

# --- files next to the program -----------------------------------------------------------------
Get-Process adb -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$dist*" } | Stop-Process -Force
Start-Sleep -Milliseconds 300
Copy-Item "$root\third_party\scrcpy\adb.exe", "$root\third_party\scrcpy\AdbWinApi.dll", "$root\third_party\scrcpy\AdbWinUsbApi.dll", "$root\third_party\scrcpy\scrcpy-server" "$dist\engine" -Force
New-Item -ItemType Directory -Force "$dist\licenses" | Out-Null
Copy-Item "$root\third_party\scrcpy\LICENSE.txt" "$dist\licenses\scrcpy (Apache-2.0).txt" -Force
Copy-Item "$root\LICENSE" "$dist\licenses\Hypercast (MIT).txt" -Force
Copy-Item "$root\docs\README.txt" "$dist\README.txt" -Force          # the guide for people who get the app
Copy-Item "$root\third_party\anime4k\LICENSE" "$dist\licenses\Anime4K (MIT).txt" -Force
Copy-Item "$root\third_party\webview2\LICENSE.txt" "$dist\licenses\WebView2 SDK.txt" -Force
Get-Content "$root\third_party\fsr1\ffx_fsr1.h" -TotalCount 20 | Set-Content "$dist\licenses\AMD FSR 1 (MIT).txt"
"built $dist\Hypercast.exe  ({0:N1} MB, version $version{1})" -f ((Get-Item "$dist\Hypercast.exe").Length / 1MB), $(if ($repo) { ", updates from $repo" } else { ', no update source' })

# --- zip and installer ---------------------------------------------------------------------------
$zip = "$release\Hypercast-$version-win64.zip"
Get-Process adb -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$dist*" } | Stop-Process -Force
Compress-Archive -Path $dist -DestinationPath $zip -CompressionLevel Optimal -Force
Set-Content "$out\setup.rc" ((@('#include <windows.h>', '1 RT_MANIFEST "app.manifest"', 'APPICON ICON "app.ico"', "PAYLOAD RCDATA `"$($zip.Replace('\', '/'))`"") + (VersionInfo 'Hypercast Setup' 'Hypercast-Setup.exe')) -join "`r`n") -Encoding ascii
Push-Location $out
rc /nologo /fo setup.res setup.rc
if ($LASTEXITCODE) { Pop-Location; throw 'installer resources failed' }
cl /nologo /std:c++20 /EHsc /utf-8 /O2 /MT @defines "$root\src\setup\setup.cpp" setup.res "/Fe$release\Hypercast-Setup.exe" /link /SUBSYSTEM:WINDOWS | Out-Null
$code = $LASTEXITCODE
Pop-Location
if ($code) { throw 'installer failed' }
"built $zip and $release\Hypercast-Setup.exe ({0:N1} MB)" -f ((Get-Item "$release\Hypercast-Setup.exe").Length / 1MB)
