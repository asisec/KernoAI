$RootDir = Split-Path -Parent $PSScriptRoot
$Iso = "$RootDir\out\kernoai-2026.11.27-x86_64.iso"
$Qemu = "C:\Program Files\qemu\qemu-system-x86_64.exe"

Write-Host "=====================================================" -ForegroundColor Cyan
Write-Host " KernoAI QEMU Launcher" -ForegroundColor Cyan
Write-Host "=====================================================" -ForegroundColor Cyan
Write-Host " ISO  : $Iso" -ForegroundColor Gray
Write-Host " SSH  : ssh root@localhost -p 2222  (password: kernoai)" -ForegroundColor Green
Write-Host " RAM  : 4096 MB  |  CPUs: 4" -ForegroundColor Gray
Write-Host "=====================================================" -ForegroundColor Cyan
Write-Host ""

# -net user,hostfwd forwards host:2222 -> guest:22 for SSH access
# -monitor telnet opens QEMU monitor on localhost:7777
# -serial file:kerno.log captures serial output to a file
& $Qemu `
    -m 4096 `
    -smp 4 `
    -cpu max `
    -boot d `
    -cdrom "$Iso" `
    -net nic `
    -net "user,hostfwd=tcp::2222-:22" `
    -serial "file:$RootDir\kerno-serial.log" `
    -monitor "telnet:127.0.0.1:7777,server,nowait"
