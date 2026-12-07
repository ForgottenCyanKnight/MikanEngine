#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
sdk="$root/dependencies/arm-neural-graphics-sdk"
revision=019e99a62ea3a331fe112516190d77befc779a53
case ${1:-} in
    '') binaries=(libngsdk_android_arm.so libngsdk_linux_x64.so) ;;
    --windows) binaries=(ngsdk_windows_x64.dll ngsdk_windows_x64.lib) ;;
    *) echo "Usage: $0 [--windows]" >&2; exit 1 ;;
esac
if [[ ! -d "$sdk/.git" ]]; then
    GIT_LFS_SKIP_SMUDGE=1 git clone --depth 1 --branch v1.1.1 \
        https://github.com/arm/neural-graphics-sdk-for-game-engines.git "$sdk"
fi
if [[ $(git -C "$sdk" rev-parse HEAD) != "$revision" ]]; then
    echo "Arm NSS SDK checkout must match v1.1.1 ($revision)" >&2
    exit 1
fi
git -C "$sdk" lfs install --local
include=$(printf 'prebuilt_binaries/%s,' "${binaries[@]}")
git -C "$sdk" lfs pull --include="${include%,}" --exclude=''
for library in "${binaries[@]}"; do
    expected=$(git -C "$sdk" show "HEAD:prebuilt_binaries/$library" | sed -n 's/^oid sha256://p')
    printf '%s  %s\n' "$expected" "$sdk/prebuilt_binaries/$library" | sha256sum --check --status
done
for notice in Arm_AI_Model_Community_License_v1_0_PRE-1154.pdf third_party_licenses_and_copyright_notices.txt; do
    curl --fail --location --silent --show-error \
        "https://huggingface.co/Arm/neural-super-sampling/resolve/ad93d335e1faf49bc852294ac8780c4f518a8d79/$notice" \
        --output "$sdk/$notice"
done
