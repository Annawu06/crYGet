#!/usr/bin/env bash
set -euo pipefail
project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
packages=()
while IFS= read -r package; do
    package="${package%$'\r'}"
    [[ -z "$package" || "$package" == \#* ]] && continue
    packages+=("https://repo.msys2.org/mingw/ucrt64/$package")
done < "$project_dir/scripts/windows-ucrt64.lock"
# A missing archived package is an error, never a silent upgrade.
pacman -U --noconfirm "${packages[@]}"
mkdir -p build-windows
{
    gcc --version
    cmake --version
    node -p 'JSON.stringify(process.versions, null, 2)'
    pacman -Q
} > build-windows/toolchain-windows.txt
cat build-windows/toolchain-windows.txt
