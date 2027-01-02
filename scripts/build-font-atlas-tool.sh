#!/usr/bin/env bash
# Builds tools/n2build/font-atlas.wasm, the font rasteriser n2build runs in Node (docs/text.html#stored-atlases), from the text
# library. Run it after a change to text/ that it compiles. It needs em++ of the version CI uses (EMSCRIPTEN_VERSION in
# .github/workflows/tests.yml): another version makes other bytes. Without one installed:
#   docker run --rm -v "$PWD:/src" -w /src emscripten/emsdk:4.0.10 bash scripts/build-font-atlas-tool.sh
# --check builds to a temporary file and fails when the committed one is another.
set -euo pipefail
cd "$(dirname "$0")/.."
committed=tools/n2build/font-atlas.wasm
out=$committed
if [ "${1:-}" = "--check" ]; then
  out=$(mktemp --suffix=.wasm)
  trap 'rm -f "$out"' EXIT
fi
# -ffile-prefix-map and relative paths: the folder the repository is in does not show in the bytes
em++ -std=c++23 -O3 -DNDEBUG -fno-exceptions -fno-rtti -sSTANDALONE_WASM -sALLOW_MEMORY_GROWTH -sMAXIMUM_MEMORY=2GB --no-entry \
  -ffile-prefix-map="$PWD"=. -Wno-unused-function \
  -Itext/include -Itext/src -Imath/include -Iexternal/stb_truetype/include \
  -DN2ENGINE_TEXTSHAPING_ENABLED=1 -DHB_LEAN -DHB_CONFIG_OVERRIDE_H='"n2-harfbuzz-config.h"' -Icmake/textshaping -isystem external/harfbuzz/src \
  tools/n2build/font-atlas/FontAtlasTool.cpp \
  text/src/text/AtlasFile.cpp text/src/text/FontAtlas.cpp text/src/text/FontBackendFactory.cpp \
  text/src/text/SfntValidation.cpp text/src/text/ShapingFont.cpp text/src/text/StbTrueTypeBackend.cpp text/src/text/Utf8.cpp \
  external/harfbuzz/src/harfbuzz.cc \
  -o "$out"
if [ "$out" != "$committed" ] && ! cmp "$out" "$committed"; then
  echo "$committed is not what text/ makes: run scripts/build-font-atlas-tool.sh and commit it." >&2
  echo "If glyphs or their places changed, raise kRasterizerVersion in text/include/text/AtlasFile.hpp first." >&2
  exit 1
fi
echo "$committed: $(wc -c < "$committed") bytes"
