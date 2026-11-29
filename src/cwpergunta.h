// "QUAL EPISODIO?" (dono, 29/11). Abrir um episodio ja visto, ou um anterior
// aos ja vistos, pergunta o que tocar: o proximo, o primeiro nao visto depois
// do escolhido, continuar de onde parou, retomar o escolhido ou ve-lo do
// comeco. Ate CWP_MAX escolhas, empilhadas; uma ja vem em foco.
#ifndef NV_CWPERGUNTA_H
#define NV_CWPERGUNTA_H
#include <SDL2/SDL.h>

#define CWP_MAX 5
enum { CWP_NADA = 0, CWP_CANCELAR = -1 };

// `linha1` a pergunta, `linha2` o titulo da serie. `rotulos`/`icones` com `n`
// escolhas; `padrao` a que nasce em foco (0..n-1).
void cwpergunta_abrir(const char *linha1, const char *linha2, const char *const *rotulos,
                      const char *const *icones, int n, int padrao);
int  cwpergunta_aberta(void);
// 1 = a tecla era da pergunta.
int  cwpergunta_evento(const SDL_Event *ev);
void cwpergunta_desenhar(Uint32 agora);
// A escolha feita, uma vez: 1..n (a posicao + 1), CWP_CANCELAR, ou CWP_NADA
// enquanto nao ha.
int  cwpergunta_resultado(void);

#endif
