# Makes a release: .\release.ps1 0.2.0            builds, tests, packs and signs into dist\release (nothing leaves this PC)
#                  .\release.ps1 0.2.0 -Publish   also puts it on GitHub, where the loaders find it
param([Parameter(Mandatory)][string]$Version, [switch]$Publish, [string]$Key = "$env:USERPROFILE\.dk2pvp\update.key")
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
if ($Version -notmatch '^\d{1,5}\.\d{1,5}\.\d{1,5}$') { throw 'The version must look like 0.2.0' }
if (-not (Test-Path $Key)) { throw "The signing key is missing: $Key" }
$old = [regex]::Match((Get-Content src\version.h -Raw), '"([\d.]+)"').Groups[1].Value
if ([version]$Version -lt [version]$old) { throw "Version $Version is older than $old" }
$base = [regex]::Match((Get-Content src\update_config.h -Raw), 'define UPDATE_BASE L"([^"]*)"').Groups[1].Value
if ($Publish -and $base -notmatch '^https://github\.com/([^/]+/[^/]+)/releases/$') { throw 'Set UPDATE_BASE in src\update_config.h first' }
$repo = $Matches[1]
if (Get-Process DoorKickers2 -ErrorAction SilentlyContinue) { throw 'Close the game first: it may be using the DLL' }
[IO.File]::WriteAllText("$PSScriptRoot\src\version.h", "#pragma once`n// Version of the whole package. Written by release.ps1.`n#define DK2PVP_VERSION `"$Version`"`n")
& .\build.ps1; if ($LASTEXITCODE) { throw 'Build failed' }
$pkg = 'dist\DK2-PvP'; $out = 'dist\release'; $names = 'loader.exe', 'dk2pvp.dll', 'dk2pvp.ini', 'README.txt'
Copy-Item build\loader.exe, build\dk2pvp.dll $pkg
$ini = Get-Content "$pkg\dk2pvp.ini"
if ($ini -notcontains 'pvp=1' -or $ini -notcontains 'solotest=0' -or $ini -notcontains 'diag=0') { throw 'The packaged ini must have pvp=1, solotest=0, diag=0' }
New-Item -ItemType Directory -Force $out | Out-Null
foreach ($n in $names) { Copy-Item "$pkg\$n" $out }
& tools\sign_update.ps1 -Dir $out -Version $Version -Key $Key
# Only these files go in: logs next to them stay out.
$tmp = Join-Path $out 'DK2-PvP'; if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
New-Item -ItemType Directory $tmp | Out-Null; foreach ($n in $names) { Copy-Item "$pkg\$n" $tmp }
Compress-Archive -Path $tmp -DestinationPath "$out\DK2-PvP.zip" -Force; Remove-Item -Recurse -Force $tmp
Copy-Item "$out\DK2-PvP.zip" dist\DK2-PvP.zip
# The single-file download: the same program, which installs the mod when dk2pvp.dll is not next to it.
Copy-Item "$out\loader.exe" "$out\DK2-PvP-Setup.exe"
if (-not $Publish) { "RELEASE $Version READY in $out (not published)"; return }
gh release create "v$Version" --repo $repo --title "v$Version" --notes "DK2 PvP v$Version" "$out\update.txt" "$out\DK2-PvP-Setup.exe" "$out\DK2-PvP.zip" "$out\loader.exe" "$out\dk2pvp.dll" "$out\dk2pvp.ini" "$out\README.txt"
if ($LASTEXITCODE) { throw 'Publishing failed' }
"PUBLISHED v$Version. Download link: ${base}latest/download/DK2-PvP-Setup.exe"
