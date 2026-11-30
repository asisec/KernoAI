# KernoAI

[![License: GPL v2](https://img.shields.io/badge/License-GPL_v2-blue.svg)](https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
[![Platform](https://img.shields.io/badge/Platform-Arch_Linux_x86__64-1793d1?logo=arch-linux&logoColor=white)](https://archlinux.org/)
[![Kernel](https://img.shields.io/badge/Kernel-Ring--0_LKM-orange.svg)](kernel/kerno_core/kerno_core.c)
[![Inference](https://img.shields.io/badge/Inference-llama.cpp_(GGUF)-green.svg)](userspace/kerno-daemon/kerno_daemon.c)

**KernoAI** is an Arch Linux-based **Live / Immutable ISO** distribution for `x86_64` PC hardware that binds a local AI supervisor directly to the Linux kernel and boot sequence (`Level A` kernel integration).

---

## Architecture Overview

```mermaid
flowchart LR
    CLI["kerno CLI"] -->|HTTP :11435| LLAMA["llama-server (.gguf)"]
    CLI -->|read telemetry| DEV["/dev/kerno (Kernel Status Bridge)"]
    CLI -->|read live metrics| PROC["/proc and /sys"]
    SYSTEMD["systemd"] -->|restarts on exit| DAEMON["kerno-daemon (Supervisor)"]
    DAEMON -->|manages| LLAMA
    DAEMON -->|ioctl: REGISTER_PID & LOCK_MODULE| DEV
    DEV --> KRN["kerno_core.ko (Ring-0)"]
```

1. **Kernel Status Bridge ([`kernel/kerno_core/kerno_core.c`](kernel/kerno_core/kerno_core.c)):**
   - Exposes `/dev/kerno` for supervisor registration and kernel bridge status.
   - `kerno-daemon` registers its PID and holds a module reference. A normal `rmmod` request fails while the reference is held.
   - `systemd` restarts the supervisor if it exits. This improves recovery; it does not make software impossible for a machine administrator to stop, modify, or remove.

2. **Userspace AI Supervisor & CLI ([`userspace/kerno-daemon/`](userspace/kerno-daemon/)):**
   - `kerno-daemon`: Locks itself with `kerno_core`, launches `llama-server` on `127.0.0.1:11435` using the embedded `.gguf` model in `/usr/local/share/kernoai/models/`, and automatically restarts it if it exits.
   - `kerno`: Interactive terminal assistant. Run `kerno` or `kerno chat` to keep a conversation in one session. Use `/system <question>` to attach a fresh snapshot of system metrics and kernel bridge status to a question.

3. **Immutable ISO Profile ([`archiso/kernoai-profile/`](archiso/kernoai-profile/)):**
   - `kerno-core.service`: Starts early during boot with `RefuseManualStop=yes` and `OOMScoreAdjust=-1000`.
   - Packages the root filesystem as read-only `SquashFS`.
- The Arch `pacman-init` keyring service is not started during boot to avoid a long GPG key-generation delay. Package management in the live session requires an administrator-managed keyring setup.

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

The project uses Qwen3-1.7B in Q4_K_M GGUF format. The official model card reports support for over 100 languages and dialects, and the base model is distributed under Apache 2.0. The quantized file is pinned to `bartowski/Qwen_Qwen3-1.7B-GGUF` revision `dcb19155b962dbb6389f4691a982043a8e651022` and is about 1.28 GB. This remains a compact CPU model, with stronger instruction following than the 0.6B trial. The build verifies the model's SHA-256 before packaging it.

The model file is stored in this directory and included in the ISO:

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

The build keeps downloaded Arch packages in `.cache/pacman` between runs. The live root filesystem uses fast Zstandard compression, which reduces packaging time at the cost of a somewhat larger ISO than maximum-compression xz.

---

To create a developer ISO without a model, explicitly pass `-AllowMissingModel` to the build script. Model requests will not receive responses in that image.

## Verification & Testing

After booting the generated ISO in QEMU, VirtualBox, or on bare-metal hardware:

```bash
# Inspect kernel bridge and live system status
kerno status

# Start a conversational session with the embedded local AI model
kerno
```

Inside the session, enter a message at the `kerno>` prompt. KernoAI answers in
plain text and explains Arch Linux commands. `/about` shows its role. Type `ls`
or `/ls` to see the real directory listing and `pwd` or `/pwd` to see the current
path. These shortcuts show local output directly. The model cannot run shell
commands or see the directory listing.

Ask for a system status or performance report in English or Turkish to get a
local summary of CPU use, I/O wait, RAM, load, and root filesystem space.
`/report en` and `/report tr` request the same report explicitly. The report
uses a short CPU sample and points out signs of pressure in the readings.
It works while the language model is loading.

Use `/status` to read raw metrics, `/system <question>` to ask the model about them,
`/clear` for a fresh conversation, or `exit` or `/exit` to return to the shell.
System snapshots apply to a single request. The live image uses an unprivileged
`kerno` console session and does not enable SSH.

The terminal displays each part of the response as the model produces it. The
local server loads the model once after boot and handles one generation at a
time. You can ask a quick question without clearing the conversation first.

> [!NOTE]
> Once `kerno-daemon` locks `kerno_core` via `KERNO_IOC_LOCK_MODULE`, the kernel module cannot be unloaded with `rmmod` until the system is rebooted.

---

## License

This project is licensed under the **GNU General Public License v2.0** — see the [LICENSE](LICENSE) file for details.
