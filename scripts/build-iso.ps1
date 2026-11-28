param(
    [switch]$AllowMissingModel
)

$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $PSScriptRoot
$ImageName = "kernoai-arch-builder:latest"
$PacmanCache = Join-Path $RootDir ".cache\pacman"
$IsoDate = Get-Date -Format "yyyy.MM.dd"
$OutputIso = Join-Path $RootDir "out\kernoai-$IsoDate-x86_64.iso"
$ModelDirectory = Join-Path $RootDir "archiso\kernoai-profile\airootfs\usr\local\share\kernoai\models"
$ModelFiles = @(Get-ChildItem -LiteralPath $ModelDirectory -Filter "*.gguf" -File -ErrorAction SilentlyContinue)
$ModelFile = Join-Path $ModelDirectory "Qwen_Qwen3-1.7B-Q4_K_M.gguf"
$ModelChecksumFile = "$ModelFile.sha256"

if ($ModelFiles.Count -eq 0 -and -not $AllowMissingModel) {
    throw "No GGUF model found in '$ModelDirectory'. Add a model file or use -AllowMissingModel for a developer ISO."
}
if ($ModelFiles.Count -eq 0) {
    Write-Warning "Building a developer ISO without a model; chat requests will not receive model responses."
} elseif (-not (Test-Path -LiteralPath $ModelChecksumFile)) {
    throw "The pinned model checksum file is missing: '$ModelChecksumFile'."
} elseif ((Get-FileHash -Algorithm SHA256 -LiteralPath $ModelFile).Hash.ToLowerInvariant() -ne
          ((Get-Content -LiteralPath $ModelChecksumFile).Split(' ')[0])) {
    throw "The model checksum does not match the pinned Qwen3 model file."
}

if (Test-Path -LiteralPath $OutputIso) {
    $HoldingQemu = Get-CimInstance Win32_Process -Filter "Name = 'qemu-system-x86_64.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -and $_.CommandLine.Contains($OutputIso) }
    if ($HoldingQemu) {
        throw "QEMU is using '$OutputIso'. Close that VM before rebuilding this ISO."
    }
}

Write-Host "[KernoAI] Building Docker Arch builder image..." -ForegroundColor Cyan
docker build -t $ImageName -f "$RootDir\docker\Dockerfile.arch-builder" $RootDir
if ($LASTEXITCODE -ne 0) { throw "Docker build failed with exit code $LASTEXITCODE" }

Write-Host "[KernoAI] Running ISO build inside privileged Arch container..." -ForegroundColor Cyan
# Note: --privileged is required by mkarchiso for loop devices and chroot mounts
New-Item -ItemType Directory -Force -Path $PacmanCache | Out-Null
$RunArgs = @(
    "run", "--rm", "--privileged",
    "-v", "${RootDir}:/workspace",
    "-v", "${PacmanCache}:/var/cache/pacman/pkg"
)
if ($AllowMissingModel) {
    $RunArgs += @("-e", "KERNOAI_ALLOW_MISSING_MODEL=1")
}
$RunArgs += @($ImageName, "/bin/bash", "/workspace/scripts/build-inside-arch.sh")
docker @RunArgs
if ($LASTEXITCODE -ne 0) { throw "ISO build failed with exit code $LASTEXITCODE" }

Write-Host "[KernoAI] Build finished. Check the 'out/' directory." -ForegroundColor Green
