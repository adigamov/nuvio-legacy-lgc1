#!/bin/bash
# Legenda de texto embutida em MP4 (tx3g/mov_text) para o overlay. Ver
# tests/mp4leg.c e src/mp4leg.c.
#
# Monta com o ffmpeg: um MP4 com o moov no FIM (padrao), um faststart, um
# fragmentado (sem tabela de amostras no moov) e um com DUAS faixas de texto;
# sobe tests/servidor_range.py e roda o colhedor real (rede.c + legenda.c)
# contra eles, inclusive redirect, 503 passageiro e servidor sem Range.
set -e
cd "$(dirname "$0")/.."
FFMPEG=${FFMPEG:-$(command -v ffmpeg || true)}
[ -x "$FFMPEG" ] || { echo "mp4leg.sh: ffmpeg nao encontrado"; exit 1; }
DIR=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-mp4leg.XXXXXX")
trap 'kill $SRV 2>/dev/null || true; rm -rf "$DIR"' EXIT

cat > "$DIR/a.srt" <<'EOF'
1
00:00:01,000 --> 00:00:02,500
Hello world

2
00:00:06,000 --> 00:00:08,000
Linha um
Linha dois

3
00:00:10,000 --> 00:00:12,000
Olá, coração ♥

4
00:00:20,000 --> 00:00:21,000
Middle line

5
00:00:30,500 --> 00:00:31,800
Last line
EOF
cat > "$DIR/b.srt" <<'EOF'
1
00:00:01,000 --> 00:00:02,500
Segunda faixa
EOF

VID=(-f lavfi -i "testsrc2=size=320x180:rate=24:duration=32" -f lavfi -i "sine=frequency=440:duration=32")
"$FFMPEG" -v error -y "${VID[@]}" -i "$DIR/a.srt" -map 0:v -map 1:a -map 2:s \
  -c:v libx264 -preset ultrafast -c:a aac -c:s mov_text "$DIR/fim.mp4"
"$FFMPEG" -v error -y "${VID[@]}" -i "$DIR/a.srt" -map 0:v -map 1:a -map 2:s \
  -c:v libx264 -preset ultrafast -c:a aac -c:s mov_text -movflags +faststart "$DIR/rapido.mp4"
"$FFMPEG" -v error -y "${VID[@]}" -i "$DIR/a.srt" -map 0:v -map 1:a -map 2:s \
  -c:v libx264 -preset ultrafast -c:a aac -c:s mov_text -movflags frag_keyframe+empty_moov "$DIR/frag.mp4"
"$FFMPEG" -v error -y "${VID[@]}" -i "$DIR/a.srt" -i "$DIR/b.srt" -map 0:v -map 1:a -map 2:s -map 3:s \
  -c:v libx264 -preset ultrafast -c:a aac -c:s mov_text "$DIR/duas.mp4"
ls -la "$DIR"/*.mp4

python3 tests/servidor_range.py "$DIR" > "$DIR/porta.txt" &
SRV=$!
for _ in $(seq 1 50); do grep -q porta "$DIR/porta.txt" 2>/dev/null && break; sleep 0.1; done
PORTA=$(awk '/porta/{print $2}' "$DIR/porta.txt")
[ -n "$PORTA" ] || { echo "mp4leg.sh: servidor nao subiu"; exit 1; }

cc -Isrc -DNV_MP4LEG_TESTE -O1 -g -Wall -Wextra -Wno-unused-parameter \
  tests/mp4leg.c src/mp4leg.c src/legenda.c src/assrender.c src/rede.c src/redeurl.c src/dados.c tests/mkvass_i18n.c \
  -o "$DIR/test" -lpthread -ldl -lm
mkdir -p "$DIR/dados"
NUVIO_DADOS="$DIR/dados" "$DIR/test" "http://127.0.0.1:$PORTA" fim.mp4 rapido.mp4 frag.mp4 duas.mp4
