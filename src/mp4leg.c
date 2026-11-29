// Legenda de texto embutida em MP4/MOV para o overlay do app. Ver mp4leg.h.
#include "mp4leg.h"

// NV_MP4LEG_TESTE: tests/mp4leg.sh compila a implementacao real no host.
#if defined(NV_WEBOS) || defined(NV_MP4LEG_TESTE)

#include "legenda.h"
#include "rede.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <errno.h>

#define ML_CABECA        (1024L * 1024L)        // primeiro Range: cabeca do arquivo
#define ML_MOOV_MAX      (16L * 1024L * 1024L)  // mesmo teto do legref
#define ML_CAIXAS        24                     // caixas de topo antes de desistir do moov
#define ML_FALAS_MAX     20000
#define ML_AMOSTRA_MAX   (64L * 1024L)          // uma amostra de texto maior que isto e lixo
#define ML_ATRAS_SEG     5.0                    // colhe um pouco para tras (seek curto)
#define ML_FRENTE_SEG    120.0                  // e dois minutos a frente do playhead
#define ML_INTERVALO_MS  300L                   // teto de ~3 Ranges/s (proxies dao 429 a rajadas)
#define ML_JUNTAR_BYTES  (256L * 1024L)         // amostras vizinhas no arquivo vao num Range so
#define ML_JUNTAR_MAX    32
#define ML_ENTREGA_MS    1000L                  // no maximo uma reentrega por segundo

typedef struct { double ini, fim; long long off; long tam; char *txt; int lida; } Fala;

typedef struct {
  unsigned g, legG;
  int ordinal, entregas;
  char url[4096], urlFinal[4096], cabs[2048];
  Fala *f; int n;
  long pedidos;
  struct timespec ultimoPedido; int temUltimo;
} Ctx;

static pthread_mutex_t trava = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  sinal = PTHREAD_COND_INITIALIZER;
static unsigned geracaoFio;
static int estado;
static double posAtual = -1.0;
static int nColhidas, nTotal;
static long nPedidos;

static int vivo(const Ctx *c) {
  int ok;
  pthread_mutex_lock(&trava); ok = geracaoFio == c->g; pthread_mutex_unlock(&trava);
  return ok;
}
static int pararCb(void *u) { return !vivo((const Ctx *)u); }
static void definirEstado(const Ctx *c, int e) {
  pthread_mutex_lock(&trava); if (geracaoFio == c->g) estado = e; pthread_mutex_unlock(&trava);
}
static double lerPos(void) {
  double p;
  pthread_mutex_lock(&trava); p = posAtual; pthread_mutex_unlock(&trava);
  return p;
}
static long msDesde(const struct timespec *t) {
  struct timespec a; clock_gettime(CLOCK_MONOTONIC, &a);
  return (long)((a.tv_sec - t->tv_sec) * 1000L + (a.tv_nsec - t->tv_nsec) / 1000000L);
}
// Espera `ms` ou ate o fio ser aposentado. 1 = aposentado.
static int esperarMs(const Ctx *c, long ms) {
  struct timespec ate; int sair;
  clock_gettime(CLOCK_REALTIME, &ate);
  ate.tv_sec += ms / 1000; ate.tv_nsec += (ms % 1000) * 1000000L;
  if (ate.tv_nsec >= 1000000000L) { ate.tv_sec++; ate.tv_nsec -= 1000000000L; }
  pthread_mutex_lock(&trava);
  while (geracaoFio == c->g) {
    if (pthread_cond_timedwait(&sinal, &trava, &ate) == ETIMEDOUT) break;
  }
  sair = geracaoFio != c->g;
  pthread_mutex_unlock(&trava);
  return sair;
}

