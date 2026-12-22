#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The version for the next local build: the latest tag's x.y, with the last
# number one higher than the build before, and the commit it is built from:
#     v0.20.1 tagged -> 0.20.2+g66e2574, then 0.20.3+g1a2b3c4, ...
# ("+g<hash>.dirty" when there are changes not committed). It counts on from
# the tag again when a newer x.y is tagged, and never goes below the tag.
# The count is kept in the repository's .git folder, for every branch.
#
#     V=$(packaging/next-build.sh)          # takes the next number
#     packaging/next-build.sh --peek        # shows it, takes nothing
#     SDRINT_VERSION=$V packaging/windows/cross-build.sh <dir>
#     cmake -DSDRINT_VERSION=$V ...
#
# Releases are still the tags CI builds: tag them above the last build number.
set -euo pipefail
cd "$(dirname "$0")/.."

tag=$(git describe --tags --abbrev=0 --match 'v[0-9]*' 2>/dev/null || echo v0.0.0)
if [[ ! $tag =~ ^v([0-9]+)\.([0-9]+)\.([0-9]+) ]]; then
    echo "next-build: tag $tag is not like v1.2.3" >&2
    exit 1
fi
base="${BASH_REMATCH[1]}.${BASH_REMATCH[2]}"
patch=${BASH_REMATCH[3]}

file="$(git rev-parse --git-common-dir)/sdrint-build-number"
last=0
if [[ -f $file ]] && read -r lbase lnum < "$file" && [[ $lbase == "$base" && $lnum =~ ^[0-9]+$ ]]; then
    last=$lnum
fi
next=$(( (last > patch ? last : patch) + 1 ))

hash=$(git rev-parse --short=7 HEAD)
[[ -z $(git status --porcelain --untracked-files=no) ]] || hash="$hash.dirty"

[[ ${1:-} == --peek ]] || echo "$base $next" > "$file"
echo "$base.$next+g$hash"
