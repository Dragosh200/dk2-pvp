# Creates the key that signs updates. Loaders already given to players accept only this key: losing it means they can
# no longer update, and anyone who has it can send them files. Keep a backup, never publish it.
param([Parameter(Mandatory)][string]$Key, [Parameter(Mandatory)][string]$Header)
$ErrorActionPreference = 'Stop'
if ((Test-Path $Key) -or (Test-Path $Header)) { throw "Key or header already exists, not overwritten." }
Add-Type -AssemblyName System.Core
$p = New-Object Security.Cryptography.CngKeyCreationParameters
$p.ExportPolicy = [Security.Cryptography.CngExportPolicies]::AllowPlaintextExport
$k = [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, [NullString]::Value, $p)   # no name: kept only in the file
New-Item -ItemType Directory -Force (Split-Path $Key) | Out-Null
[IO.File]::WriteAllBytes($Key, $k.Export([Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob))
$pub = $k.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob)
$hex = ($pub[8..71] | ForEach-Object { '0x{0:x2}' -f $_ }) -join ', '
[IO.File]::WriteAllText($Header, "#pragma once`n// Public half of the update key (ECDSA P-256, X then Y). Made by tools/new_key.ps1.`nstatic const unsigned char UPDATE_KEY[64] = {$hex};`n")
"Key created: $Key"
