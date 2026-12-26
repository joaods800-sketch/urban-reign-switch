# Pisca rt32 — snapblack exibe held (experimento declarado)

Base: HEAD 6e3c228 (rt31 mergeada). Veredito do João na rt31:
áreas piscando continuam. Log `urban__48__1_0en4.log`.
**Resolvido NÃO declarado sem tela do João** (mesmo clock/cena)
+ gate `tools/check_rt32_log.py`. Revisão GPT fica com o pai.
HUD intocado, VRAM única, fallback preservado, sem GPL novo.

## Linha do tempo da falha (log 0en4, janelas de 30 presents)

| presents | t (s) | fato no log |
|---|---|---|
| 30–840 | 1,9–44,8 | direct ~0, prepare_fail ~27/janela (skip_incomplete 765 cum): era fallback/menu, held nunca armado (snap=0), stale nosnap 0–3 esporádico |
| 870 | 47,7 | direct 30/30 liga, held/snap funcionando (draw16/complete14/held16/snap14, stale0); huddrop 1260 (classe1=973, classe2=340, **classe0=0**), hudpend=116 |
| 900 | 50,6 | direct 30/30, stale0; huddrop 1081 (classe0=0) |
| 930 | 53,8 | prepare_fail2+gated2 em rajada, grace2/graceinv2, **stale nosnap=8**, snapblack=1, huddrop 555 (classe0=0) |
| 960 | 57,4 | prepare_fail4+gated3, grace cum 5/4, **stale nosnap=5 + exp=3**, epochmis inv=2 |
| 990–1320 | 60,2–96,0 | direct 30/30, stale0, snapblack0, huddrop0: trecho limpo |
| 1350 | 99,6 | snapblack=1, stale0 |
| 1380 | 103,5 | snapblack=1, **stale exp=2** (snap12/complete13) |
| 1410 | 106,7 | **snapblack=5, stale exp=9**, snap só 3 de complete8, draw22 |
| 1440–2850 | 107,4–137,2 | cena parada/quit travou (outra equipe): draw30/complete0, stale exp=30/janela, drawstreak até 1445 — **não é o mecanismo do pisca**, gate conta como janela congelada nomeada |

Gate rt31 no 0en4: FAIL, 3 janelas pesadas com pisca
(930 nosnap8, 960 nosnap5, 1410 snapblack5).

## Causa comprovada / provável / sintoma / consequência

**Comprovada (código + log) — snapblack exibia o preto:**
a rejeição anti-preto (`gpu_snapshot_black_reject` /
`gpu_snapshot_cell_black_reject`) protegia a imagem held de
ser sobrescrita, mas o branch de rejeição em
`deko3d_sink.cpp` devolvia a view do RT vivo
(`rt_color_[slot_i]`) para o present — ou seja, o frame
preto/parcial rejeitado ia para a tela mesmo assim (flash de
área preta; 5 presents em 30 na janela 1410). E como o
snapshot rejeitado não renova a idade do held, o held expira
(idade > 6) e os presents de desenho seguintes caem em Live
parcial: stale exp 2@1380 → 9@1410. Consequência: áreas
piscando/preto que volta, exatamente o veredito do João.

**Provável (log, sem prova de tela por present) — rajada
não-direct fura a graça rt31:** em 930/960 prepare_fail+gated
vieram em rajada (4 e 7 na janela), grace/graceinv 5/5 cum:
a graça de 1 present isolado não cobre 2+ não-direct
consecutivos, o held invalida e o desenho mostra parcial
(nosnap 8+5). A graça rt31 não resolveu a tela. Este
mecanismo **não** é atacado na rt32 (uma mudança só); se a
tela ainda piscar na transição, é o próximo experimento
declarado (ex.: graça maior só com chave+idade, ou não
invalidar em prepare_fail sem fallback exibido — decisão com
log rt32 + tela).

**Sintoma, não causa provada — huddrop:** 1260/1081/555 nas
janelas 870/900/930 (entrada do combate), sempre classe1/2,
**classe0 (vida/especial) = 0 em todas as janelas**, e zero
de 960 em diante. É saturação do acumulador na transição,
com as barras preservadas por desenho (rt29). Mexer nisso
tocaria o HUD (intocado por ordem) e é mudança maior; fica
registrado, fora da rt32.

