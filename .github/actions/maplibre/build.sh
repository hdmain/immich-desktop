#!/usr/bin/env bash
# Builds MapLibre Native Qt for IMMICH_ENABLE_MAP=ON. CI caches the result
# (see action.yml); to build a Snap or package locally, run it yourself:
#   .github/actions/maplibre/build.sh 3.0.0 "$PWD/.maplibre"
set -euo pipefail

version="$1"
prefix="$2"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

curl -fsSL -o "$work/source.tar.bz2" \
  "https://github.com/maplibre/maplibre-native-qt/releases/download/v${version}/maplibre-native-qt_v${version}_Source.tar.bz2"
(cd "$work" && cmake -E tar xf source.tar.bz2) # Also on Windows, without bzip2.
source_dir="$(dirname "$(find "$work" -maxdepth 2 -name CMakeLists.txt | head -n 1)")"

# Only the Widgets library is used. MapLibre's own SQLite (tile cache) and, on
# Linux, ICU keep packages from needing Qt's SQL plugin or the system ICU.
options=(
  -DCMAKE_BUILD_TYPE=Release
  -DCMAKE_INSTALL_PREFIX="$prefix"
  -DMLN_QT_WITH_LOCATION=OFF
  -DMLN_QT_WITH_WIDGETS=ON
  -DMLN_QT_WITH_INTERNAL_SQLITE=ON
)
case "$(uname -s)" in
  Linux) options+=(-G Ninja -DMLN_QT_WITH_INTERNAL_ICU=ON) ;;
  MINGW* | MSYS* | CYGWIN*) options+=(-G "Visual Studio 17 2022" -A x64) ;;
esac

cmake -S "$source_dir" -B "$work/build" "${options[@]}"
cmake --build "$work/build" --config Release --parallel
cmake --install "$work/build" --config Release
