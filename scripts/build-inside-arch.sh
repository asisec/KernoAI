#!/usr/bin/env bash
set -euo pipefail

WORKSPACE="/workspace"
OUT_DIR="${WORKSPACE}/out"
WORK_DIR="/tmp/archiso-work"
PROFILE_SRC="${WORKSPACE}/archiso/kernoai-profile"
PROFILE_WORK="/tmp/kernoai-profile-build"

echo "[1/4] Building kerno_core kernel module..."
KVER=$(ls /usr/lib/modules | grep -E '^[0-9]+' | head -n 1)
echo "      Target kernel: ${KVER}"
make -C "${WORKSPACE}/kernel/kerno_core" KDIR="/usr/lib/modules/${KVER}/build"

echo "[2/4] Building kerno-daemon and kerno-cli..."
make -C "${WORKSPACE}/userspace/kerno-daemon"

echo "[3/4] Staging archiso profile (overlaying releng base)..."
rm -rf "${PROFILE_WORK}" "${WORK_DIR}"
cp -r /usr/share/archiso/configs/releng "${PROFILE_WORK}"
cp -rf "${PROFILE_SRC}/." "${PROFILE_WORK}/"

# Inject compiled kernel module into airootfs
MOD_DEST="${PROFILE_WORK}/airootfs/usr/lib/modules/${KVER}/extra"
mkdir -p "${MOD_DEST}"
cp "${WORKSPACE}/kernel/kerno_core/kerno_core.ko" "${MOD_DEST}/"

# Inject compiled userspace binaries and llama-server into airootfs
BIN_DEST="${PROFILE_WORK}/airootfs/usr/local/bin"
mkdir -p "${BIN_DEST}"
cp "${WORKSPACE}/userspace/kerno-daemon/kerno-daemon" "${BIN_DEST}/"
cp "${WORKSPACE}/userspace/kerno-daemon/kerno" "${BIN_DEST}/"
cp "/opt/llama.cpp/build/bin/llama-server" "${BIN_DEST}/"
chmod 755 "${BIN_DEST}/kerno-daemon" "${BIN_DEST}/kerno" "${BIN_DEST}/llama-server"

# Enable sshd and kerno-ssh-setup services
WANTS_DIR="${PROFILE_WORK}/airootfs/etc/systemd/system/multi-user.target.wants"
mkdir -p "${WANTS_DIR}"
ln -sf /etc/systemd/system/kerno-core.service "${WANTS_DIR}/kerno-core.service"
ln -sf /etc/systemd/system/kerno-ssh-setup.service "${WANTS_DIR}/kerno-ssh-setup.service"
ln -sf /usr/lib/systemd/system/sshd.service "${WANTS_DIR}/sshd.service"

echo "[4/4] Running mkarchiso..."
mkdir -p "${OUT_DIR}"
mkarchiso -v -w "${WORK_DIR}" -o "${OUT_DIR}" "${PROFILE_WORK}"

echo "Done! ISO generated in ${OUT_DIR}"
