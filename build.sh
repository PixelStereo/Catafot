#!/bin/sh
# Builds Lookoutix and opens it: ./build.sh   (CMAKE_PREFIX_PATH=... if Qt is not found)
set -e
root=$(cd "$(dirname "$0")" && pwd)
git -C "$root" submodule update --init --recursive
cmake -S "$root" -B "$root/build" ${CMAKE_PREFIX_PATH:+-DCMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATH"} >/dev/null
cmake --build "$root/build" -j"$(getconf _NPROCESSORS_ONLN)"
case $(uname) in Darwin) open "$root/build/Lookoutix.app";; *) "$root/build/Lookoutix";; esac
