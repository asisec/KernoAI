#!/usr/bin/env bash
set -euo pipefail

WORKSPACE="/workspace"
OUT_DIR="${WORKSPACE}/out"
WORK_DIR="/tmp/archiso-work"
PROFILE_SRC="${WORKSPACE}/archiso/kernoai-profile"
PROFILE_WORK="/tmp/kernoai-profile-build"
MODEL_DIR="${PROFILE_SRC}/airootfs/usr/local/share/kernoai/models"

if ! compgen -G "${MODEL_DIR}/*.gguf" > /dev/null; then
    if [[ "${KERNOAI_ALLOW_MISSING_MODEL:-0}" != "1" ]]; then
        echo "ERROR: No GGUF model found in ${MODEL_DIR}." >&2
        echo "Add a model file or set KERNOAI_ALLOW_MISSING_MODEL=1 for a developer ISO." >&2
        exit 1
    fi
    echo "WARNING: Building without a GGUF model; AI chat will not produce responses." >&2
else
    echo "[0/4] Verifying the pinned Qwen3 model..."
    (cd "${MODEL_DIR}" && sha256sum --check Qwen_Qwen3-1.7B-Q4_K_M.gguf.sha256)
fi

echo "[1/4] Building kerno_core kernel module..."
KVER=$(ls /usr/lib/modules | grep -E '^[0-9]+' | head -n 1)
echo "      Target kernel: ${KVER}"
make -C "${WORKSPACE}/kernel/kerno_core" KDIR="/usr/lib/modules/${KVER}/build"

echo "[2/4] Building kerno-daemon and kerno-cli..."
make -C "${WORKSPACE}/userspace/kerno-daemon"

echo "[3/4] Staging archiso profile (overlaying releng base)..."
rm -rf "${PROFILE_WORK}" "${WORK_DIR}"
cp -r /usr/share/archiso/configs/releng "${PROFILE_WORK}"
if [[ -f "${MODEL_DIR}/Qwen_Qwen3-1.7B-Q4_K_M.gguf" ]]; then
    tar -C "${PROFILE_SRC}" \
        --exclude='./airootfs/usr/local/share/kernoai/models/Qwen_Qwen3-1.7B-Q4_K_M.gguf' \
        --exclude='./airootfs/usr/local/share/kernoai/models/Qwen3-0.6B-Q8_0.gguf' \
        -cf - . | tar -C "${PROFILE_WORK}" -xf -
    MODEL_STAGE="${PROFILE_WORK}/airootfs/usr/local/share/kernoai/models/Qwen_Qwen3-1.7B-Q4_K_M.gguf"
    mkdir -p "$(dirname "${MODEL_STAGE}")"
    touch "${MODEL_STAGE}"
    mount --bind "${MODEL_DIR}/Qwen_Qwen3-1.7B-Q4_K_M.gguf" "${MODEL_STAGE}"
else
    cp -rf "${PROFILE_SRC}/." "${PROFILE_WORK}/"
fi

# Keep the final image limited to the selected compact model.
rm -f "${PROFILE_WORK}/airootfs/usr/local/share/kernoai/models/Qwen3-0.6B-Q8_0.gguf"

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

# Enable the KernoAI core service. SSH stays disabled in the live image.
WANTS_DIR="${PROFILE_WORK}/airootfs/etc/systemd/system/multi-user.target.wants"
mkdir -p "${WANTS_DIR}"
rm -f "${WANTS_DIR}/sshd.service"
rm -f "${WANTS_DIR}/pacman-init.service"
ln -sf /etc/systemd/system/kerno-core.service "${WANTS_DIR}/kerno-core.service"
rm -f "${PROFILE_WORK}/airootfs/etc/systemd/system/sysinit.target.wants/systemd-time-wait-sync.service"

echo "[4/4] Running mkarchiso..."
mkdir -p "${OUT_DIR}"
mkarchiso -v -w "${WORK_DIR}" -o "${OUT_DIR}" "${PROFILE_WORK}"

echo "Done! ISO generated in ${OUT_DIR}"
