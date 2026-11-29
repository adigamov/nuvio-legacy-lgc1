// Legenda de texto embutida em MP4 (tx3g/mov_text) colhida por Range para o
// overlay (src/mp4leg.c). Roda contra tests/servidor_range.py com MP4 feitos
// pelo ffmpeg em tests/mp4leg.sh.
//
//   mp4leg-test <base-url> <moov-no-fim.mp4> <faststart.mp4> <fragmentado.mp4> <duas-faixas.mp4>
#include "../src/mp4leg.h"
#include "../src/legenda.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int falhas;
#define CONFERE(c, msg)                                   \
  do {                                                    \
    if (c) printf("ok   %s\n", msg);                      \
    else { printf("FAIL %s\n", msg); falhas++; }          \
  } while (0)

static void dormir(long ms) {
  struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
  nanosleep(&t, NULL);
}

// Espera o estado sair de PREPARANDO/COLHENDO, avancando o playhead a cada
// passo para a janela andar como na TV. Devolve o estado final.
static int esperar(double ate) {
  double pos = 0; int i, e = MP4LEG_PREPARANDO;
  for (i = 0; i < 600; i++) {
    mp4leg_passo(pos);
    e = mp4leg_estado();
    if (e == MP4LEG_COMPLETO || e >= MP4LEG_NOGO) return e;
    if (e == MP4LEG_COLHENDO && pos < ate) pos += 1.0;
    dormir(50);
  }
  return e;
}

static int texto(double t, const char *quer) {
  char b[512];
  if (!legenda_texto(t, 0, b, sizeof b)) return quer == NULL;
  if (!quer) { printf("     (havia texto em %.1fs: \"%s\")\n", t, b); return 0; }
  if (strcmp(b, quer)) { printf("     (em %.1fs: \"%s\", esperado \"%s\")\n", t, b, quer); return 0; }
  return 1;
}

static void colherInteiro(const char *base, const char *arq, int ordinal, const char *rotulo) {
  char url[512]; int e, col = 0, tot = 0; long ped = 0; char msg[256];
  snprintf(url, sizeof url, "%s/%s", base, arq);
  legenda_desligar();
  mp4leg_iniciar(url, NULL, ordinal);
  e = esperar(40.0);
  mp4leg_estatisticas(&col, &tot, &ped);
  snprintf(msg, sizeof msg, "%s: colheita completa (estado %d, %d/%d falas, %ld Ranges)", rotulo, e, col, tot, ped);
  CONFERE(e == MP4LEG_COMPLETO && col == tot && tot > 0, msg);
}

int main(int argc, char **argv) {
  const char *base;
  char msg[256];
  if (argc < 6) { fprintf(stderr, "uso: %s base moovfim.mp4 faststart.mp4 frag.mp4 duas.mp4\n", argv[0]); return 2; }
  base = argv[1];

  // 1. moov no FIM (padrao do ffmpeg): a varredura das caixas de topo pula o mdat.
  colherInteiro(base, argv[2], 0, "moov no fim");
  CONFERE(texto(1.5, "Hello world"), "moov no fim: primeira fala");
  CONFERE(texto(4.0, NULL), "moov no fim: intervalo sem fala fica vazio");
  CONFERE(texto(6.5, "Linha um\nLinha dois"), "moov no fim: fala de duas linhas");
  CONFERE(texto(11.0, "Ol\xc3\xa1, cora\xc3\xa7\xc3\xa3o \xe2\x99\xa5"), "moov no fim: UTF-8 preservado");
  CONFERE(texto(31.0, "Last line"), "moov no fim: ultima fala");

  // 2. faststart (moov no comeco): o primeiro Range ja traz o indice.
  colherInteiro(base, argv[3], 0, "faststart");
  CONFERE(texto(1.5, "Hello world"), "faststart: primeira fala");
  CONFERE(texto(31.0, "Last line"), "faststart: ultima fala");

  // 3. Redirect (link de addon -> CDN): segue e colhe pelo destino.
  snprintf(msg, sizeof msg, "redir/%s", argv[3]);
  colherInteiro(base, msg, 0, "redirect");
  CONFERE(texto(6.5, "Linha um\nLinha dois"), "redirect: texto certo");

  // 4. 503 passageiro no meio da colheita: recua e termina mesmo assim.
  {
    char url[512]; FILE *f; int e;
    snprintf(url, sizeof url, "falha3a4/%s", argv[2]);
    // /zerar recomeca a contagem de GETs do servidor.
    snprintf(msg, sizeof msg, "curl -s -o /dev/null %s/zerar", base);
    if ((f = popen(msg, "r"))) pclose(f);
    legenda_desligar();
    {
      char u2[600]; snprintf(u2, sizeof u2, "%s/%s", base, url);
      mp4leg_iniciar(u2, NULL, 0);
    }
    e = esperar(40.0);
    CONFERE(e == MP4LEG_COMPLETO, "503 passageiro: recua e completa");
    CONFERE(texto(31.0, "Last line"), "503 passageiro: nada perdido");
  }

  // 5. Segunda faixa de texto (ordinal 1): pega a faixa certa.
  colherInteiro(base, argv[5], 1, "duas faixas, ordinal 1");
  CONFERE(texto(1.5, "Segunda faixa"), "duas faixas: o texto e da segunda faixa");

  // 6. MP4 fragmentado: sem tabela de amostras no moov -> no-go (volta a TV).
  {
    char url[512]; int e;
    snprintf(url, sizeof url, "%s/%s", base, argv[4]);
    legenda_desligar();
    mp4leg_iniciar(url, NULL, 0);
    e = esperar(5.0);
    snprintf(msg, sizeof msg, "fragmentado: no-go sem indice (estado %d)", e);
    CONFERE(e == MP4LEG_NOGO_SEM_INDICE, msg);
  }

  // 7. Servidor sem Range: no-go, nao baixa o filme inteiro.
  {
    char url[512]; int e;
    snprintf(url, sizeof url, "%s/norange/%s", base, argv[2]);
    legenda_desligar();
    mp4leg_iniciar(url, NULL, 0);
    e = esperar(5.0);
    snprintf(msg, sizeof msg, "sem Range: no-go (estado %d)", e);
    CONFERE(e == MP4LEG_NOGO_SEM_RANGE, msg);
  }

  // 8. Troca de dono no meio: outra legenda assume, o fio velho nao a sobrescreve.
  {
    char url[512];
    snprintf(url, sizeof url, "%s/%s", base, argv[2]);
    legenda_desligar();
    mp4leg_iniciar(url, NULL, 0);
    mp4leg_parar();
    legenda_definir_corpo("1\n00:00:01,000 --> 00:00:03,000\nOutra legenda\n\n");
    dormir(1500);
    CONFERE(texto(1.5, "Outra legenda"), "parar: o fio velho nao sobrescreve a legenda nova");
  }

  printf("%s (%d falha%s)\n", falhas ? "FALHOU" : "PASSOU", falhas, falhas == 1 ? "" : "s");
  return falhas ? 1 : 0;
}
