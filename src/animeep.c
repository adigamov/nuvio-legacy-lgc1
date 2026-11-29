#include "animeep.h"
#include "dados.h"
#include "js.h"
#include "rede.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// See animeep.h. One entry per Kitsu id that a row carried as its season.
#define AE_MAX 96               // distinct Kitsu ids remembered
#define AE_ARQ "animeep.txt"
#define AE_URL "https://anime-kitsu.strem.fun/meta/series/kitsu%%3A%d.json"
// Below this a season is taken as a real one. Real shows stop far below 100;
// year-numbered seasons (2024) are above it but never match a Kitsu entry of
// the same show, so they come back unchanged after one lookup.
#define AE_SUSPEITA 100

enum { AE_PENDENTE = 0, AE_OK = 1, AE_NADA = 2 };

typedef struct { int ep, t, e, kt; } AeEp;   // Kitsu episode -> show S/E (+ Kitsu season)
typedef struct {
  int kitsu, estado, falhas;
  time_t tentarApos;
  char imdb[24];               // imdb_id of the Kitsu entry ("" = none)
  AeEp *eps;
  int nEps;
} AeEntrada;

static AeEntrada tab[AE_MAX];
static int nTab, carregado, fioVivo;
static pthread_mutex_t trava = PTHREAD_MUTEX_INITIALIZER;
static void (*aoResolver)(void);

void animeep_ao_resolver(void (*cb)(void)) { aoResolver = cb; }

static AeEntrada *achar(int kitsu) {
  int i;
  for (i = 0; i < nTab; i++) if (tab[i].kitsu == kitsu) return &tab[i];
  return NULL;
}

static AeEntrada *nova(int kitsu) {
  AeEntrada *a;
  if (nTab < AE_MAX) a = &tab[nTab++];
  else {   // full: reuse the oldest settled entry
    int i;
    a = &tab[0];
    for (i = 0; i < nTab; i++) if (tab[i].estado != AE_PENDENTE) { a = &tab[i]; break; }
    free(a->eps);
  }
  memset(a, 0, sizeof *a);
  a->kitsu = kitsu;
  return a;
}

// --- disk cache: "kitsu \t imdb|- \t ep:t:e:kt,ep:t:e:kt,..." -----------------
static void carregar(void) {
  char caminho[600], *linha = NULL;
  size_t cap = 0;
  FILE *f;
  carregado = 1;
  if (!dados_caminho(caminho, sizeof caminho, AE_ARQ)) return;
  f = fopen(caminho, "r");
  if (!f) return;
  while (getline(&linha, &cap, f) > 0) {
    int kitsu = 0, n = 0, k = 0;
    char imdb[24] = "";
    const char *p;
    AeEntrada *a;
    if (sscanf(linha, "%d\t%23s\t%n", &kitsu, imdb, &n) < 2 || kitsu <= 0 || achar(kitsu)) continue;
    a = nova(kitsu);
    a->estado = strcmp(imdb, "-") ? AE_OK : AE_NADA;
    if (a->estado == AE_OK) snprintf(a->imdb, sizeof a->imdb, "%s", imdb);
    for (p = linha + n; *p; p++) if (*p == ',') k++;
    a->eps = k + 1 > 0 ? calloc((size_t)k + 1, sizeof *a->eps) : NULL;
    for (p = linha + n; a->eps && *p && *p != '\n'; ) {
      AeEp x;
      int used = 0;
      if (sscanf(p, "%d:%d:%d:%d%n", &x.ep, &x.t, &x.e, &x.kt, &used) != 4) break;
      a->eps[a->nEps++] = x;
      p += used;
      if (*p == ',') p++;
    }
  }
  free(linha);
  fclose(f);
  printf("[animeep] %d id(s) do Kitsu em cache\n", nTab);
}

static void gravar(void) {   // under the lock
  char caminho[600], tmp[620];
  FILE *f;
  int i, j;
  if (!dados_caminho(caminho, sizeof caminho, AE_ARQ)) return;
  snprintf(tmp, sizeof tmp, "%s.tmp", caminho);
  f = fopen(tmp, "w");
  if (!f) return;
  for (i = 0; i < nTab; i++) {
    const AeEntrada *a = &tab[i];
    if (a->estado == AE_PENDENTE) continue;
    fprintf(f, "%d\t%s\t", a->kitsu, a->estado == AE_OK && a->imdb[0] ? a->imdb : "-");
    for (j = 0; j < a->nEps; j++)
      fprintf(f, "%s%d:%d:%d:%d", j ? "," : "", a->eps[j].ep, a->eps[j].t, a->eps[j].e, a->eps[j].kt);
    fputc('\n', f);
  }
  if (fclose(f) == 0) rename(tmp, caminho);
}

