# KernoAI

**KernoAI** is an Arch Linux-based **Live / Immutable ISO** distribution for `x86_64` PC hardware that binds a local AI supervisor directly to the Linux kernel and boot sequence (`Level A` kernel integration).

## Architecture Overview

1. **Ring-0 Kernel Protection (`kernel/kerno_core/kerno_core.c`):**
   - Exposes `/dev/kerno` character device.
   - `kerno-daemon` registers its PID via `KERNO_IOC_REGISTER_PID` at startup and locks the kernel module in memory via `KERNO_IOC_LOCK_MODULE` (`try_module_get`), preventing `rmmod kerno_core`.
   - A `kprobe` hook on `do_send_sig_info` intercepts `SIGKILL`, `SIGTERM`, `SIGSTOP`, and `SIGTSTP` targeting the protected AI supervisor PID and neutralizes them in Ring 0 (even `root` cannot `kill -9` it).
2. **Userspace AI Supervisor & CLI (`userspace/kerno-daemon/`):**
   - `kerno-daemon`: Locks itself with `kerno_core`, launches `llama-server` on `127.0.0.1:11435` using the embedded `.gguf` model in `/usr/local/share/kernoai/models/`, and automatically restarts it if it exits.
   - `kerno`: CLI utility (`kerno status` reads `/dev/kerno` Ring-0 telemetry; `kerno ask "<prompt>"` queries the local AI model).
3. **Immutable ISO Profile (`archiso/kernoai-profile/`):**
   - `kerno-core.service`: Starts early during boot with `RefuseManualStop=yes` and `OOMScoreAdjust=-1000`.
   - Packages the root filesystem as read-only `SquashFS`.

## Embedding a Model

Before building the ISO, place a quantized `.gguf` model (for example `qwen2.5-1.5b-instruct-q4_k_m.gguf`) into:

```text
archiso/kernoai-profile/airootfs/usr/local/share/kernoai/models/
```

## Building the ISO (Windows + Docker)

With Docker Desktop running, execute from PowerShell:

```powershell
.\scripts\build-iso.ps1
```

The output ISO (`kernoai-*.iso`) will be generated in the `out/` directory.

## Verification & Testing

After booting the generated ISO in QEMU, VirtualBox, or on bare-metal hardware:

```bash
# Inspect Ring-0 protection status and blocked kill attempts
kerno status

# Attempt to stop or kill the AI supervisor (blocked by systemd and Ring 0)
sudo systemctl stop kerno-core.service
sudo kill -9 $(pgrep kerno-daemon)
sudo rmmod kerno_core

# Query the embedded local AI model
kerno ask "Hello, summarize the system status"
```
