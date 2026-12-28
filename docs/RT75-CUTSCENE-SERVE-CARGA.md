# rt75 frente C — cutscene serve na carga (gate_window)

Base: rt74 final `9c36869` (`rt74-tudo-combinada`), worktree
`urban-rt75-c-wt`, branch `rt75-c-cutscene`.
**NÃO entregue ao João. Sem Eden, sem NRO final nesta frente**
(integração). Sem NVDEC/GPL. Áudio, quit, HUD/pisca, missão 2,
supply MB (OFF) e kill-switch intocados.

## Causa provada (log real rt74 `urban__31__0_4csu.log`)

Sessão morreu na carga do filme pós-Capcom sem nunca servir:
feed só começou entre 11,0 s e 12,86 s; census 12,86 s com
`pics=6 win=3/5 seen_tot=5 clean_tot=3 serr_drop=2
shadow_drop=3 fed_kb=65 why=gate_window pushed=0 pres=0
serve=0`, último heartbeat 13,41 s, sem linha de crash. O
fix rt74 (guest_left pela chegada) nem chegou a ser
exercitado: a amostra de prova do rt73 (≥10 observados,
≥6 e ≥60% limpos) não fechava na carga — a sessão acabou
antes do 10º observado. `pics=6` com `seen=5` é snapshot do
census entre o stats do push e o drain do último frame,
não frame perdido.

## O que mudou

- `src/present/cutscene_ring.hpp` (puro, provado host):
  - Prova antecipada rt75: amostra **≥5 observados, ≥3
    limpos e ≥60% limpos**, frame corrente limpo (era
    ≥10/≥6). Pior ordem compatível com o census (C C C S S)
    prova no 6º (4/6); melhor (C S C S C) prova no 5º
    (3/5). Integridade dura inalterada em **todos** os
    observados (dims/hash/índice, serr inclusive, latch
    nomeado); serr nunca entra no ring (repeat cobre o
    PTS, sync/legenda sem deriva); tempestade serr segue
    latchando; histerese revoga <50% limpos sem latch
    (provado 3/5 + 2 serr = 3/7 revoga, guest volta L2).
  - `cutscene_planes_ok`: planos validados **antes** do
    hash/push. O hash amostrado lê `w*h`/`cw*ch`; dims lixo
    de sequence header ou plano curto do decoder liam fora
    do vetor no worker justamente na carga, e o gate só
    conferia dims depois do hash. Inválido = hash 0,
    observe latcha nomeado (`bad_dims`/`hash_degenerate`),
    nunca Push.
  - `cutscene_serr_delta` sem underflow (total do decoder
    reiniciando não vira serr fantasma) e
    `cutscene_feed_overflow` contando o chunk que entra
    (o cap rt68/70 só olhava a fila pré-append: DMA grande
    na carga estourava num append só).
- `ps2_ipu_native.cpp`:
  - `movie_on_frame`: valida planos antes do hash, serr
    delta seguro, cópia p/ o ring exatamente `ysz/csz/csz`
    (layout empacotado que o present lê; vetor com padding
    deslocaria U/V).
  - `ps2_movie_direct_poll`: slot com plano curto latcha
    `bad_dims` nomeado em vez de `why=serving` com pres
    congelado (poll já contou PresentNew e sem
    present_done o fence não anda).
  - Feed: cap conta fila + chunk; overflow segue latch
    `queue_overflow` nomeado, sem bloquear o guest.
  - Flags do filme com `call_once` (init era corrida
    present×worker×feed) e `g_movie_feed_dead` atômico
    (lido sem trava no `feed_wanted`).
  - Census ganha `rt75c=1` (mantém rt72c/rt73c/rt74c).
- `tools/check_rt75_cutscene_log.py`: exige census rt75c,
  `serve=1 proven=1 why=serving pushed>0 pres>0 closes=1`,
  `prove_at>=5`, janela ≥50%, `frame_age_ms` em [0,2000]
  servindo, pres crescendo. Rejeita o log rt74 real `4csu`,
  rt73 `1qd2`, rt72 `6qiw` e zero-census. Integração:
  trocar o componente C p/ este checker.
- `recomp/MANIFEST.sha256`: hashes dos 2 arquivos tocados.

