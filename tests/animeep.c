// Kitsu episodes saved as seasons (src/animeep.c). The network and the data
// folder are stubbed: rede_baixar serves tests/fixtures/kitsu-<id>.json.
#include "../src/animeep.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char dir[256];
static int pedidos;
static volatile int resolvidos;

char *dados_caminho(char *dst, unsigned tam, const char *nome) {
  snprintf(dst, tam, "%s/%s", dir, nome);
  return dst;
}

char *rede_baixar(const char *url, int segundos) {
  const char *k = strstr(url, "kitsu%3A");
  char caminho[256];
  FILE *f;
  long n;
  char *b;
  (void)segundos;
  pedidos++;
  if (!k) return NULL;
  snprintf(caminho, sizeof caminho, "tests/fixtures/kitsu-%d.json", atoi(k + 8));
  f = fopen(caminho, "rb");
  if (!f) return strdup("{\"meta\":null}");   // the catalog has no such entry
  fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
  b = malloc((size_t)n + 1);
  if (fread(b, 1, (size_t)n, f) != (size_t)n) abort();
  b[n] = 0;
  fclose(f);
  return b;
}

static void pronto(void) { resolvidos++; }

// Waits for the background lookup of one row and returns the final answer.
static int resolver(const char *id, int *t, int *e) {
  int i, r = 0, t0 = *t, e0 = *e;
  for (i = 0; i < 400; i++) {
    *t = t0; *e = e0;
    r = animeep_corrigir(id, t, e);
    if (r >= 0) return r;
    usleep(5000);
  }
  return -2;
}

int main(void) {
  int t, e;
  snprintf(dir, sizeof dir, "%s", getenv("ANIMEEP_DIR") ? getenv("ANIMEEP_DIR") : "/tmp");
  animeep_ao_resolver(pronto);

  // Normal seasons are never looked up.
  t = 1; e = 7;
  assert(animeep_corrigir("tt43691353", &t, &e) == 0 && t == 1 && e == 7);
  assert(pedidos == 0);

  // Overgeared: kitsu:50743 episode 4 is the show's S1E4.
  t = 50743; e = 4;
  assert(resolver("tt43691353", &t, &e) == 1 && t == 1 && e == 4);
  // Jujutsu Kaisen: kitsu:48363 episode 12 is the show's S3E12.
  t = 48363; e = 12;
  assert(resolver("tt12343534", &t, &e) == 1 && t == 3 && e == 12);
  // The Kitsu entry belongs to another show: the row is left alone.
  t = 50743; e = 4;
  assert(animeep_corrigir("tt0000001", &t, &e) == 0 && t == 50743 && e == 4);
  // A season numbered by year whose number is not a Kitsu entry: unchanged.
  t = 2024; e = 3;
  assert(resolver("tt9999999", &t, &e) == 0 && t == 2024 && e == 3);
  // The row keyed by the Kitsu id itself keeps its Kitsu numbering.
  t = 50743; e = 4;
  assert(animeep_corrigir("kitsu:50743", &t, &e) == 1 && t == 1 && e == 4);
  assert(resolvidos >= 3);

  // Answers are cached on disk: nothing is fetched again.
  { int antes = pedidos;
    t = 48363; e = 1;
    assert(animeep_corrigir("tt12343534", &t, &e) == 1 && t == 3 && e == 1);
    assert(pedidos == antes); }

  printf("animeep: tudo ok\n");
  return 0;
}