// --- HTTP ------------------------------------------------------------------------
static unsigned char *lerRange(Ctx *c, long long ini, long n, long *tam, int *status, int *retryAfter) {
  char range[80], linhas[2048]; const char *cab[18]; RedePedido p; RedeResposta r; unsigned char *b = NULL;
  int k = 0; char *s, *nl;
  snprintf(range, sizeof range, "Range: bytes=%lld-%lld", ini, ini + n - 1);
  cab[k++] = range;
  snprintf(linhas, sizeof linhas, "%s", c->cabs);
  for (s = linhas; *s && k < 17; s = nl) {
    nl = strchr(s, '\n');
    if (nl) *nl++ = 0; else nl = s + strlen(s);
    if (*s && strchr(s, ':') && strncasecmp(s, "Range:", 6)) cab[k++] = s;
  }
  cab[k] = NULL;
  memset(&p, 0, sizeof p);
  p.url = c->urlFinal[0] ? c->urlFinal : c->url;
  p.cabecalhos = cab; p.seguir = 1; p.rebaixar_midia = 1;
  p.prazo_ms = 20000u + (unsigned)(n / 64);
  p.max_bytes = (size_t)n;
  p.parar = pararCb; p.parar_usuario = c;
  *status = 0; *tam = 0; *retryAfter = 0;
  rede_pedir(&p, &r);
  *status = r.status; *retryAfter = r.retry_after_s;
  c->pedidos++;
  pthread_mutex_lock(&trava); if (geracaoFio == c->g) nPedidos = c->pedidos; pthread_mutex_unlock(&trava);
  if (r.erro == REDE_OK && r.status == 206 && r.corpo) {
    b = (unsigned char *)r.corpo; r.corpo = NULL; *tam = (long)r.n_corpo;
    // Endereco final (debrid redireciona): os proximos Ranges vao direto. Nunca vai a log.
    if (r.final[0]) snprintf(c->urlFinal, sizeof c->urlFinal, "%s", r.final);
  } else if (!b && r.status == 200 && r.final[0]) {
    snprintf(c->urlFinal, sizeof c->urlFinal, "%s", r.final);
  }
  rede_resposta_limpar(&r);
  return b;
}

// Range com recuo. Passageiro (429, 5xx, prazo, 403 isolado): 2, 5, 15, 30 s e
// depois 60 s, sem limite. Definitivo: devolve NULL com *nogo.
static unsigned char *ler(Ctx *c, long long ini, long n, long *tam, int *nogo) {
  int tent, recusas = 0;
  for (tent = 0;; tent++) {
    int st = 0, ra = 0; unsigned char *b; long esp;
    if (c->temUltimo) {
      long passou = msDesde(&c->ultimoPedido);
      if (passou < ML_INTERVALO_MS && esperarMs(c, ML_INTERVALO_MS - passou)) return NULL;
    }
    if (!vivo(c)) return NULL;
    clock_gettime(CLOCK_MONOTONIC, &c->ultimoPedido); c->temUltimo = 1;
    b = lerRange(c, ini, n, tam, &st, &ra);
    if (b) return b;
    if (!vivo(c)) return NULL;
    if (st == 200) {
      // O primeiro pedido pode ter seguido um redirect: tenta uma vez no destino.
      if (++recusas == 1 && c->urlFinal[0]) continue;
      *nogo = MP4LEG_NOGO_SEM_RANGE; return NULL;
    }
    if (st == 400 || st == 401 || st == 404 || st == 410 || (st == 416 && ini == 0) || (st == 403 && tent >= 2)) {
      *nogo = MP4LEG_NOGO_HTTP; return NULL;
    }
    esp = ra > 0 ? ra * 1000L : tent < 1 ? 2000L : tent < 2 ? 5000L : tent < 3 ? 15000L : tent < 4 ? 30000L : 60000L;
    if (esp > 60000L) esp = 60000L;
    fprintf(stderr, "[mp4leg] range failed http=%d attempt=%d retry_in_ms=%ld\n", st, tent + 1, esp);
    if (esperarMs(c, esp)) return NULL;
  }
}

