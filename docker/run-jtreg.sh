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

export PATH="$HOME/.docker/bin:/usr/local/bin:$PATH"
IMAGE_NAME="jdk8u-riscv-builder:latest"

# Sync latest libjvm.so into j2sdk-image and j2re-image
if [ -f "${REPO_ROOT}/build/linux-riscv64-normal-server-slowdebug/hotspot/linux_riscv64_compiler2/debug/libjvm.so" ]; then
  cp -f "${REPO_ROOT}/build/linux-riscv64-normal-server-slowdebug/hotspot/linux_riscv64_compiler2/debug/libjvm.so" \
        "${REPO_ROOT}/build/linux-riscv64-normal-server-slowdebug/images/j2sdk-image/jre/lib/riscv64/server/libjvm.so"
  cp -f "${REPO_ROOT}/build/linux-riscv64-normal-server-slowdebug/hotspot/linux_riscv64_compiler2/debug/libjvm.so" \
        "${REPO_ROOT}/build/linux-riscv64-normal-server-slowdebug/images/j2re-image/lib/riscv64/server/libjvm.so"
fi

# Ensure j2sdk-image/bin/* and jre/bin/* ELF binaries are wrapped with qemu-riscv64-static -cpu rv64
for dir in "${REPO_ROOT}/build/linux-riscv64-normal-server-slowdebug/images/j2sdk-image/bin" \
           "${REPO_ROOT}/build/linux-riscv64-normal-server-slowdebug/images/j2sdk-image/jre/bin"; do
  for f in "$dir"/*; do
    [ -f "$f" ] || continue
    case "$f" in
      *.bin|*.cgi) continue ;;
    esac
    if [ ! -f "${f}.bin" ]; then
      mv "$f" "${f}.bin"
    fi
    cat << 'EOF' > "$f"
#!/bin/sh
PRELOAD_ARG=""
if [ -n "$LD_PRELOAD" ]; then
  PRELOAD_ARG="-E LD_PRELOAD=$LD_PRELOAD"
  unset LD_PRELOAD
fi
GUEST_LD_LIBRARY_PATH="/usr/riscv64-linux-gnu/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
unset LD_LIBRARY_PATH
exec /workspace/docker/bin/qemu-riscv64-static -cpu rv64 -E LD_LIBRARY_PATH="$GUEST_LD_LIBRARY_PATH" $PRELOAD_ARG "$(dirname "$0")/$(basename "$0").bin" "$@"
EOF
    chmod +x "$f"
  done
done

echo "==> Running jtreg inside container..."
docker run --rm \
  -v "${REPO_ROOT}:/workspace" \
  -w /workspace \
  "${IMAGE_NAME}" \
  bash -c '
    set -euo pipefail
    export JT_JAVA="/usr/lib/jvm/java-8-openjdk-arm64/bin/java"
    COMPILE_JDK="/usr/lib/jvm/java-8-openjdk-arm64"
    TEST_JDK="/workspace/build/linux-riscv64-normal-server-slowdebug/images/j2sdk-image"
    JTREG_BIN="/workspace/docker/jtreg/jtreg/bin/jtreg"
    WORK_DIR="/workspace/build/jtreg-work"
    REPORT_DIR="/workspace/build/jtreg-report"
    mkdir -p "${WORK_DIR}" "${REPORT_DIR}"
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
      -vmoption:-Xmx512m \
      "$@"
  ' -- "$@"
