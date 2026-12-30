#!/bin/sh
# Builds src/wasm/tminus.mjs and tminus.wasm. Needs Emscripten; the results are kept in the repository,
# so the site itself builds without it.
set -e
cd "$(dirname "$0")/../.."
mkdir -p web/src/wasm
em++ -std=c++20 -O3 -msimd128 -ffp-contract=off -fno-rtti -Wno-missing-designated-field-initializers \
  -Iinclude -Isrc -Itests src/parse.cpp src/check.cpp src/live.cpp src/tiles.cpp src/batch.cpp src/emit.cpp web/wasm/api.cpp \
  -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=web,node -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=4MB -sDISABLE_EXCEPTION_CATCHING=0 \
  -sEXPORTED_RUNTIME_METHODS=ccall,HEAPF64 --closure 0 -o web/src/wasm/tminus.mjs
ls -l web/src/wasm