// --- ISO-BMFF -------------------------------------------------------------------
static unsigned long be32(const unsigned char *p) {
  return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) | p[3];
}
static unsigned long long be64(const unsigned char *p) { return ((unsigned long long)be32(p) << 32) | be32(p + 4); }
typedef struct { const unsigned char *p; long o, fim; } Cx;
static int caixa(Cx *c, char tipo[5], const unsigned char **d, long *n) {
  unsigned long long t; long h = 8;
  if (c->fim - c->o < 8) return 0;
  t = be32(c->p + c->o); memcpy(tipo, c->p + c->o + 4, 4); tipo[4] = 0;
  if (t == 1) { if (c->fim - c->o < 16) return 0; t = be64(c->p + c->o + 8); h = 16; }
  else if (t == 0) t = (unsigned long long)(c->fim - c->o);
  if (t < (unsigned long long)h || t > (unsigned long long)(c->fim - c->o)) return 0;
  *d = c->p + c->o + h; *n = (long)(t - (unsigned long long)h); c->o += (long)t;
  return 1;
}
static const unsigned char *filho(const unsigned char *p, long n, const char *quer, long *tam) {
  Cx c = { p, 0, n }; char t[5]; const unsigned char *d; long m;
  while (caixa(&c, t, &d, &m)) if (!memcmp(t, quer, 4)) { *tam = m; return d; }
  return NULL;
}

typedef struct {
  int vazio, wvtt;
  unsigned long escala;
  const unsigned char *stts, *stsz, *stsc, *stco, *ctts;
  long nStts, nStsz, nStsc, nStco, nCtts;
  int co64, vCtts;
  double desloc;
} Trk;

// 1 se `trak` e uma faixa de legenda de TEXTO que sabemos ler.
static int lerTrak(const unsigned char *p, long n, unsigned long escalaFilme, Trk *t) {
  long m, k, ne; const unsigned char *x, *mdia, *stbl, *e; char codec[5];
  memset(t, 0, sizeof *t);
  if (!(mdia = filho(p, n, "mdia", &k))) return 0;
  if (!(x = filho(mdia, k, "hdlr", &m)) || m < 12) return 0;
  if (memcmp(x + 8, "text", 4) && memcmp(x + 8, "sbtl", 4) && memcmp(x + 8, "subt", 4)) return 0;
  if (!(x = filho(mdia, k, "mdhd", &m)) || m < 24) return 0;
  t->escala = be32(x + (x[0] == 1 ? 20 : 12));
  if (!t->escala) return 0;
  {
    long mi; const unsigned char *minf = filho(mdia, k, "minf", &mi);
    if (!minf || !(stbl = filho(minf, mi, "stbl", &k))) return 0;
  }
  if (!(x = filho(stbl, k, "stsd", &m)) || m < 16) return 0;
  e = x + 8; ne = (long)be32(e);
  if (ne < 16 || ne > m - 8) return 0;
  memcpy(codec, e + 4, 4); codec[4] = 0;
  if (!strcmp(codec, "tx3g") || !strcmp(codec, "text")) t->vazio = 2;   // so o comprimento, zero
  else if (!strcmp(codec, "wvtt")) { t->vazio = 8; t->wvtt = 1; }       // so a caixa vtte
  else return 0;                                                          // stpp (TTML), c608...
  if (!(t->stts = filho(stbl, k, "stts", &t->nStts)) || t->nStts < 8) return 0;
  if (!(t->stsz = filho(stbl, k, "stsz", &t->nStsz)) || t->nStsz < 12) return 0;
  if (!(t->stsc = filho(stbl, k, "stsc", &t->nStsc)) || t->nStsc < 8) return 0;
  if ((t->stco = filho(stbl, k, "stco", &t->nStco)) && t->nStco >= 8) t->co64 = 0;
  else if ((t->stco = filho(stbl, k, "co64", &t->nStco)) && t->nStco >= 8) t->co64 = 1;
  else return 0;
  if ((t->ctts = filho(stbl, k, "ctts", &t->nCtts)) && t->nCtts >= 8) t->vCtts = t->ctts[0];
  else t->ctts = NULL;
  // Lista de edicao: edicao vazia empurra; a primeira de midia diz de onde comeca (como o legref).
  if ((x = filho(p, n, "edts", &m)) && (x = filho(x, m, "elst", &m)) && m >= 8) {
    int v1 = x[0] == 1; long cont = (long)be32(x + 4), tam = v1 ? 20 : 12, i;
    for (i = 0; i < cont && 8 + (i + 1) * tam <= m; i++) {
      const unsigned char *q = x + 8 + i * tam;
      double seg = (double)(v1 ? be64(q) : be32(q));
      long long mt = v1 ? (long long)be64(q + 8) : (long long)(int)be32(q + 4);
      if (mt == -1) { if (escalaFilme) t->desloc += seg / escalaFilme; continue; }
      t->desloc -= (double)mt / t->escala; break;
    }
  }
  return 1;
}

