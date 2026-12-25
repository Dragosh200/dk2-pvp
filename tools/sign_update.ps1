# Writes <Dir>\update.txt: version, SHA-256 of every file in -Files, and a signature over them (see src/update.h).
param([Parameter(Mandatory)][string]$Dir, [Parameter(Mandatory)][string]$Version, [Parameter(Mandatory)][string]$Key,
      [string[]]$Files = @('dk2pvp.dll', 'README.txt', 'dk2pvp.ini', 'loader.exe'))
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Core
$body = "version=$Version`n"
foreach ($f in $Files) { $body += "file=$((Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $Dir $f)).Hash.ToLower()) $f`n" }
$k = [Security.Cryptography.CngKey]::Import([IO.File]::ReadAllBytes($Key), [Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob)
$e = New-Object Security.Cryptography.ECDsaCng $k; $e.HashAlgorithm = [Security.Cryptography.CngAlgorithm]::Sha256
$sig = ($e.SignData([Text.Encoding]::ASCII.GetBytes($body)) | ForEach-Object { '{0:x2}' -f $_ }) -join ''
[IO.File]::WriteAllText((Join-Path $Dir 'update.txt'), "sig=$sig`n$body")
