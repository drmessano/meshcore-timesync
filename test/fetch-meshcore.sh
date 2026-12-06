#!/usr/bin/env bash
# Checks out MeshCore's core sources for the native tests into .meshcore (not committed).
# MESHCORE_REF picks the tag or branch; the library targets stock MeshCore repeater releases.
set -euo pipefail
cd "$(dirname "$0")/.."
ref="${MESHCORE_REF:-repeater-v1.19.0}"
if [ -d .meshcore/.git ]; then
  git -C .meshcore fetch --depth 1 origin "refs/tags/$ref:refs/tags/$ref" || git -C .meshcore fetch --depth 1 origin "$ref"
  git -C .meshcore checkout -q "refs/tags/$ref" 2>/dev/null || git -C .meshcore checkout -q FETCH_HEAD
else
  git -c advice.detachedHead=false clone -q --depth 1 --branch "$ref" https://github.com/meshcore-dev/MeshCore.git .meshcore
fi
git -C .meshcore log --oneline -1