static int cmpFala(const void *a, const void *b) {
  const Fala *x = a, *y = b;
  return x->ini < y->ini ? -1 : x->ini > y->ini ? 1 : 0;
}

// Tabela de amostras -> falas (so as com texto). -1 = tabela inconsistente; -2 = falas demais.
static int montarFalas(const Trk *t, Fala **saida) {
  unsigned long tamFixo = be32(t->stsz + 4), n = be32(t->stsz + 8);
  unsigned long nStts = be32(t->stts + 4), nCtts = t->ctts ? be32(t->ctts + 4) : 0;
  unsigned long nStsc = be32(t->stsc + 4), nChunks = be32(t->stco + 4);
  unsigned long s = 0, e = 0, resta, ce = 0, cresta = 0, ch, sc = 0;
  unsigned long long dts = 0; long long co = 0; int k = 0, cap = 0; Fala *v = NULL;
  *saida = NULL;
  if (!tamFixo && (long)(12 + 4 * (unsigned long long)n) > t->nStsz) return -1;
  if ((long)(8 + 8 * (unsigned long long)nStts) > t->nStts) return -1;
  if ((long)(8 + 12 * (unsigned long long)nStsc) > t->nStsc || !nStsc) return -1;
  if ((long)(8 + (t->co64 ? 8 : 4) * (unsigned long long)nChunks) > t->nStco) return -1;
  if (t->ctts && (long)(8 + 8 * (unsigned long long)nCtts) > t->nCtts) return -1;
  resta = nStts ? be32(t->stts + 8) : 0;
  if (nCtts) { cresta = be32(t->ctts + 8); co = t->vCtts ? (long long)(int)be32(t->ctts + 12) : (long long)be32(t->ctts + 12); }
  for (ch = 1; ch <= nChunks && s < n; ch++) {
    unsigned long porChunk, j;
    unsigned long long off = t->co64 ? be64(t->stco + 8 + 8 * (ch - 1)) : be32(t->stco + 8 + 4 * (ch - 1));
    // Entrada do stsc vigente para este chunk.
    while (sc + 1 < nStsc && be32(t->stsc + 8 + 12 * (sc + 1)) <= ch) sc++;
    porChunk = be32(t->stsc + 8 + 12 * sc + 4);
    for (j = 0; j < porChunk && s < n; j++, s++) {
      unsigned long delta, tam = tamFixo ? tamFixo : be32(t->stsz + 12 + 4 * s);
      while (!resta && ++e < nStts) resta = be32(t->stts + 8 + 8 * e);
      if (e >= nStts) { free(v); return -1; }
      delta = be32(t->stts + 12 + 8 * e); resta--;
      if (nCtts) {
        while (!cresta && ++ce < nCtts) {
          cresta = be32(t->ctts + 8 + 8 * ce);
          co = t->vCtts ? (long long)(int)be32(t->ctts + 12 + 8 * ce) : (long long)be32(t->ctts + 12 + 8 * ce);
        }
        if (cresta) cresta--;
      }
      if (tam > (unsigned long)t->vazio && tam <= (unsigned long)ML_AMOSTRA_MAX && delta > 0) {
        if (k == cap) {
          Fala *nv;
          if (cap >= ML_FALAS_MAX) { free(v); return -2; }
          cap = cap ? cap * 2 : 256; nv = realloc(v, (size_t)cap * sizeof *v);
          if (!nv) { free(v); return -2; }
          v = nv;
        }
        memset(&v[k], 0, sizeof v[k]);
        v[k].ini = ((double)dts + (double)co) / t->escala + t->desloc;
        v[k].fim = v[k].ini + (double)delta / t->escala;
        v[k].off = (long long)off; v[k].tam = (long)tam;
        k++;
      }
      dts += delta; off += tam;
    }
  }
  if (k) qsort(v, (size_t)k, sizeof *v, cmpFala);
  *saida = v;
  return k;
}

