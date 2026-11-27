# KernoAI

[![License: GPL v2](https://img.shields.io/badge/License-GPL_v2-blue.svg)](https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
[![Platform](https://img.shields.io/badge/Platform-Arch_Linux_x86__64-1793d1?logo=arch-linux&logoColor=white)](https://archlinux.org/)
[![Kernel](https://img.shields.io/badge/Kernel-Ring--0_LKM_(kprobes)-orange.svg)](kernel/kerno_core/kerno_core.c)
[![Inference](https://img.shields.io/badge/Inference-llama.cpp_(GGUF)-green.svg)](userspace/kerno-daemon/kerno_daemon.c)

**KernoAI** is an Arch Linux-based **Live / Immutable ISO** distribution for `x86_64` PC hardware that binds a local AI supervisor directly to the Linux kernel and boot sequence (`Level A` kernel integration).

---

## Architecture Overview

```mermaid
flowchart LR
    CLI["kerno CLI"] -->|HTTP :11435| LLAMA["llama-server (.gguf)"]
    CLI -->|read| DEV["/dev/kerno (Ring-0 Bridge)"]
    DAEMON["kerno-daemon (Supervisor)"] -->|manages| LLAMA
    DAEMON -->|ioctl: REGISTER_PID & LOCK_MODULE| DEV
    DEV -->|kprobe: do_send_sig_info| KRN["kerno_core.ko (Ring-0)"]
    KRN -.->|blocks SIGKILL / SIGTERM / SIGSTOP / SIGTSTP| DAEMON
```

1. **Ring-0 Kernel Protection ([`kernel/kerno_core/kerno_core.c`](kernel/kerno_core/kerno_core.c)):**
   - Exposes the `/dev/kerno` character device.
   - `kerno-daemon` registers its PID via `KERNO_IOC_REGISTER_PID` at startup and locks the kernel module in memory via `KERNO_IOC_LOCK_MODULE` (`try_module_get`), preventing `rmmod kerno_core`.
   - A `kprobe` hook on `do_send_sig_info` intercepts `SIGKILL`, `SIGTERM`, `SIGSTOP`, and `SIGTSTP` targeting the protected AI supervisor PID and neutralizes them in Ring 0 (even `root` cannot `kill -9` it).

2. **Userspace AI Supervisor & CLI ([`userspace/kerno-daemon/`](userspace/kerno-daemon/)):**
   - `kerno-daemon`: Locks itself with `kerno_core`, launches `llama-server` on `127.0.0.1:11435` using the embedded `.gguf` model in `/usr/local/share/kernoai/models/`, and automatically restarts it if it exits.
   - `kerno`: CLI utility (`kerno status` reads `/dev/kerno` Ring-0 telemetry; `kerno ask "<prompt>"` queries the local AI model).

3. **Immutable ISO Profile ([`archiso/kernoai-profile/`](archiso/kernoai-profile/)):**
   - `kerno-core.service`: Starts early during boot with `RefuseManualStop=yes` and `OOMScoreAdjust=-1000`.
   - Packages the root filesystem as read-only `SquashFS`.

---

## Repository Structure

| Path | Description |
| --- | --- |
| [`kernel/kerno_core/`](kernel/kerno_core/) | Ring-0 Linux Kernel Module (`kerno_core.ko`) and IOCTL header |
| [`userspace/kerno-daemon/`](userspace/kerno-daemon/) | `kerno-daemon` supervisor and `kerno` CLI (`C`) |
| [`archiso/kernoai-profile/`](archiso/kernoai-profile/) | `archiso` profile, systemd service, and package list |
| [`docker/`](docker/) | Arch Linux builder container (`Dockerfile.arch-builder`) |
| [`scripts/`](scripts/) | Windows & Arch Linux ISO build scripts |

---

## Prerequisites & Embedding a Model

- **Host OS:** Windows with [Docker Desktop](https://www.docker.com/products/docker-desktop/) running (for the default build script).
- **Target Hardware:** `x86_64` PC or VM (QEMU / VirtualBox / bare-metal).

Before building the ISO, place a quantized `.gguf` model (for example `qwen2.5-1.5b-instruct-q4_k_m.gguf`) into:

```text
archiso/kernoai-profile/airootfs/usr/local/share/kernoai/models/
```

---

## Building the ISO (Windows + Docker)

With Docker Desktop running, execute from PowerShell:

```powershell
.\scripts\build-iso.ps1
```

The output ISO (`kernoai-*.iso`) will be generated in the `out/` directory.

---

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

> [!NOTE]
> Once `kerno-daemon` locks `kerno_core` via `KERNO_IOC_LOCK_MODULE`, the kernel module cannot be unloaded with `rmmod` until the system is rebooted.

---

## License

This project is licensed under the **GNU General Public License v2.0** — see the [LICENSE](LICENSE) file for details.
