#!/bin/bash
# Kitsu episodes saved as seasons: see tests/animeep.c and src/animeep.c.
set -e
cd "$(dirname "$0")/.."
DIR=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-animeep.XXXXXX")
trap 'rm -rf "$DIR"' EXIT
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -O1 -Isrc \
  tests/animeep.c src/animeep.c src/js.c -o "$DIR/animeep" -lpthread -lm
ANIMEEP_DIR="$DIR" "$DIR/animeep"