// --- TEXTO ----------------------------------------------------------------------
typedef struct { char *s; size_t n, cap; int falhou; } Str;
static void sAdd(Str *b, const char *p, size_t n) {
  if (b->falhou) return;
  if (b->n + n + 1 > b->cap) {
    size_t nc = b->cap ? b->cap : 1024; char *ns;
    while (nc < b->n + n + 1) nc *= 2;
    if (!(ns = realloc(b->s, nc))) { b->falhou = 1; return; }
    b->s = ns; b->cap = nc;
  }
  memcpy(b->s + b->n, p, n); b->n += n; b->s[b->n] = 0;
}
static void sCp(Str *b, unsigned long cp) {
  char u[4]; size_t n;
  if (cp < 0x80) { u[0] = (char)cp; n = 1; }
  else if (cp < 0x800) { u[0] = (char)(0xC0 | (cp >> 6)); u[1] = (char)(0x80 | (cp & 63)); n = 2; }
  else if (cp < 0x10000) { u[0] = (char)(0xE0 | (cp >> 12)); u[1] = (char)(0x80 | ((cp >> 6) & 63)); u[2] = (char)(0x80 | (cp & 63)); n = 3; }
  else { u[0] = (char)(0xF0 | (cp >> 18)); u[1] = (char)(0x80 | ((cp >> 12) & 63)); u[2] = (char)(0x80 | ((cp >> 6) & 63)); u[3] = (char)(0x80 | (cp & 63)); n = 4; }
  sAdd(b, u, n);
}
// Texto UTF-8 limpo: sem \r, sem linhas em branco no meio (quebrariam o SubRip), aparado.
static char *limpar(Str *b) {
  char *s = b->s, *o; size_t i, j = 0;
  if (!s) return NULL;
  for (i = 0; s[i]; i++) {
    if (s[i] == '\r') continue;
    if (s[i] == '\n' && (j == 0 || s[j - 1] == '\n')) continue;
    s[j++] = s[i];
  }
  while (j && (s[j - 1] == '\n' || s[j - 1] == ' ' || s[j - 1] == '\t')) j--;
  s[j] = 0;
  if (!j) { free(s); return NULL; }
  o = s; b->s = NULL;
  return o;
}
static char *decodificar(const Trk *t, const unsigned char *b, long n) {
  Str o = { 0 };
  if (t->wvtt) {
    Cx c = { b, 0, n }; char ty[5]; const unsigned char *d; long m;
    while (caixa(&c, ty, &d, &m)) {
      long pm; const unsigned char *pl;
      if (memcmp(ty, "vttc", 4)) continue;
      if ((pl = filho(d, m, "payl", &pm)) && pm > 0) { if (o.n) sAdd(&o, "\n", 1); sAdd(&o, (const char *)pl, (size_t)pm); }
    }
  } else {
    long len;
    if (n < 2) return NULL;
    len = (long)((b[0] << 8) | b[1]);
    if (len > n - 2) len = n - 2;
    if (len >= 2 && b[2] == 0xFE && b[3] == 0xFF) {   // UTF-16BE com BOM
      long i;
      for (i = 4; i + 1 < 2 + len; i += 2) {
        unsigned long u = ((unsigned long)b[i] << 8) | b[i + 1];
        if (u >= 0xD800 && u < 0xDC00 && i + 3 < 2 + len) {
          unsigned long l = ((unsigned long)b[i + 2] << 8) | b[i + 3];
          if (l >= 0xDC00 && l < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00); i += 2; }
        }
        sCp(&o, u);
      }
    } else if (len > 0) {
      sAdd(&o, (const char *)b + 2, (size_t)len);
    }
  }
  if (o.falhou) { free(o.s); return NULL; }
  return limpar(&o);
}

