$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $PSScriptRoot
$ImageName = "kernoai-arch-builder:latest"

Write-Host "[KernoAI] Building Docker Arch builder image..." -ForegroundColor Cyan
docker build -t $ImageName -f "$RootDir\docker\Dockerfile.arch-builder" $RootDir
if ($LASTEXITCODE -ne 0) { throw "Docker build failed with exit code $LASTEXITCODE" }

Write-Host "[KernoAI] Running ISO build inside privileged Arch container..." -ForegroundColor Cyan
# Note: --privileged is required by mkarchiso for loop devices and chroot mounts
docker run --rm --privileged `
    -v "${RootDir}:/workspace" `
    $ImageName `
    /bin/bash /workspace/scripts/build-inside-arch.sh
if ($LASTEXITCODE -ne 0) { throw "ISO build failed with exit code $LASTEXITCODE" }

Write-Host "[KernoAI] Build finished. Check the 'out/' directory." -ForegroundColor Green
