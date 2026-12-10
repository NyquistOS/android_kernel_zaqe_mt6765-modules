#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 The NyquistOS Project
#
# Assembles the ZAQE P30 kernel in the layout of device/zaqe/p30-kernel:
#
#   Image.gz                     kernel image
#   dtb/mt6765.dtb               SoC device tree, in a DT table
#   dtbo.img                     board overlay, in a DT table
#   kernel.config                config of the device kernel build
#   modules/<partition>/*.ko     modules, split by partition
#   modules/<partition>/modules.load[.recovery]
#
# Do not run directly; run the dist target, e.g.
#   tools/bazel run --repo_env=KERNEL_MODULE_SIGNING_KEY=<key.pem> \
#       //kernel_device_modules-6.6/zaqe_p30:dist -- --dest_dir=<dir>
# (see BUILD.bazel for the module signing key).
#
# The module lists of this package decide which module goes to which
# partition and in which order it is loaded:
#   modules.vendor_ramdisk           vendor_ramdisk, loaded by first stage init
#   modules.vendor_ramdisk.recovery  vendor_ramdisk, loaded in recovery
#   modules.vendor_dlkm              vendor_dlkm, loaded by second stage init
#   modules.vendor_dlkm.noload       vendor_dlkm, loaded on demand
#   modules.system_dlkm              system_dlkm (GKI modules)
# GKI modules come from the kernel image build, as built and signed there.
# Every other module comes from the signed modules of the device kernel
# build and its modules_install, stripped of debug info and signed with the
# same key. A module without a signature is an error: the kernel would
# refuse to load it.

set -euo pipefail

die() {
  echo "dist: $*" >&2
  exit 1
}

declare -a base_files=() signed_files=()
mkdtimg= lists_dir= config= dtb= dtbo= dest_dir=

current=
while [[ $# -gt 0 ]]; do
  case "$1" in
    --base|--signed) current=$1 ;;
    --mkdtimg) mkdtimg=$2; shift; current= ;;
    --lists) lists_dir=$(dirname "$2"); shift; current= ;;
    --config) config=$2; shift; current= ;;
    --dtb) dtb=$2; shift; current= ;;
    --dtbo) dtbo=$2; shift; current= ;;
    --dest_dir) dest_dir=$2; shift; current= ;;
    --dest_dir=*) dest_dir=${1#--dest_dir=}; current= ;;
    --*) die "unknown option $1" ;;
    *)
      case "$current" in
        --base) base_files+=("$1") ;;
        --signed) signed_files+=("$1") ;;
        *) die "unexpected argument $1" ;;
      esac
      ;;
  esac
  shift
done

[[ -n "$dest_dir" ]] || die "usage: tools/bazel run //kernel_device_modules-6.6/zaqe_p30:dist -- --dest_dir=<dir>"
for v in mkdtimg lists_dir config dtb dtbo; do
  [[ -n "${!v}" ]] || die "missing --$v"
done

# Relative paths are relative to where `bazel run` was invoked.
if [[ "$dest_dir" != /* && -n "${BUILD_WORKING_DIRECTORY:-}" ]]; then
  dest_dir="$BUILD_WORKING_DIRECTORY/$dest_dir"
fi

# Index the build outputs by file name.
declare -A base_ko=() signed_ko=()
image=
add() { # map name file
  local -n map=$1
  local name
  name=$(basename "$2")
  if [[ -n "${map[$name]:-}" && "${map[$name]}" != "$2" ]]; then
    die "$name is built twice: ${map[$name]} and $2"
  fi
  map[$name]=$2
}
for f in "${base_files[@]}"; do
  case "$f" in
    *.ko) add base_ko "$f" ;;
    */Image.gz) image=$f ;;
  esac
done
for f in "${signed_files[@]}"; do
  case "$f" in
    *.ko) add signed_ko "$f" ;;
  esac
done
[[ -n "$image" ]] || die "no Image.gz in the kernel build"

read_list() {
  grep -v '^[[:space:]]*\(#\|$\)' "$lists_dir/$1" || true
}

# Kernel, config and device trees.
mkdir -p "$dest_dir/dtb"
install -m 0644 "$image" "$dest_dir/Image.gz"
install -m 0644 "$config" "$dest_dir/kernel.config"
rm -f "$dest_dir/dtb/"*.dtb "$dest_dir/dtbo.img"
"$mkdtimg" create "$dest_dir/dtb/$(basename "$dtb")" "$dtb" > /dev/null
"$mkdtimg" create "$dest_dir/dtbo.img" "$dtbo" > /dev/null
chmod 0644 "$dest_dir/dtb/$(basename "$dtb")" "$dest_dir/dtbo.img"

# Modules.
is_signed() { # module
  [[ "$(tail -c 28 "$1")" == "~Module signature appended~" ]]
}
copy_modules() { # partition list...
  local partition=$1 list name src
  shift
  local out="$dest_dir/modules/$partition"
  rm -rf "$out"
  mkdir -p "$out"
  for list in "$@"; do
    for name in $(read_list "$list"); do
      [[ -e "$out/$name" ]] && continue
      if [[ "$partition" == system_dlkm ]]; then
        src=${base_ko[$name]:-}
        [[ -n "$src" ]] || die "$name ($list) is not built by the kernel build"
      else
        src=${signed_ko[$name]:-}
        [[ -n "$src" ]] || die "$name ($list) is not built"
      fi
      is_signed "$src" || die "$name ($list) is not signed: $src"
      install -m 0644 "$src" "$out/$name"
    done
  done
}
copy_modules vendor_ramdisk modules.vendor_ramdisk modules.vendor_ramdisk.recovery
copy_modules vendor_dlkm modules.vendor_dlkm modules.vendor_dlkm.noload
copy_modules system_dlkm modules.system_dlkm

write_load() { # list file
  read_list "$1" > "$2"
  chmod 0644 "$2"
}
write_load modules.vendor_ramdisk "$dest_dir/modules/vendor_ramdisk/modules.load"
write_load modules.vendor_ramdisk.recovery "$dest_dir/modules/vendor_ramdisk/modules.load.recovery"
write_load modules.vendor_dlkm "$dest_dir/modules/vendor_dlkm/modules.load"
write_load modules.system_dlkm "$dest_dir/modules/system_dlkm/modules.load"

echo "dist: ZAQE P30 kernel written to $dest_dir"