static void tempoSrt(Str *b, double seg) {
  char t[32]; long long ms = (long long)(seg * 1000.0 + 0.5);
  if (ms < 0) ms = 0;
  snprintf(t, sizeof t, "%02lld:%02lld:%02lld,%03lld", ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60, ms % 1000);
  sAdd(b, t, strlen(t));
}
static char *montarSrt(const Ctx *c, int *nFalas) {
  Str b = { 0 }; int i, k = 0; char num[24];
  for (i = 0; i < c->n; i++) {
    const Fala *f = &c->f[i];
    if (!f->lida || !f->txt) continue;
    snprintf(num, sizeof num, "%d\n", ++k); sAdd(&b, num, strlen(num));
    tempoSrt(&b, f->ini); sAdd(&b, " --> ", 5); tempoSrt(&b, f->fim); sAdd(&b, "\n", 1);
    sAdd(&b, f->txt, strlen(f->txt)); sAdd(&b, "\n\n", 2);
  }
  *nFalas = k;
  if (b.falhou || !k) { free(b.s); return NULL; }
  return b.s;
}
// 1 = entregue (ou nada novo); 0 = a legenda mudou de dono: o fio deve sair.
static int entregar(Ctx *c) {
  int n = 0, ok; char *corpo = montarSrt(c, &n);
  if (!corpo) return 1;
  if (!c->entregas) {
    unsigned g = legenda_geracao() == c->legG ? legenda_definir_corpo_se(corpo, c->legG) : 0;
    ok = g != 0; if (ok) c->legG = g;
  } else ok = legenda_atualizar_corpo_se(corpo, c->legG);
  free(corpo);
  if (ok) c->entregas++;
  return ok;
}

// --- O FIO ----------------------------------------------------------------------
static int acharMoov(Ctx *c, unsigned char **saida, long *nSaida, int *nogo) {
  long tam = 0; long long pos = 0; int i; unsigned char *cab = ler(c, 0, ML_CABECA, &tam, nogo);
  *saida = NULL; *nSaida = 0;
  if (!cab) return 0;
  if (tam < 8 || (memcmp(cab + 4, "ftyp", 4) && memcmp(cab + 4, "moov", 4) && memcmp(cab + 4, "mdat", 4) &&
                  memcmp(cab + 4, "free", 4) && memcmp(cab + 4, "wide", 4) && memcmp(cab + 4, "skip", 4))) {
    free(cab); *nogo = MP4LEG_NOGO_NAO_MP4; return 0;
  }
  for (i = 0; i < ML_CAIXAS; i++) {
    unsigned char h[16]; unsigned long long t; long hdr = 8;
    if (pos + 16 <= tam) memcpy(h, cab + pos, 16);
    else {
      long n = 0; unsigned char *lido = ler(c, pos, 16, &n, nogo);
      if (!lido) { free(cab); if (!*nogo && vivo(c)) *nogo = MP4LEG_NOGO_SEM_INDICE; return 0; }
      if (n < 8) { free(lido); free(cab); *nogo = MP4LEG_NOGO_SEM_INDICE; return 0; }
      memset(h, 0, sizeof h); memcpy(h, lido, (size_t)(n < 16 ? n : 16)); free(lido);
    }
    t = be32(h);
    if (t == 1) { t = be64(h + 8); hdr = 16; }
    if (t < (unsigned long long)hdr || !memcmp(h + 4, "moof", 4)) break;   // 0 = ate o fim; moof = fragmentado
    if (!memcmp(h + 4, "moov", 4)) {
      long nMoov;
      if (t - (unsigned long long)hdr > (unsigned long long)ML_MOOV_MAX) break;
      nMoov = (long)(t - (unsigned long long)hdr);
      if (pos + (long long)t <= tam) {
        if (!(*saida = malloc((size_t)nMoov + 1))) break;
        memcpy(*saida, cab + pos + hdr, (size_t)nMoov);
      } else {
        long n2 = 0; *saida = ler(c, pos + hdr, nMoov, &n2, nogo);
        if (!*saida) { free(cab); return 0; }
        if (n2 < nMoov) { free(*saida); *saida = NULL; break; }
      }
      *nSaida = nMoov; free(cab); return 1;
    }
    pos += (long long)t;
  }
  free(cab);
  if (!*nogo) *nogo = MP4LEG_NOGO_SEM_INDICE;
  return 0;
}

