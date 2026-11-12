#!/usr/bin/env bash
# ==============================================================================
# Run OpenJDK 8u jtreg tests against the RISC-V j2sdk-image inside Docker
# Usage: ./docker/run-jtreg.sh [test-path-or-group] [extra-jtreg-args...]
# Example: ./docker/run-jtreg.sh hotspot/test/sanity
#          ./docker/run-jtreg.sh hotspot/test/compiler/arraycopy
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

export PATH="$HOME/.docker/bin:/Applications/Docker.app/Contents/Resources/bin:/usr/local/bin:$PATH"
IMAGE_NAME="jdk8u-riscv-builder:latest"
DEBUG_LEVEL="${DEBUG_LEVEL:-fastdebug}"
CONF_NAME="linux-riscv64-normal-server-${DEBUG_LEVEL}"
case "${DEBUG_LEVEL}" in
  slowdebug) HOTSPOT_SUBDIR="debug" ;;
  fastdebug) HOTSPOT_SUBDIR="fastdebug" ;;
  release)   HOTSPOT_SUBDIR="product" ;;
  *)         HOTSPOT_SUBDIR="${DEBUG_LEVEL}" ;;
esac

# Sync latest libjvm.so, libsaproc.so, sa-jdi.jar, tools.jar and libjava.so into j2sdk-image and j2re-image
if [ -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libjvm.so" ]; then
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libjvm.so" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/riscv64/server/libjvm.so"
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libjvm.so" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2re-image/lib/riscv64/server/libjvm.so"
fi
if [ -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libsaproc.so" ]; then
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libsaproc.so" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/riscv64/libsaproc.so"
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/${HOTSPOT_SUBDIR}/libsaproc.so" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2re-image/lib/riscv64/libsaproc.so"
fi
if [ -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/generated/sa-jdi.jar" ]; then
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/hotspot/linux_riscv64_compiler2/generated/sa-jdi.jar" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/lib/sa-jdi.jar"
fi
if [ -f "${REPO_ROOT}/build/${CONF_NAME}/images/lib/tools.jar" ]; then
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/images/lib/tools.jar" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/lib/tools.jar"
fi
if [ -f "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/riscv64/libjava.so" ]; then
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/riscv64/libjava.so" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/riscv64/libjava.so"
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/riscv64/libjava.so" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2re-image/lib/riscv64/libjava.so"
fi
if [ -f "${REPO_ROOT}/build/${CONF_NAME}/images/lib/jfr.jar" ]; then
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/images/lib/jfr.jar" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/jfr.jar"
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/images/lib/jfr.jar" \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2re-image/lib/jfr.jar"
fi
if [ -d "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/jfr" ]; then
  mkdir -p "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/jfr" \
           "${REPO_ROOT}/build/${CONF_NAME}/images/j2re-image/lib/jfr"
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/jfr/"*.jfc \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/lib/jfr/"
  cp -f "${REPO_ROOT}/build/${CONF_NAME}/jdk/lib/jfr/"*.jfc \
        "${REPO_ROOT}/build/${CONF_NAME}/images/j2re-image/lib/jfr/"
fi

# Ensure clean QEMU guest sysroot with only /lib symlink (no /bin shadow)
mkdir -p "${REPO_ROOT}/build/riscv64-sysroot"
ln -sfn /usr/riscv64-linux-gnu/lib "${REPO_ROOT}/build/riscv64-sysroot/lib"

# Ensure j2sdk-image/bin/* and jre/bin/* ELF binaries are wrapped with qemu-riscv64-static -cpu rv64
for dir in "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/bin" \
           "${REPO_ROOT}/build/${CONF_NAME}/images/j2sdk-image/jre/bin" \
           "${REPO_ROOT}/build/${CONF_NAME}/images/j2re-image/bin"; do
  [ -d "$dir" ] || continue
  for f in "$dir"/*; do
    [ -f "$f" ] || continue
    case "$f" in
      *.bin|*.cgi|java-rmi.cgi) continue ;;
    esac
    if [ ! -f "${f}.bin" ]; then
      mv "$f" "${f}.bin"
    fi
    cp -f "${REPO_ROOT}/docker/bin/qemu-riscv64-wrapper" "$f"
    chmod +x "$f"
  done
done

echo "==> Running jtreg inside container (CONF=${CONF_NAME})..."
docker run --rm --init \
  -v "${REPO_ROOT}:/workspace" \
  -w /workspace \
  "${IMAGE_NAME}" \
  bash -c '
    set -euo pipefail
    ln -sf /usr/bin/riscv64-linux-gnu-gcc /usr/bin/gcc
    ln -sf /usr/bin/riscv64-linux-gnu-g++ /usr/bin/g++
    export JT_JAVA="/usr/lib/jvm/java-8-openjdk-arm64/bin/java"
    COMPILE_JDK="/usr/lib/jvm/java-8-openjdk-arm64"
    TEST_JDK="/workspace/build/'"${CONF_NAME}"'/images/j2sdk-image"
    JTREG_BIN="/workspace/docker/jtreg/jtreg/bin/jtreg"
    SUITE_SUFFIX=""
    EXCLUDE_OPT=""
    for arg in "$@"; do
      case "$arg" in
        jdk/test*|*/jdk/test*)
          SUITE_SUFFIX="-jdk"
          EXCLUDE_OPT="-exclude:/workspace/jdk/test/ProblemList.txt"
          break
          ;;
        langtools/test*|*/langtools/test*) SUITE_SUFFIX="-langtools" ; break ;;
      esac
    done
    WORK_DIR="/tmp/jtreg-work${SUITE_SUFFIX}"
    HOST_WORK_DIR="/workspace/build/jtreg-work${SUITE_SUFFIX}"
    REPORT_DIR="/workspace/build/jtreg-report${SUITE_SUFFIX}"
    mkdir -p "${WORK_DIR}" "${HOST_WORK_DIR}" "${REPORT_DIR}"
    set +e
    "${JTREG_BIN}" \
      -w:"${WORK_DIR}" \
      -r:"${REPORT_DIR}" \
      -compilejdk:"${COMPILE_JDK}" \
      -testjdk:"${TEST_JDK}" \
      -timeoutFactor:6 \
      -conc:6 \
      -agentvm \
      -retain:fail,error \
      -v:summary,fail,error \
      -ignore:quiet \
      ${EXCLUDE_OPT} \
      -vmoption:-Xmx512m \
      -vmoption:-XX:ErrorFile=/workspace/build/hs_err_pid%p.log \
      "$@"
    JTREG_EXIT=$?
    cp -rf "${WORK_DIR}"/* "${HOST_WORK_DIR}"/ 2>/dev/null || true
    exit ${JTREG_EXIT}
  ' -- "$@"
