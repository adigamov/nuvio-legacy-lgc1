// Ver cwpergunta.h.
#include "cwpergunta.h"
#include "gfx.h"
#include "text.h"
#include "botoes.h"
#include "escala.h"
#include <stdio.h>
#include <string.h>

static int aberta, foco, resultado, nOp;
static char linha1[200], linha2[200], rot[CWP_MAX][128], ico[CWP_MAX][32];
static Uint32 abertaEm;

void cwpergunta_abrir(const char *l1, const char *l2, const char *const *rotulos,
                      const char *const *icones, int n, int padrao) {
  int i;
  if (n < 1) return;
  if (n > CWP_MAX) n = CWP_MAX;
  snprintf(linha1, sizeof linha1, "%s", l1 ? l1 : "");
  snprintf(linha2, sizeof linha2, "%s", l2 ? l2 : "");
  for (i = 0; i < n; i++) {
    snprintf(rot[i], sizeof rot[i], "%s", rotulos[i] ? rotulos[i] : "");
    snprintf(ico[i], sizeof ico[i], "%s", icones && icones[i] ? icones[i] : "pl_play-f");
  }
  nOp = n;
  foco = padrao >= 0 && padrao < n ? padrao : 0;
  aberta = 1; resultado = CWP_NADA;
  abertaEm = SDL_GetTicks();
  printf("[ep] pergunta: \"%s\" com %d escolhas (padrao %d)\n", linha1, n, foco + 1);
  for (i = 0; i < n; i++) printf("[ep]   %d. %s\n", i + 1, rot[i]);
  fflush(stdout);
}
int cwpergunta_aberta(void) { return aberta; }
int cwpergunta_resultado(void) { int r = resultado; resultado = CWP_NADA; return r; }

static void fechar(int r) {
  aberta = 0; resultado = r;
  if (r > 0) printf("[ep] pergunta: escolhido %d. %s\n", r, rot[r - 1]);
  else printf("[ep] pergunta: cancelada\n");
  fflush(stdout);
}

int cwpergunta_evento(const SDL_Event *ev) {
  if (!aberta) return 0;
  if (ev->type == SDL_KEYDOWN) {
    SDL_Keycode k = ev->key.keysym.sym;
    if (k == SDLK_UP || k == SDLK_LEFT) { if (foco > 0) foco--; }
    else if (k == SDLK_DOWN || k == SDLK_RIGHT) { if (foco < nOp - 1) foco++; }
    else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) {
      // O OK que abriu a pergunta ainda pode chegar repetido: meio segundo de folga.
      if (SDL_GetTicks() - abertaEm >= 400u) fechar(foco + 1);
    } else if (k == SDLK_ESCAPE || k == SDLK_AC_BACK || k == SDLK_BACKSPACE) fechar(CWP_CANCELAR);
    return 1;
  }
  // Teclas soltas, ponteiro e roda tambem sao da pergunta enquanto ela esta de pe.
  return ev->type == SDL_KEYUP || ev->type == SDL_MOUSEBUTTONDOWN || ev->type == SDL_MOUSEBUTTONUP ||
         ev->type == SDL_MOUSEWHEEL;
}

void cwpergunta_desenhar(Uint32 agora) {
  const float bh = 64.0f, gap = 14.0f, w = 980.0f;
  float h, x, y, by, topo;
  int i;
  (void)agora;
  if (!aberta) return;
  {
    TxtLinha t1 = txt_linha(TXT_ILHA_PERGUNTA, linha1, 243, 242, 239, 255);
    TxtLinha t2 = txt_linha_corta(TXT_ILHA_TEXTO, linha2, 170, 170, 172, 255, w - 80.0f);
    topo = 36.0f + (float)t1.h + 10.0f + (float)t2.h + 30.0f;
    h = topo + nOp * bh + (nOp - 1) * gap + 40.0f;
    x = (NV_TELA_W - w) * 0.5f; y = (NV_TELA_H - h) * 0.5f;
    gfx_cor((GfxRect){ 0, 0, NV_TELA_W, NV_TELA_H }, 0.0f, 0, 0, 0, 0.55f);
    gfx_cor((GfxRect){ x, y, w, h }, 0.08f, 0.09f, 0.09f, 0.11f, 0.96f);
    txt_desenhar_alpha(t1, x + 40.0f, y + 36.0f, 1.0f);
    txt_desenhar_alpha(t2, x + 40.0f, y + 36.0f + (float)t1.h + 10.0f, 1.0f);
  }
  by = y + topo;
  for (i = 0; i < nOp; i++, by += bh + gap)
    botao_pilula((GfxRect){ x + 40.0f, by, w - 80.0f, bh }, rot[i], ico[i],
                 foco == i ? 1.0f : 0.0f, i == 0, 0, 1.0f);
}
