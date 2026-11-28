#!/usr/bin/env bash
# Sourced by packaging scripts and CI; never infer a release from a branch name.
version_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ -z "${CRYGET_VERSION:-}" ]]; then
    version_tag="$(git -C "$version_root" describe --tags --exact-match 2>/dev/null || true)"
    if [[ "$version_tag" =~ ^v[0-9]+(\.[0-9]+){2,3}(-(alpha|beta|rc)\.[0-9]+)?$ ]]; then
        CRYGET_VERSION="${version_tag#v}"
    else
        version_commit="${GITHUB_SHA:-$(git -C "$version_root" rev-parse HEAD)}"
        CRYGET_VERSION="0.0.0-dev.${version_commit:0:12}"
    fi
fi
if [[ ! "$CRYGET_VERSION" =~ ^[0-9]+(\.[0-9]+){2,3}(-(alpha|beta|rc|dev)\.[a-zA-Z0-9]+)?$ ]]; then
    echo "Invalid CRYGET_VERSION: expected X.Y.Z[.N][-rc.N|-beta.N|-alpha.N|-dev.ID]" >&2
    return 1 2>/dev/null || exit 1
fi
CRYGET_DEB_VERSION="${CRYGET_VERSION/-/'~'}+debian.forky"
export CRYGET_VERSION CRYGET_DEB_VERSION
