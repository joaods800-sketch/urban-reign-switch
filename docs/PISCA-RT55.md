# Rt55 — tudo numa build (base rt54)

Base rt54 (`cf05915`): João 26/12/2026 "Pisca melhorou,
missão 2 ainda não foi, quit não testei"; log
`urban__11__0_hccu.log` gate OK, pacing med73/max114
(janelas combate wall med2538ms/30 presents, seed116 +
rb328 (merge216 dentro) + submit152 + wait106 por janela).
Identificador `id=rt55-tudo-combinada` em GS-PRESENT,
GS-LOGFULL e GS-RT55 barrier. Correção NÃO declarada.

## Pisca resíduo numerado

1. Transform x inexato (sx=2/640): sx=2/1024 + viewport
   1024×512 (RT já é 1024×512), pixel GS exato.
2. UV epsilon global +1/128 deslocava amostragem inteira:
   snap seletivo só a <1/64 da fronteira inteira.
3. Region/scissor do draw +1px dentro do scissor guest.
4. DATE (TEST bit14) fora do seg: batch recusado contado
   p/ replay CPU exato (`rt55all_win date seen/refused`).
Mantidos HUD cap128, blend/atest replay, flush ordenado,
Z efetivo, bias128+slope, fill1/16, held12, crop4.

## Missão 2/quit numerado

Log rt54: hang flagB limpa sem produtor, ABA=0 AC9=0
AB9=127, quit sem chegar ao host. Correção de leitura:
aba_age/ac9_trans eram amostragem 1×/present phase-locked
ao vsync (aliasing: 1192 sets amostrados vs 2334 exatos);
renomeados `rt55diag(aba_age_sampled_s/ac9_trans_sampled)`.
Nenhum valor artificial escrito em ABA. Causas restantes
nomeadas p/ próxima se hang igual: interrupção GS perdida
no dispatch, fila SIGNAL/FINISH sem rede, GifArbiter
reordenando paths, continuação GIFtag global, VIF FLUSH
no-op, DMA chain CALL overflow, IOP em lote, CD síncrono.

## Ms numerado (meta 33, não prometido)

1. Seed bbox inteiro: subrect exato = união run_subs+1px,
   gap do bbox fora de valid/dirty (`gap_px` prova ganho),
   seed cor/depth mantidos.
2. Vai-e-volta restante seed+rb ~444ms/janela combate,
   barrier-touch/subtract e replay blend: arquitetural,
   proteções visuais mantidas.
Gate pacing: `check_rt55_log.py` reporta pacing_med/max
janela>=900 mesma cena/clocks vs rt54 med73/max114.

## Gate

`tools/check_rt55_log.py`: identificador, rejeita rt54 e
anteriores, proteções rt54 (blend replay janela, bias,
barrier, snapd=0, mat_fail=0, hudrefresh, view held),
`rt55all_win` xform/uv_total/exact>0 em janela com blend,
date refused==seen, pacing presente. Log rt54 real
rejeitado nomeado.
