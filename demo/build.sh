#!/bin/sh
# Compiles the C++ trees to WebAssembly for the demo page in demo/site.
# Needs Emscripten (https://emscripten.org) on PATH.  The output is committed,
# so this only has to run after a change to the C++ or to bindings.cpp.
set -eu
cd "$(dirname "$0")"
SRC=../adaptive_btree
em++ -std=c++20 -O3 -DNDEBUG -I"$SRC/include" \
  "$SRC/src/SlottedPage.cpp" "$SRC/src/AdaptiveBTree.cpp" \
  "$SRC/src/BaselineBTree.cpp" "$SRC/src/DatasetGenerator.cpp" bindings.cpp \
  -sMODULARIZE -sEXPORT_ES6 -sEXPORT_NAME=createTrees \
  -sENVIRONMENT=web,worker,node -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=64MB \
  -sEXPORTED_RUNTIME_METHODS=ccall,stringToNewUTF8 -sEXPORTED_FUNCTIONS=_free \
  -o site/trees.mjs
