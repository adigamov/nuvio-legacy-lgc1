#!/bin/bash
# Account repair of Kitsu-as-season rows: see tests/animereparo.c.
set -e
cd "$(dirname "$0")/.."
DIR=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-animereparo.XXXXXX")
trap 'rm -rf "$DIR"' EXIT
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -O1 -Isrc -DNV_DUBLE_SESSAO \
  tests/animereparo.c src/animereparo.c src/jsw.c -o "$DIR/animereparo" -lpthread -lm
"$DIR/animereparo"