static void colher(Ctx *c, int *nogo) {
  unsigned char *moov = NULL; long nMoov = 0; Trk t, escolhida; int achou = 0, ord = 0, i;
  unsigned long escalaFilme = 0; int k; long novas = 0; struct timespec ultEntrega; int temEntrega = 0;
  if (!acharMoov(c, &moov, &nMoov, nogo)) return;
  {
    Cx cx = { moov, 0, nMoov }; char ty[5]; const unsigned char *d; long m;
    while (caixa(&cx, ty, &d, &m)) {
      if (!memcmp(ty, "mvex", 4)) { free(moov); *nogo = MP4LEG_NOGO_SEM_INDICE; return; }   // fragmentado
      if (!memcmp(ty, "mvhd", 4) && m >= 24) escalaFilme = be32(d + (d[0] == 1 ? 20 : 12));
    }
    cx.o = 0;
    while (!achou && caixa(&cx, ty, &d, &m))
      if (!memcmp(ty, "trak", 4) && lerTrak(d, m, escalaFilme, &t)) {
        if (ord == c->ordinal) { escolhida = t; achou = 1; }
        ord++;
      }
  }
  if (!achou) { free(moov); *nogo = MP4LEG_NOGO_FAIXA; return; }
  k = montarFalas(&escolhida, &c->f);
  free(moov);   // as falas ja guardam offset/tamanho; o moov nao e mais preciso
  if (k < 0) { *nogo = MP4LEG_NOGO_SEM_INDICE; return; }
  c->n = k;
  pthread_mutex_lock(&trava); if (geracaoFio == c->g) { nTotal = k; estado = MP4LEG_COLHENDO; } pthread_mutex_unlock(&trava);
  fprintf(stderr, "[mp4leg] track ordinal=%d codec=%s cues=%d\n", c->ordinal, escolhida.wvtt ? "wvtt" : "tx3g", k);
  if (!k) { *nogo = MP4LEG_NOGO_FAIXA; return; }

  for (;;) {
    double pos = lerPos(); int ini = -1, fimG, j, todas = 1; long long lo, hi; long tam = 0; unsigned char *b;
    if (!vivo(c)) return;
    if (pos < 0) pos = 0;
    // Primeira fala nao colhida dentro da janela [pos - atras, pos + frente].
    for (i = 0; i < c->n; i++) {
      if (c->f[i].lida) continue;
      todas = 0;
      if (c->f[i].fim < pos - ML_ATRAS_SEG) continue;
      if (c->f[i].ini > pos + ML_FRENTE_SEG) break;
      ini = i; break;
    }
    if (todas) {
      if (novas && !entregar(c)) return;
      definirEstado(c, MP4LEG_COMPLETO);
      fprintf(stderr, "[mp4leg] complete cues=%d requests=%ld\n", c->n, c->pedidos);
      return;
    }
    if (ini < 0) {
      // Janela inteira colhida: entrega o que veio e espera o playhead andar.
      if (novas) { if (!entregar(c)) return; novas = 0; clock_gettime(CLOCK_MONOTONIC, &ultEntrega); temEntrega = 1; }
      if (esperarMs(c, 250)) return;
      continue;
    }
    // Junta as falas seguintes que estao perto no arquivo num Range so.
    lo = c->f[ini].off; hi = c->f[ini].off + c->f[ini].tam; fimG = ini;
    for (j = ini + 1; j < c->n && j - ini < ML_JUNTAR_MAX; j++) {
      const Fala *f = &c->f[j];
      if (f->lida) continue;
      if (f->ini > pos + ML_FRENTE_SEG) break;
      if (f->off < lo || f->off + f->tam - lo > ML_JUNTAR_BYTES) break;
      if (f->off + f->tam > hi) hi = f->off + f->tam;
      fimG = j;
    }
    b = ler(c, lo, (long)(hi - lo), &tam, nogo);
    if (!b) return;
    for (j = ini; j <= fimG; j++) {
      Fala *f = &c->f[j];
      if (f->lida || f->off < lo || f->off + f->tam > lo + tam) continue;
      f->txt = decodificar(&escolhida, b + (f->off - lo), f->tam);
      f->lida = 1; novas++;
    }
    free(b);
    {
      int col = 0;
      for (j = 0; j < c->n; j++) col += c->f[j].lida;
      pthread_mutex_lock(&trava); if (geracaoFio == c->g) nColhidas = col; pthread_mutex_unlock(&trava);
    }
    // A primeira fala vai na hora; depois, no maximo uma reentrega por segundo.
    if (novas && (!temEntrega || msDesde(&ultEntrega) >= ML_ENTREGA_MS)) {
      if (!entregar(c)) return;
      novas = 0; clock_gettime(CLOCK_MONOTONIC, &ultEntrega); temEntrega = 1;
    }
  }
}