// --- lookup ------------------------------------------------------------------
// Parses one Kitsu /meta answer into `a` (estado, imdb, eps). 1 = answer
// understood (found or confirmed absent); 0 = unusable (retry later).
static int lerResposta(AeEntrada *a, const char *corpo) {
  const char *v;
  int n = 0, cap = 0;
  AeEp *eps = NULL;
  char imdb[24] = "";
  if (!corpo) return 0;
  if (!strstr(corpo, "\"meta\"")) return 0;
  v = js_array(corpo, NULL, "videos");
  if (!v) { a->estado = AE_NADA; return 1; }   // no such entry, or no episodes
  js_texto(corpo, NULL, "imdb_id", imdb, sizeof imdb);
  for (; v; v = js_prox(js_fim(v))) {
    const char *f = js_fim(v);
    char id[48] = "";
    const char *dp;
    AeEp x;
    if (!f) break;
    x.ep = (int)js_num(v, f, "episode", -1);
    // The episode number inside the Kitsu entry is the last part of its id.
    if (js_texto(v, f, "id", id, sizeof id) && (dp = strrchr(id, ':')) && atoi(dp + 1) > 0)
      x.ep = atoi(dp + 1);
    x.t = (int)js_num(v, f, "imdbSeason", -1);
    x.e = (int)js_num(v, f, "imdbEpisode", -1);
    x.kt = (int)js_num(v, f, "season", 1);
    if (x.kt < 0) x.kt = 1;
    if (x.ep <= 0) continue;
    if (!imdb[0]) js_texto(v, f, "imdb_id", imdb, sizeof imdb);
    if (n == cap) {
      AeEp *m = realloc(eps, sizeof *eps * (size_t)(cap = cap ? cap * 2 : 32));
      if (!m) break;
      eps = m;
    }
    eps[n++] = x;
  }
  free(a->eps);
  a->eps = eps; a->nEps = n;
  snprintf(a->imdb, sizeof a->imdb, "%s", strncmp(imdb, "tt", 2) ? "" : imdb);
  a->estado = n > 0 ? AE_OK : AE_NADA;
  return 1;
}

static void *fio(void *u) {
  (void)u;
  for (;;) {
    int kitsu = 0, i, resolveu = 0;
    char url[160], *corpo;
    pthread_mutex_lock(&trava);
    for (i = 0; i < nTab; i++)
      if (tab[i].estado == AE_PENDENTE && time(NULL) >= tab[i].tentarApos) { kitsu = tab[i].kitsu; break; }
    if (!kitsu) { fioVivo = 0; pthread_mutex_unlock(&trava); return NULL; }
    pthread_mutex_unlock(&trava);

    snprintf(url, sizeof url, AE_URL, kitsu);
    corpo = rede_baixar(url, 15);

    pthread_mutex_lock(&trava);
    { AeEntrada *a = achar(kitsu);
      if (a) {
        if (lerResposta(a, corpo)) {
          resolveu = 1;
          printf("[animeep] kitsu:%d -> %s (%d episodio(s))\n", kitsu,
                 a->estado == AE_OK ? (a->imdb[0] ? a->imdb : "sem imdb") : "nada", a->nEps);
          gravar();
        } else {
          // Offline or the catalog failed: back off; after 4 tries give up for
          // this run (the row stays out, as it was before this fix).
          a->falhas++;
          a->tentarApos = time(NULL) + 60 * a->falhas;
          if (a->falhas >= 4) { a->estado = AE_NADA; a->nEps = 0; }
          printf("[animeep] kitsu:%d: catalogo do Kitsu sem resposta (tentativa %d)\n", kitsu, a->falhas);
        }
      } }
    pthread_mutex_unlock(&trava);
    free(corpo);
    fflush(stdout);
    if (resolveu && aoResolver) aoResolver();
  }
}

static void acordarFio(void) {   // under the lock
  pthread_t t;
  if (fioVivo) return;
  fioVivo = 1;
  if (pthread_create(&t, NULL, fio, NULL) == 0) pthread_detach(t);
  else fioVivo = 0;
}

// The Kitsu id a row carries: its season, when the content id is the show's
// IMDb id (or that same kitsu id).
int animeep_corrigir(const char *contentId, int *temporada, int *episodio) {
  int kitsu, r = 0, j;
  AeEntrada *a;
  if (!contentId || !temporada || !episodio || *temporada < AE_SUSPEITA || *episodio <= 0) return 0;
  kitsu = *temporada;
  if (!strncmp(contentId, "kitsu:", 6)) {
    // "kitsu:50497" S50497: the season must be its own id to be this mistake.
    if (atoi(contentId + 6) != kitsu) return 0;
  } else if (strncmp(contentId, "tt", 2)) return 0;
  pthread_mutex_lock(&trava);
  if (!carregado) carregar();
  a = achar(kitsu);
  if (!a) { a = nova(kitsu); acordarFio(); }
  if (a->estado == AE_PENDENTE) { if (!a->falhas || time(NULL) >= a->tentarApos) acordarFio(); r = -1; }
  else if (a->estado == AE_OK) {
    int doKitsu = !strncmp(contentId, "kitsu:", 6);
    if (doKitsu || !strcmp(a->imdb, contentId)) {
      for (j = 0; j < a->nEps; j++) if (a->eps[j].ep == *episodio) break;
      if (j < a->nEps) {
        const AeEp *x = &a->eps[j];
        if (doKitsu) { *temporada = x->kt; r = 1; }   // the app keys Kitsu items by the entry's own season
        else if (x->t >= 0 && x->e > 0) { *temporada = x->t; *episodio = x->e; r = 1; }
      }
    }
  }
  pthread_mutex_unlock(&trava);
  return r;
}
