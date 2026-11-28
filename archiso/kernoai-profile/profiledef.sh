#!/usr/bin/env bash
# shellcheck disable=SC2034

iso_name="kernoai"
iso_label="KERNOAI_$(date --date="@${SOURCE_DATE_EPOCH:-$(date +%s)}" +%Y%m)"
iso_publisher="KernoAI Project"
iso_application="KernoAI Live/Immutable AI-Core Linux"
iso_version="$(date --date="@${SOURCE_DATE_EPOCH:-$(date +%s)}" +%Y.%m.%d)"
install_dir="arch"
buildmodes=('iso')
bootmodes=('bios.syslinux'
           'uefi.systemd-boot')
arch="x86_64"
pacman_conf="pacman.conf"
airootfs_image_type="squashfs"
airootfs_image_tool_options=('-comp' 'zstd' '-Xcompression-level' '1' '-b' '1M')
bootstrap_tarball_compression=('zstd' '-c' '-T0' '--auto-threads=logical' '--long' '-19')
file_permissions=(
  ["/etc/shadow"]="0:0:400"
  ["/root"]="0:0:750"
  ["/home/kerno"]="1000:1000:750"
  ["/home/kerno/.zshrc"]="1000:1000:644"
  ["/usr/local/bin/kerno-daemon"]="0:0:755"
  ["/usr/local/bin/kerno"]="0:0:755"
  ["/usr/local/bin/llama-server"]="0:0:755"
)
