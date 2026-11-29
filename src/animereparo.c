#include "animereparo.h"
#include "animeep.h"
#include "contalib.h"
#include "dados.h"
#include "jsw.h"
#include "perfis.h"
#include "perfisessao.h"
#include "sessao.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// See animereparo.h.
#define AR_PROG_MAX 64
#define AR_VISTO_MAX 256
#define PREFIXO_EPISODIO "__nuvio_episode__:"   // the same video_id syncprog.c pushes

typedef struct { int perfil; char chaveConta[48]; ProgRegistro novo; } ArProg;
// t0/e0: the bad row as the account has it; t/e: the corrected one.
// escrever = 0 when the corrected row is already in the account.
typedef struct { char id[24], tipo[8]; int t0, e0, t, e, escrever; long long ms; } ArVisto;

typedef struct {
  NvPerfilSessao sessao;
  int perfil, nV, nP;
  ArVisto v[AR_VISTO_MAX];
  ArProg p[AR_PROG_MAX];
} Trabalho;

static pthread_mutex_t trava = PTHREAD_MUTEX_INITIALIZER;
static ArProg prog[AR_PROG_MAX];
static int nProg, fioVivo;

static int ok2xx(const char *r, int st) { return r && st >= 200 && st < 300; }

void animereparo_anotar_progresso(int perfil, const char *chaveConta, const ProgRegistro *corrigido) {
  int i;
  if (!chaveConta || !*chaveConta || !corrigido) return;
  pthread_mutex_lock(&trava);
  for (i = 0; i < nProg; i++)
    if (prog[i].perfil == perfil && !strcmp(prog[i].chaveConta, chaveConta)) break;
  if (i == nProg && nProg < AR_PROG_MAX) nProg++;
  if (i < nProg) {
    prog[i].perfil = perfil;
    snprintf(prog[i].chaveConta, sizeof prog[i].chaveConta, "%s", chaveConta);
    prog[i].novo = *corrigido;
  }
  pthread_mutex_unlock(&trava);
}

static int vistosRpc(const Trabalho *tb, const ArVisto *v, char op) {
  Jsw w;
  char *r;
  int st = 0, ok;
  if (!nv_perfil_sessao_atual(tb->sessao)) return 0;
  jsw_iniciar(&w);
  jsw_obj_ini(&w);
  jsw_ci(&w, "p_profile_id", tb->perfil);
  jsw_cs(&w, "p_origin_client_id", dados_cliente_id());
  jsw_chave(&w, op == '+' ? "p_items" : "p_keys");
  jsw_arr_ini(&w);
  jsw_obj_ini(&w);
  jsw_cs(&w, "content_id", v->id);
  if (op == '+') {
    jsw_cs(&w, "content_type", v->tipo[0] ? v->tipo : "series");
    jsw_cs(&w, "title", "");
    jsw_ci(&w, "season", v->t);
    jsw_ci(&w, "episode", v->e);
    jsw_ci(&w, "watched_at", v->ms);
  } else {
    jsw_ci(&w, "season", v->t0);
    jsw_ci(&w, "episode", v->e0);
  }
  jsw_obj_fim(&w);
  jsw_arr_fim(&w);
  jsw_obj_fim(&w);
  r = sessao_rpc(op == '+' ? "sync_push_watched_items" : "sync_delete_watched_items",
                 jsw_texto_final(&w), &st);
  jsw_livre(&w);
  ok = ok2xx(r, st);
  if (!ok) printf("[animeep] conta: %s de visto %s falhou (HTTP %d)\n", op == '+' ? "escrita" : "remocao", v->id, st);
  free(r);
  return ok;
}

static int progressoRpc(const Trabalho *tb, const ArProg *a, char op) {
  Jsw w;
  char *r, video[64];
  int st = 0, ok;
  const ProgRegistro *p = &a->novo;
  if (!nv_perfil_sessao_atual(tb->sessao)) return 0;
  jsw_iniciar(&w);
  jsw_obj_ini(&w);
  jsw_ci(&w, "p_profile_id", tb->perfil);
  if (op == '+') {
    jsw_cs(&w, "p_origin_client_id", dados_cliente_id());
    jsw_chave(&w, "p_entries");
    jsw_arr_ini(&w);
    jsw_obj_ini(&w);
    snprintf(video, sizeof video, PREFIXO_EPISODIO "%d:%d", p->temporada, p->episodio);
    jsw_cs(&w, "content_id", p->contentId);
    jsw_cs(&w, "content_type", p->tipo[0] ? p->tipo : "series");
    jsw_cs(&w, "video_id", video);
    jsw_ci(&w, "season", p->temporada);
    jsw_ci(&w, "episode", p->episodio);
    jsw_ci(&w, "position", (long long)(p->posSeg * 1000.0));
    jsw_ci(&w, "duration", (long long)(p->durSeg * 1000.0));
    jsw_ci(&w, "last_watched", p->lastWatchedMs);
    jsw_cs(&w, "progress_key", p->chave);
    jsw_obj_fim(&w);
    jsw_arr_fim(&w);
  } else {
    jsw_chave(&w, "p_keys");
    jsw_arr_ini(&w);
    jsw_str(&w, a->chaveConta);
    jsw_arr_fim(&w);
  }
  jsw_obj_fim(&w);
  r = sessao_rpc(op == '+' ? "sync_push_watch_progress" : "sync_delete_watch_progress",
                 jsw_texto_final(&w), &st);
  jsw_livre(&w);
  ok = ok2xx(r, st);
  if (!ok) printf("[animeep] conta: %s de progresso %s falhou (HTTP %d)\n", op == '+' ? "escrita" : "remocao", a->chaveConta, st);
  free(r);
  return ok;
}

