#!/usr/bin/env bash
# ==============================================================================
# Run compiled RISC-V java binary using QEMU User Emulator inside container
# Usage: ./docker/qemu-java.sh [java options / args]
# Example: ./docker/qemu-java.sh -version
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

export PATH="$HOME/.docker/bin:/Applications/Docker.app/Contents/Resources/bin:$PATH"
IMAGE_NAME="jdk8u-riscv-builder:latest"
DEBUG_LEVEL="${DEBUG_LEVEL:-fastdebug}"
CONF_NAME="linux-riscv64-normal-server-${DEBUG_LEVEL}"
case "${DEBUG_LEVEL}" in
  slowdebug) HOTSPOT_SUBDIR="debug" ;;
  fastdebug) HOTSPOT_SUBDIR="fastdebug" ;;
  release)   HOTSPOT_SUBDIR="product" ;;
  *)         HOTSPOT_SUBDIR="${DEBUG_LEVEL}" ;;
esac

if [ -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libjvm.so" ]; then
  if [ -d "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/riscv64/server" ]; then
    cp -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libjvm.so" \
          "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/riscv64/server/libjvm.so"
  fi
  if [ -d "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/riscv64/server" ]; then
    cp -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libjvm.so" \
          "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/riscv64/server/libjvm.so"
  fi
fi
if [ -f "${REPO_ROOT}/build/${CONF_NAME}/images/lib/jfr.jar" ] && [ -d "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib" ]; then
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/images/lib/jfr.jar" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/jfr.jar"
fi
if [ -d "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/jfr" ] && [ -d "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib" ]; then
  mkdir -p "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/jfr"
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/jfr/"*.jfc \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/jfr/"
fi

if [ -f "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/bin/java.bin" ]; then
  JAVA_PATH_IN_CONTAINER="/workspace/build/${CONF_NAME}/images/j2sdk-image/bin/java.bin"
elif [ -f "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/bin/java" ]; then
  JAVA_PATH_IN_CONTAINER="/workspace/build/${CONF_NAME}/images/j2sdk-image/bin/java"
else
  JAVA_PATH_IN_CONTAINER="/workspace/build/${CONF_NAME}/jdk/bin/java"
fi

QEMU_BIN="qemu-riscv64-static"
if [ -x "${REPO_ROOT}/docker/bin/qemu-riscv64-static" ]; then
  QEMU_BIN="/workspace/docker/bin/qemu-riscv64-static"
fi
QEMU_CPU_FLAGS="${QEMU_CPU:-rv64,zba=true,zbb=true,zbc=true,zbs=true,zicond=true,v=true,vlen=256,vext_spec=v1.0,zvbb=true,zvbc=true,zvkg=true,zvkned=true,zvknhb=true}"

echo "==> Running QEMU RISC-V Java..."
docker run --rm \
  -v "${REPO_ROOT}:/workspace" \
  "${IMAGE_NAME}" \
  bash -c "
    if [ ! -f \"${JAVA_PATH_IN_CONTAINER}\" ]; then
      echo 'Error: ${JAVA_PATH_IN_CONTAINER} not found. Please build JDK first!'
      exit 1
    fi
    trap 'cp /tmp/hs_err*.log /workspace/ 2>/dev/null || true' EXIT
    \"${QEMU_BIN}\" -cpu \"${QEMU_CPU_FLAGS}\" -E LD_LIBRARY_PATH=/usr/riscv64-linux-gnu/lib \"${JAVA_PATH_IN_CONTAINER}\" \"\$@\"
  " -- "$@"
