#!/usr/bin/env bash
# Reproducible KorraOS Buildroot build driver
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BR_VERSION="${BR_VERSION:-2025.02.20}"
BUILD_BASE="${KORRA_BUILD_DIR:-${XDG_CACHE_HOME:-${HOME}/.cache}/korraos-build}"
BR_SRC="${BUILD_BASE}/buildroot-${BR_VERSION}"
BR_OUT="${BUILD_BASE}/output"
BR_DL="${BUILD_BASE}/dl"

mkdir -p "${BUILD_BASE}" "${BR_OUT}" "${BR_DL}"

if [ ! -d "${BR_SRC}" ]; then
    echo "[build] Downloading Buildroot ${BR_VERSION}..."
    curl -fSL -C - -o "${BUILD_BASE}/buildroot-${BR_VERSION}.tar.xz" \
        "https://buildroot.org/downloads/buildroot-${BR_VERSION}.tar.xz"
    tar -xf "${BUILD_BASE}/buildroot-${BR_VERSION}.tar.xz" -C "${BUILD_BASE}"
fi

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
export BR2_EXTERNAL="${REPO_ROOT}/buildroot-external"
export BR2_DL_DIR="${BR_DL}"

echo "[build] Configuring korraos_defconfig into ${BR_OUT}..."
make -C "${BR_SRC}" O="${BR_OUT}" korraos_defconfig

if [ "${1:-all}" = "configure-only" ]; then
    echo "[build] Configure complete."
    exit 0
fi

echo "[build] Building KorraOS ($(nproc) jobs)..."
# Pass -std=gnu11 via HOSTCFLAGS (not HOSTCC, which breaks CMake) for GCC 15+ hosts building Linux 3.10 headers
make -C "${BR_SRC}" O="${BR_OUT}" HOSTCFLAGS="-O2 -std=gnu11" -j"$(nproc)"

echo "[build] Build complete! Artifacts:"
ls -lh "${BR_OUT}/images/"
sha256sum "${BR_OUT}/images/rootfs.tar.gz"
