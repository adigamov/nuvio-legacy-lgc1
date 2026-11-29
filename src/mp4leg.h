// Legenda de TEXTO EMBUTIDA num MP4/MOV (tx3g / mov_text, QuickTime text,
// wvtt), colhida por HTTP Range e entregue ao overlay do app.
//
// POR QUE EXISTE. Na LG o app so desenha a legenda embutida que vem de MKV
// (mkvass). Num MP4 a faixa de texto ia para o pipeline da TV, que a LISTA mas
// nao a desenha (LG C1/webOS 6: escolher "Ingles" num MP4 nao mostra nada). O
// legref.c ja lia o indice do MP4, mas so os TEMPOS (para o AutoSync).
//
// COMO. Le so o `moov` (as caixas de topo sao puladas pelo tamanho), monta a
// tabela de amostras da faixa (stts/ctts/stsz/stsc/stco|co64 e a lista de
// edicao) e colhe o TEXTO das amostras A FRENTE DO PLAYHEAD, uma janela por
// vez, com teto de pedidos por segundo — os proxies de addon (AIOStreams)
// respondem 429 a rajadas de Ranges pequenos. Amostras vazias (o intervalo
// entre falas) nao geram pedido. O corpo vai ao overlay como SubRip, pelo
// mesmo legenda_definir_corpo_se / legenda_atualizar_corpo_se do mkvass.
//
// Fora da LG o modulo existe so como esboco (nada a fazer: o .tpk e o Android
// recebem texto do proprio player).
#ifndef NV_MP4LEG_H
#define NV_MP4LEG_H

enum {
  MP4LEG_OCIOSO = 0,
  MP4LEG_PREPARANDO,     // lendo o moov
  MP4LEG_COLHENDO,       // indice pronto, colhendo a frente do playhead
  MP4LEG_COMPLETO,       // todas as falas entregues
  MP4LEG_NOGO = 10,      // terminal: a faixa volta a TV
  MP4LEG_NOGO_NAO_MP4 = 10,
  MP4LEG_NOGO_SEM_RANGE,
  MP4LEG_NOGO_SEM_INDICE,  // sem moov, MP4 fragmentado, tabela inconsistente
  MP4LEG_NOGO_FAIXA,       // nao ha a faixa de texto pedida
  MP4LEG_NOGO_HTTP         // o servidor recusou de vez (404/410/401/403)
};

// Comeca a colher a faixa de texto `ordinalTexto` (0 = a primeira faixa de
// legenda de texto do arquivo, na ordem dos `trak`) de `url`, em fio proprio,
// mandando `cabecalhos` ("Nome: valor" por linha; NULL = nenhum) em cada Range.
// Substitui qualquer colheita anterior. Nao bloqueia.
void mp4leg_iniciar(const char *url, const char *cabecalhos, int ordinalTexto);
// Uma vez por quadro com a posicao do player: move a janela de colheita.
void mp4leg_passo(double posSeg);
// Para a colheita. Nao bloqueia: o fio termina sozinho.
void mp4leg_parar(void);
int  mp4leg_estado(void);
// 1 enquanto ha colheita pedida (de iniciar ate parar/no-go).
int  mp4leg_ativo(void);
// Falas colhidas e total de falas da faixa (para log/diagnostico).
void mp4leg_estatisticas(int *colhidas, int *total, long *pedidos);

#endif