Crash na carga, lado cutscene: o log não traz linha de
crash e o serve nunca ligou (present do ring é lazy, nem
inicializou) — a morte da sessão **não** é atribuível ao
present do filme. Os riscos reais do lado cutscene na
carga eram os acima (hash fora do vetor, append sem teto,
corrida de flags, pres congelado silencioso), todos
fechados com fallback nomeado. Se a sessão morreu por
outra frente (carga/gráfico/quit), segue p/ as frentes
A/B — aqui nada foi declarado corrigido sem tela/log/
gravação da mesma sessão.

## Simulação host (ritmo real do log)

`test_cutscene_ring`, ordem idêntica ao `movie_on_frame` +
poll 60 Hz, chegada 114 ms/pic (6 pics/684 ms do segmento
do log), mono com base grande:

```
rt75 log-4csu pior   prove_at=6 pushed=5 pres=5 rep=49
                     serr_drop=4 shadow_drop=3 first_idx=5
rt75 log-4csu melhor prove_at=5 pushed=5 pres=5 first_idx=4
rt73 pior-que-log    prove_at=6 pres=61 first_idx=5 (era 11/58/10)
rt74 log-1qd2        prove_at=6 pushed=61 pres=61 (era 10/58/58)
```

Quem prova empurra, pushed/pres crescem já na carga, serr
vira repeat, `drop_late=0`, `closes=1`. Revogação precoce
(3/5→3/7), 2/5 não prova, kill/shadow-only/feed/supply e
helpers de carga provados à parte.

## Provas host

- `pgrep -x ninja`/`ffmpeg` vazios antes. ASan/UBSan `-j1`,
  TMPDIR em disco (`build/tmp-rt75`), CMake
  RelWithDebInfo targeted `test_cutscene_ring` +
  `golden_crc`: build exit 0, teste OK (saída acima),
  golden **D1195719** rc0.
- TU `ps2_ipu_native.cpp` syntax `-Wall -Wextra -Wformat
  -Werror=format` exit 0 (shim em `build/shim-rt75`,
  `ur_novo` → `src/`, decoder MIT só leitura).
- Checker rt75: `--selftest` OK; no log rt74 real `4csu`
  FAIL (census pré-rt75 / gate_window serve=0), como deve.
- ctest completo e build Switch/NRO: só integração.

## Teto honesto / riscos

- Serve/pres provados **só no host**. Present CSC shader
  ainda nunca apresentou frame real no Switch; fluidez,
  legenda e sync só com tela/log/gravação da mesma sessão.
- Amostra de prova menor (5 vs 10): limpos apresentados
  são os mesmos de antes (serr fora do ring), mas a
  confiança estatística no decoder cai — mitigado por
  integridade dura em todos, revogação <50% e latch de
  tempestade. Pixel limpo nunca foi comparado ao guest;
  isso não mudou.
- Pres acompanha a chegada do produtor; relógio segue
  mono (sem produtor de amostras ligado ao ring): deriva
  vs áudio/legenda nomeada em `late_ms`/`frame_age_ms`.
  Legenda overlay GS do guest, se existir fora do frame
  CSC, não é composta pelo present do ring — só a tela
  diz. Stall do produtor >2 s latcha `guest_left_movie`
  e o resto do filme fica no guest (L2, nomeado).
- Morte da sessão 4csu sem causa provada neste log: se
  repetir com serve ligado, census rt75c + `why` nomeiam
  o lado cutscene; sem isso, não declarar correção.

## Merge (integração rt75)

1. Merge `rt75-c-cutscene` sobre a base combinada rt75;
   conflitos esperados só em `recomp/MANIFEST.sha256`
   (regenerar união) e census em `ps2_ipu_native.cpp`.
2. Trocar o componente C do gate unificado p/
   `tools/check_rt75_cutscene_log.py`.
3. Relabel `id=rt75-...` é do coordenador; manter
   `rt72c=1 rt73c=1 rt74c=1 rt75c=1` no census.
4. Leitura do teste: census com `prove_at` 5–6 já na
   carga, `serve=1 why=serving pushed>0`, pres crescendo
   entre censuses, `frame_age_ms` pequeno, `closes=1`,
   fluidez e **legenda** na tela/gravação da mesma sessão.
