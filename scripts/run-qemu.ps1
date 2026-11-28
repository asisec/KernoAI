$RootDir = Split-Path -Parent $PSScriptRoot
$Iso = Get-ChildItem -LiteralPath (Join-Path $RootDir "out") -Filter "kernoai-*.iso" -File -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 1 -ExpandProperty FullName
$Qemu = "C:\Program Files\qemu\qemu-system-x86_64.exe"

if (-not $Iso) {
    throw "No KernoAI ISO found. Build an ISO first."
}

Write-Host "=====================================================" -ForegroundColor Cyan
Write-Host " KernoAI QEMU Launcher" -ForegroundColor Cyan
Write-Host "=====================================================" -ForegroundColor Cyan
Write-Host " ISO  : $Iso" -ForegroundColor Gray
Write-Host " Console: use the QEMU window for the live session" -ForegroundColor Green
Write-Host " RAM  : 4096 MB  |  CPUs: 4" -ForegroundColor Gray
Write-Host "=====================================================" -ForegroundColor Cyan
Write-Host ""

# The live image keeps SSH disabled by default.
# -monitor telnet opens QEMU monitor on localhost:7777
# -serial file:kerno.log captures serial output to a file
& $Qemu `
    -m 4096 `
    -smp 4 `
    -cpu max `
    -boot d `
    -cdrom "$Iso" `
    -net nic `
    -net "user" `
    -serial "file:$RootDir\kerno-serial.log" `
    -monitor "telnet:127.0.0.1:7777,server,nowait"
