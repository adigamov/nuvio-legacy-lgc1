// Account repair of Kitsu-as-season rows (src/animereparo.c). The account RPC,
// the watched rows and the translation are stubbed; the test checks WHAT is
// sent and in which order: the replacement always before the deletion, no
// deletion when the replacement fails, no rewrite of a row already correct.
#include "../src/animereparo.h"
#include "../src/contalib.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static ContaVisto rows[4];
static int nRows;
static char log_[16][320];
static volatile int nLog;
static int falharEscrita;

int contalib_n_vistos(void) { return nRows; }
const ContaVisto *contalib_visto(int i) { return i >= 0 && i < nRows ? &rows[i] : NULL; }
int perfis_ativo(void) { return 1; }
const char *dados_cliente_id(void) { return "test-client"; }

// Overgeared: kitsu:50743 episode N is S1EN. Anything else is not Kitsu.
int animeep_corrigir(const char *id, int *t, int *e) {
  if (*t != 50743 || strcmp(id, "tt43691353")) return 0;
  *t = 1;
  return 1;
}

char *sessao_rpc(const char *funcao, const char *corpo, int *status) {
  int i = nLog;
  snprintf(log_[i], sizeof log_[i], "%s %s", funcao, corpo);
  nLog = i + 1;
  *status = falharEscrita && strstr(funcao, "push") ? 500 : 200;
  return strdup("[]");
}

static void esperar(int n) {
  int i;
  for (i = 0; i < 400 && nLog < n; i++) usleep(5000);
  usleep(20000);   // let the thread finish and release
}

static ContaVisto linha(const char *id, int t, int e) {
  ContaVisto c;
  memset(&c, 0, sizeof c);
  snprintf(c.id, sizeof c.id, "%s", id);
  snprintf(c.tipo, sizeof c.tipo, "series");
  c.temporada = t; c.episodio = e; c.vistoMs = 1795497969865LL;
  return c;
}

int main(void) {
  // 1) bad watched row: written corrected (same watch time), then deleted.
  rows[0] = linha("tt43691353", 50743, 4);
  rows[1] = linha("tt0000001", 2, 3);   // normal row: untouched
  nRows = 2;
  animereparo_rodar();
  esperar(2);
  assert(nLog == 2);
  assert(strstr(log_[0], "sync_push_watched_items") && strstr(log_[0], "\"season\":1") &&
         strstr(log_[0], "\"episode\":4") && strstr(log_[0], "1795497969865"));
  assert(strstr(log_[1], "sync_delete_watched_items") && strstr(log_[1], "\"season\":50743"));
  assert(!strstr(log_[0], "tt0000001") && !strstr(log_[1], "tt0000001"));

  // 2) the corrected row already exists: only the bad one is deleted.
  nLog = 0;
  rows[1] = linha("tt43691353", 1, 4);
  animereparo_rodar();
  esperar(1);
  assert(nLog == 1 && strstr(log_[0], "sync_delete_watched_items"));

  // 3) the write fails: nothing is deleted.
  nLog = 0;
  nRows = 1;
  falharEscrita = 1;
  animereparo_rodar();
  esperar(1);
  assert(nLog == 1 && strstr(log_[0], "sync_push_watched_items"));
  falharEscrita = 0;

  // 4) progress: corrected entry pushed with the new key, then the server's
  //    bad key deleted; once done it is not sent again.
  nLog = 0;
  nRows = 0;
  { ProgRegistro r;
    memset(&r, 0, sizeof r);
    snprintf(r.contentId, sizeof r.contentId, "tt43691353");
    snprintf(r.tipo, sizeof r.tipo, "series");
    snprintf(r.chave, sizeof r.chave, "tt43691353_s1e4");
    r.temporada = 1; r.episodio = 4; r.posSeg = 1337; r.durSeg = 1420;
    r.lastWatchedMs = 1795497969865LL; r.perfil = 1;
    animereparo_anotar_progresso(1, "tt43691353_s50743e4", &r); }
  animereparo_rodar();
  esperar(2);
  assert(nLog == 2);
  assert(strstr(log_[0], "sync_push_watch_progress") && strstr(log_[0], "\"progress_key\":\"tt43691353_s1e4\"") &&
         strstr(log_[0], "\"position\":1337000"));
  assert(strstr(log_[1], "sync_delete_watch_progress") && strstr(log_[1], "tt43691353_s50743e4"));
  nLog = 0;
  animereparo_rodar();
  usleep(50000);
  assert(nLog == 0);

  printf("animereparo: tudo ok\n");
  return 0;
}
