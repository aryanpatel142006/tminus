#!/bin/sh
# Breaks the checker in three ways and makes sure that the random test notices each time.
#   tests/mutants.sh [folder for the copies]
set -e
cd "$(dirname "$0")/.."
work=${1:-build/mutants}
flags="-std=c++20 -O2 -ffp-contract=off -Iinclude -Isrc -pthread -w"
try() {  # name, text to replace, replacement
  rm -rf "$work/$1" && mkdir -p "$work/$1" && cp -R src include tests "$work/$1/"
  python3 - "$work/$1/src/check.cpp" "$2" "$3" <<'P'
import sys
path, old, new = sys.argv[1:]
text = open(path).read()
assert text.count(old) == 1, old
open(path, "w").write(text.replace(old, new))
P
  (cd "$work/$1" && ${CXX:-c++} $flags src/parse.cpp src/check.cpp src/live.cpp src/tiles.cpp src/batch.cpp tests/test_random.cpp -o t)
  if "$work/$1/t" 1500 1 > "$work/$1/out.txt" 2>&1; then
    echo "$1: NOT NOTICED"
    exit 1
  fi
  echo "$1: caught"
}
try open_signals_may_use_the_close 'const int limit = s.at_open ? 0 : 1;' 'const int limit = 1;'
try delivery_delay_is_forgotten 'v.known_at = 2 * k.column.delay + (k.column.at_open ? 0 : 1);' 'v.known_at = k.column.at_open ? 0 : 1;'
try unlisted_stocks_count 'if (a.without_data)' 'if (false)'
try lead_counts_half 'v.known_at += 2 * n;' 'v.known_at += n;'
