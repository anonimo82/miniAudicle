#!/bin/sh
# Run from a checkout alongside the ChucK fork (also works in Git Bash).
set -eu
cd "$(dirname "$0")"
chuck=$(cd ../chuck && pwd -P)
test -f "$chuck/src/core/chuck.h" || { echo "Missing ../chuck/src/core/chuck.h" >&2; exit 1; }
revision=$(git -C "$chuck" rev-parse --verify HEAD)

git config --local submodule.src/chuck.url "$chuck"
# Limit local transport to the explicitly selected sibling repository.
if ! test -e src/chuck/.git; then
    git -c protocol.file.allow=always submodule update --init -- src/chuck
fi
git -C src/chuck remote set-url origin "$chuck"
git -C src/chuck fetch --no-tags origin HEAD
git -C src/chuck checkout --detach "$revision"
git submodule update --init -- src/chugins