static void *fio(void *u) {
  Trabalho *tb = u;
  int i, okV = 0, okP = 0;
  for (i = 0; i < tb->nV; i++) {
    const ArVisto *v = &tb->v[i];
    // The replacement first; the bad row only once the replacement is there.
    if (v->escrever && !vistosRpc(tb, v, '+')) continue;
    if (!vistosRpc(tb, v, '-')) continue;
    okV++;
    printf("[animeep] conta: visto %s S%dE%d -> S%dE%d%s\n", v->id, v->t0, v->e0, v->t, v->e,
           v->escrever ? "" : " (ja existia)");
  }
  for (i = 0; i < tb->nP; i++) {
    const ArProg *a = &tb->p[i];
    if (!progressoRpc(tb, a, '+') || !progressoRpc(tb, a, '-')) continue;
    okP++;
    printf("[animeep] conta: progresso %s -> %s\n", a->chaveConta, a->novo.chave);
    pthread_mutex_lock(&trava);
    { int j;
      for (j = 0; j < nProg; j++)
        if (prog[j].perfil == a->perfil && !strcmp(prog[j].chaveConta, a->chaveConta)) {
          prog[j] = prog[--nProg];
          break;
        } }
    pthread_mutex_unlock(&trava);
  }
  printf("[animeep] conta: %d de %d visto(s) e %d de %d progresso(s) corrigidos no perfil %d\n",
         okV, tb->nV, okP, tb->nP, tb->perfil);
  fflush(stdout);
  pthread_mutex_lock(&trava);
  fioVivo = 0;
  pthread_mutex_unlock(&trava);
  free(tb);
  return NULL;
}

// The corrected row is already among the account's watched rows?
static int jaTem(const char *id, int t, int e) {
  int i, n = contalib_n_vistos();
  for (i = 0; i < n; i++) {
    const ContaVisto *c = contalib_visto(i);
    if (c && c->temporada == t && c->episodio == e && !strcmp(c->id, id)) return 1;
  }
  return 0;
}

void animereparo_rodar(void) {
  Trabalho *tb;
  int i, n, perfil = perfis_ativo();
  pthread_t t;
  pthread_mutex_lock(&trava);
  if (fioVivo) { pthread_mutex_unlock(&trava); return; }
  pthread_mutex_unlock(&trava);
  tb = calloc(1, sizeof *tb);
  if (!tb) return;
  tb->sessao = nv_perfil_sessao_ler();
  tb->perfil = perfil;
  n = contalib_n_vistos();
  for (i = 0; i < n && tb->nV < AR_VISTO_MAX; i++) {
    const ContaVisto *c = contalib_visto(i);
    ArVisto *v = &tb->v[tb->nV];
    int te, ee;
    if (!c || !c->id[0] || c->episodio <= 0) continue;
    te = c->temporada; ee = c->episodio;
    if (animeep_corrigir(c->id, &te, &ee) != 1) continue;   // only confirmed translations
    memset(v, 0, sizeof *v);
    snprintf(v->id, sizeof v->id, "%s", c->id);
    snprintf(v->tipo, sizeof v->tipo, "%s", c->tipo);
    v->t0 = c->temporada; v->e0 = c->episodio;
    v->t = te; v->e = ee; v->ms = c->vistoMs;
    v->escrever = !jaTem(v->id, te, ee);
    tb->nV++;
  }
  pthread_mutex_lock(&trava);
  for (i = 0; i < nProg && tb->nP < AR_PROG_MAX; i++)
    if (prog[i].perfil == perfil) tb->p[tb->nP++] = prog[i];
  if (!tb->nV && !tb->nP) { pthread_mutex_unlock(&trava); free(tb); return; }
  fioVivo = 1;
  pthread_mutex_unlock(&trava);
  printf("[animeep] conta: corrigindo %d visto(s) e %d progresso(s) no perfil %d\n", tb->nV, tb->nP, perfil);
  fflush(stdout);
  if (pthread_create(&t, NULL, fio, tb) == 0) pthread_detach(t);
  else { pthread_mutex_lock(&trava); fioVivo = 0; pthread_mutex_unlock(&trava); free(tb); }
}
