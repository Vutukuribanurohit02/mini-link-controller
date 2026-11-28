#!/usr/bin/env bash
# Adds pinned third-party dependencies as git submodules (run once after creating the repo).
# Bump a tag here, re-run, and commit the updated submodule pointer.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

add() { # url path ref   (ref = release tag, or a full commit SHA)
  local url="$1" path="$2" ref="$3"
  if [ ! -e "${path}/.git" ]; then
    git submodule add --depth 1 "${url}" "${path}"
  fi
  git -C "${path}" fetch -q --depth 1 origin "${ref}"
  git -C "${path}" checkout -q FETCH_HEAD
}

add https://github.com/ThrowTheSwitch/Unity.git     third_party/Unity           v2.6.1
add https://github.com/FreeRTOS/FreeRTOS-Kernel.git third_party/FreeRTOS-Kernel V11.3.3
# NEORV32 pinned to a main-branch commit: the FreeRTOS port (sw/example/freeRTOS) was merged
# into the main repo after the v1.13.8 release. Move to the next release tag once it is out.
add https://github.com/stnolting/neorv32.git        third_party/neorv32         e00c6633c4836c0b7189ac3aa3a3e660538e9d30

git submodule status
