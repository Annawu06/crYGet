#!/usr/bin/env bash
# One-time metadata repair; never changes or replaces release assets.
set -euo pipefail
repo=Annawu06/crYGet
tag=v2026.10.11.3-windows
release="$(gh api "repos/$repo/releases/tags/$tag")"
id="$(jq -er '.id' <<< "$release")"
jq -e '.tag_name == "v2026.10.11.3-windows" and any(.assets[]; .name | endswith("-test.exe"))' <<< "$release" >/dev/null
gh api --method PATCH "repos/$repo/releases/$id" -F prerelease=true -f make_latest=false >/dev/null
gh api "repos/$repo/releases/$id" --jq '{tag: .tag_name, prerelease: .prerelease}'
