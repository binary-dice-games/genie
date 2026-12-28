#!/bin/sh
# Builds rpc_bench.cpp against a built bison: build_bench.sh <bison source> <build directory> <output>
set -e
tools=$(cd "$(dirname "$0")" && pwd)
libs=$(find "$2" -name '*.a' ! -name 'libgtest*' ! -name 'libgmock*')
exec g++ -std=c++20 -O2 -g -DNDEBUG -I"$1" -I"$1/extern/json/include" "$tools/rpc_bench.cpp" \
    -Wl,--start-group $libs -Wl,--end-group -lutil -lpthread -ldl -o "$3"
