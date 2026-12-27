#!/usr/bin/env bash
set -euo pipefail
# TRACE=1 builds the recording variant (every reading to logcat); it never touches ksu_module/.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KSU_DIR="$ROOT/ksu_module"
DIST_DIR="$ROOT/dist"
OUT_SO="$KSU_DIR/system/vendor/lib64/hw/sensors.mt6789.so"
VERSION="$(grep '^version=' "$KSU_DIR/module.prop" | cut -d= -f2)"
ZIP_PATH="$DIST_DIR/q25-proximity-fix-${VERSION}.zip"
EXTRA=()
if [ "${TRACE:-0}" = 1 ]; then
    STAGE="$(mktemp -d)"
    trap 'rm -rf "$STAGE"' EXIT
    cp -r "$KSU_DIR/." "$STAGE/"
    sed -i 's/^name=.*/& (recording)/' "$STAGE/module.prop"
    KSU_DIR="$STAGE"
    OUT_SO="$KSU_DIR/system/vendor/lib64/hw/sensors.mt6789.so"
    ZIP_PATH="${ZIP_PATH%.zip}-trace.zip"
    EXTRA=(-DPROX_TRACE)
fi

"${CC:-cc}" -std=c11 -O1 -Wall -Wextra "$ROOT/tests/test_prox_logic.c" -o "${TMPDIR:-/tmp}/q25_prox_test"
"${TMPDIR:-/tmp}/q25_prox_test" "$ROOT/tests/pickup_stuck.txt"

find_clang() {
    local candidates=()
    for root in "${ANDROID_NDK_HOME:-}" "${ANDROID_NDK_ROOT:-}" "${ANDROID_HOME:-}/ndk" "${ANDROID_SDK_ROOT:-}/ndk" "$HOME/Android/Sdk/ndk"; do
        [ -n "$root" ] && [ -d "$root" ] || continue
        if [ -d "$root/toolchains/llvm/prebuilt" ]; then
            candidates+=("$root")
        else
            while IFS= read -r d; do
                [ -n "$d" ] && candidates+=("$d")
            done < <(find "$root" -maxdepth 1 -mindepth 1 -type d | sort -V)
        fi
    done
    local ndk
    for (( idx=${#candidates[@]}-1; idx>=0; idx-- )); do
        ndk="${candidates[$idx]}"
        local bin_dir="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
        [ -d "$bin_dir" ] || continue
        local clang
        clang="$(find "$bin_dir" -maxdepth 1 -name 'aarch64-linux-android3*-clang' -type f -o -name 'aarch64-linux-android3*-clang' -type l | sort -V | tail -n 1 || true)"
        if [ -n "$clang" ]; then
            echo "$clang"
            return 0
        fi
    done
    if command -v aarch64-linux-android34-clang >/dev/null 2>&1; then
        command -v aarch64-linux-android34-clang
        return 0
    fi
    return 1
}

CLANG="$(find_clang)" || {
    echo "ERROR: Android NDK aarch64-linux-android3*-clang not found. Set ANDROID_NDK_HOME or ANDROID_HOME." >&2
    exit 1
}
OBJDUMP="$(dirname "$CLANG")/llvm-objdump"

echo "Using clang: $CLANG"
mkdir -p "$(dirname "$OUT_SO")" "$DIST_DIR"

"$CLANG" -shared -fPIC -O2 -Wall -Wextra "${EXTRA[@]}" \
    -Wl,-soname,sensors.mt6789.so \
    -o "$OUT_SO" \
    "$ROOT/src/sensors_proxy.c" \
    -llog -ldl

if [ -x "$OBJDUMP" ]; then
    if ! "$OBJDUMP" -T "$OUT_SO" | grep -qE '[[:space:]]HMI$'; then
        echo "ERROR: Exported HMI symbol missing in $OUT_SO" >&2
        exit 1
    fi
fi

SO_SIZE="$(wc -c < "$OUT_SO")"
if [ "$SO_SIZE" -ge 100000 ]; then
    echo "ERROR: Unexpected proxy .so size ($SO_SIZE bytes >= 100000)" >&2
    exit 1
fi
echo "Compiled $OUT_SO ($SO_SIZE bytes)"

rm -f "$ZIP_PATH"
(
    cd "$KSU_DIR"
    zip -9 -X "$ZIP_PATH" \
        module.prop \
        customize.sh \
        uninstall.sh \
        prox.conf \
        system/vendor/lib64/hw/sensors.mt6789.so
)

if unzip -l "$ZIP_PATH" | grep -q 'real\.so'; then
    echo "ERROR: Proprietary real.so must not be packaged in $ZIP_PATH" >&2
    exit 1
fi

SHA256="$(sha256sum "$ZIP_PATH" | awk '{print $1}')"
SIZE="$(wc -c < "$ZIP_PATH")"
echo "Built $ZIP_PATH ($SIZE bytes)"
echo "SHA-256: $SHA256"
