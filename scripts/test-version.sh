#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
check() {
    local input="$1" expected="$2"
    local actual
    actual="$(CRYGET_VERSION="$input" bash -c 'source scripts/version.sh; printf "%s" "$CRYGET_DEB_VERSION"')"
    [[ "$actual" == "$expected" ]] || { echo "Unexpected Debian version: $actual" >&2; exit 1; }
    dpkg --compare-versions "$actual" lt 9999.0.0
}
check 2026.11.28 2026.11.28+debian.forky
check 2026.11.28-rc.1 2026.11.28~rc.1+debian.forky
check 2026.11.28.3-beta.2 2026.11.28.3~beta.2+debian.forky
check 0.0.0-dev.abcdef 0.0.0~dev.abcdef+debian.forky
for bad in bad v1.2.3 1.2 1.2.3+debian.forky '1.2.3;echo wrong'; do
    if CRYGET_VERSION="$bad" bash -c 'set -e; source scripts/version.sh' >/dev/null 2>&1; then
        echo "Accepted invalid version: $bad" >&2; exit 1
    fi
done
dpkg --compare-versions '2026.11.28~rc.1+debian.forky' lt '2026.11.28+debian.forky'
echo 'Release version tests passed'