**Fora de escopo (outra equipe):** stale exp=30 de 1440 em
diante é cena parada/quit travado (complete=0), não pisca.

## Única mudança rt32 (experimento snapblack)

Present snapblack mostra o **held** em vez do RT preto,
quando: held válido + mesma chave (fbp/fbw/psm/w/h) + menos
de 6 snapblack seguidos desde o último snapshot aceito
(`gpu_snapblack_show_held`, teto
`kGpuSnapblackHeldMaxStreak=6` em `gpu_sink_plan.hpp`;
execução no branch de rejeição de `deko3d_sink.cpp`).
- Idade do held **não renova**: gate de desenho segue
  `kMaxAgePresents=6`; held velho expira igual.
- Teto de 6 seguidos: fade/cena preta legítima aparece
  depois do teto (Live contado), nunca congela para sempre.
- Chave divergente/sem held/teto: Live como antes, contado.
- Contadores novos `rt32snap=held/live` (cumulativo) e
  `rt32snap_win=held/live` (janela no GS-LOGFULL); labels
  rt32 (GS-PRESENT/GS-LOGFULL/GS-WATCHDOG/GS-STAGE,
  `rt32=grace/graceinv` mantido).
- HUD: nenhuma linha de HUD muda; acumulador adiado segue
  retido no snapblack (settle Failed existente), held já
  contém o HUD do snapshot.
- Fallback/VRAM: nenhum caminho novo de fallback, nenhuma
  cópia nova (só troca a view devolvida; fence do snapshot
  já esperada antes do branch).

Risco declarado: até 6 presents completos seguidos podem
mostrar o held anterior se a cena escurecer de verdade
(fade) — limitado pelo teto e pela idade; tela do João
decide se o flash preto some sem congelamento percebido.

## Matriz de regressão rt32

| Área | Dependência | Teste | Antes → depois esperado |
|---|---|---|---|
| Golden D1195719 | GS CPU | `golden_crc` ASan/UBSan | CRC idêntico |
| Snapblack | held/chave/streak | `test_rt32_pure` ASan/UBSan + gate sintético | 5 seguidos held, 7º Live, chave/sem-held Live |
| Held desenho | idade/chave/graça rt31 | `test_rt31_pure` + `test_rt32_pure` | idade>6 Live, graça intacta |
| HUD vida/especial | held/redraw (intocado) | gate huddrop0=0 + tela João | classe0 nunca despeja; sem piscar |
| Present/fallback | fence/acquire | gate direct_win/pacing + boot | apresenta sempre, fallback preservado |
| Framebuffer/DISPFB | chave direct | gate epochmis/stale/snaplive | sem preto Live >2/janela pesada |
| VRAM única | sink/present/atlas | log seed/rb/tex_kb gate | autoridade declarada, sem cópia nova |
| Congelado/quit | complete=0 (outra equipe) | gate sintético congelado | contado nomeado, fora do flicker |
| Missão2/loading | outra equipe | gate missão2 do pai | sem toque nesta branch |

## Provas e gate

- `test_gpu_sink_plan` ASan/UBSan rc0 (`rt32_pure` novo,
  `rt31_pure` preservado); `golden_crc` = D1195719.
- Gate `check_rt32_log.py`: sintético bom (snapblack5 held)
  rc0, sintético pisca (snaplive5+nosnap8) rc1, sintético
  congelado (complete0/exp30) rc0 com janela congelada
  nomeada, log 0en4 (rt31) rc1.
- Build rt32 só em `build/switch` da árvore recomp,
  `-Wformat -Werror=format`, archive fresco sem extrair
  membros de basename duplicado, relink libdeko3d
  não-debug, strings/hash no LICOES.
- **Não declarar resolvido sem tela**: próximo passo é
  revisão GPT (pai) → teste do João mesmo clock/cena →
  gate rt32 no log novo (snaplive≤2 e nosnap≤2 nas janelas
  pesadas com complete>0).
