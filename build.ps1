$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$py = '.venv\Scripts\python.exe'
$f = '-target x86_64-windows-gnu -O2 -std=c++17 -Wall -static -fno-sanitize=all -s'
# Everything is compiled at the same time. test_hook keeps its frame pointer because its inline asm moves rsp.
$tests = 'test_teams', 'test_mode', 'test_zones', 'test_place', 'test_patches', 'test_rooms', 'test_bot', 'test_hook'
$builds = @("-shared src/dk2pvp.cpp -o build/dk2pvp.dll",
    "src/loader.cpp src/loader.rc -Wl,--subsystem,windows -lgdi32 -lwinhttp -lbcrypt -lole32 -luuid -lshell32 -o build/loader.exe")
$builds += $tests | ForEach-Object { "$(if ($_ -eq 'test_hook') { '-fno-omit-frame-pointer ' })src/$_.cpp -o build/$_.exe" }
$running = foreach ($b in $builds) { $p = Start-Process $py "-m ziglang c++ $f $b" -NoNewWindow -PassThru; $null = $p.Handle; $p }   # Handle: PS 5.1 loses the exit code without it
$running | Wait-Process
if ($running | Where-Object { $_.ExitCode -ne 0 }) { Write-Output 'COMPILE FAILED'; exit 1 }
foreach ($t in $tests | Where-Object { $_ -ne 'test_zones' }) { & "build\$t.exe"; if ($LASTEXITCODE) { Write-Output "TEST FAILED: $t"; exit 1 } }
# The start areas on every map of the game, when it is installed here.
$game = if ($env:DK2_DIR) { $env:DK2_DIR } else { 'D:\SteamLibrary\steamapps\common\DoorKickers2' }
if (Test-Path "$game\data") {
    cmd /c "$py tools\deploy_maps.py > build\maps.txt && build\test_zones.exe < build\maps.txt"; if ($LASTEXITCODE) { Write-Output 'TEST FAILED: test_zones'; exit 1 }
}
Write-Output 'BUILD OK'