static void *fio(void *u) {
  Ctx *c = u; int nogo = 0, i;
  colher(c, &nogo);
  if (nogo && vivo(c)) {
    fprintf(stderr, "[mp4leg] no-go state=%d requests=%ld\n", nogo, c->pedidos);
    definirEstado(c, nogo);
  }
  for (i = 0; i < c->n; i++) free(c->f[i].txt);
  free(c->f); free(c);
  return NULL;
}

void mp4leg_iniciar(const char *url, const char *cabecalhos, int ordinalTexto) {
  Ctx *c; pthread_t t; pthread_attr_t at;
  if (!url || !*url || ordinalTexto < 0) return;
  if (!(c = calloc(1, sizeof *c))) return;
  snprintf(c->url, sizeof c->url, "%s", url);
  snprintf(c->cabs, sizeof c->cabs, "%s", cabecalhos ? cabecalhos : "");
  c->ordinal = ordinalTexto;
  c->legG = legenda_geracao();
  pthread_mutex_lock(&trava);
  c->g = ++geracaoFio;
  estado = MP4LEG_PREPARANDO; nColhidas = nTotal = 0; nPedidos = 0;
  pthread_cond_broadcast(&sinal);
  pthread_mutex_unlock(&trava);
  pthread_attr_init(&at);
  pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
  if (pthread_create(&t, &at, fio, c)) {
    pthread_mutex_lock(&trava); if (geracaoFio == c->g) estado = MP4LEG_NOGO_SEM_INDICE; pthread_mutex_unlock(&trava);
    free(c);
  }
  pthread_attr_destroy(&at);
}

void mp4leg_passo(double posSeg) {
  pthread_mutex_lock(&trava);
  if (posAtual < 0 || posSeg - posAtual > 0.5 || posAtual - posSeg > 0.5) {
    posAtual = posSeg; pthread_cond_broadcast(&sinal);
  }
  pthread_mutex_unlock(&trava);
}

void mp4leg_parar(void) {
  pthread_mutex_lock(&trava);
  if (estado != MP4LEG_OCIOSO) { geracaoFio++; estado = MP4LEG_OCIOSO; posAtual = -1.0; pthread_cond_broadcast(&sinal); }
  pthread_mutex_unlock(&trava);
}

int mp4leg_estado(void) {
  int e; pthread_mutex_lock(&trava); e = estado; pthread_mutex_unlock(&trava); return e;
}
int mp4leg_ativo(void) {
  int e = mp4leg_estado();
  return e != MP4LEG_OCIOSO && e < MP4LEG_NOGO;
}
void mp4leg_estatisticas(int *colhidas, int *total, long *pedidos) {
  pthread_mutex_lock(&trava);
  if (colhidas) *colhidas = nColhidas;
  if (total) *total = nTotal;
  if (pedidos) *pedidos = nPedidos;
  pthread_mutex_unlock(&trava);
}

#else   // fora da LG: o player entrega o texto (ou a faixa nao existe)

void mp4leg_iniciar(const char *url, const char *cabecalhos, int ordinalTexto) { (void)url; (void)cabecalhos; (void)ordinalTexto; }
void mp4leg_passo(double posSeg) { (void)posSeg; }
void mp4leg_parar(void) {}
int  mp4leg_estado(void) { return MP4LEG_OCIOSO; }
int  mp4leg_ativo(void) { return 0; }
void mp4leg_estatisticas(int *colhidas, int *total, long *pedidos) {
  if (colhidas) *colhidas = 0;
  if (total) *total = 0;
  if (pedidos) *pedidos = 0;
}

#endif
