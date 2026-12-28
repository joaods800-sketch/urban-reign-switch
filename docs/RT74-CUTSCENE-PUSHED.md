# rt74 frente C — cutscene pushed/serve (guest_left pós-prova)

Base: rt73 final `82bf67b` (`rt73-tudo-combinada`), worktree
`urban-rt74-c-wt`, branch `rt74-c`.
**NÃO entregue ao João. Sem Eden, sem build Switch/NRO nesta
frente** (integração). Sem NVDEC/GPL. Áudio intocado (o que
pegou na rt73 segue: `peak_win`/`nonzero_win` no log).

## Causa provada (log real rt73 `urban__30__1_1qd2.log`)

Gate provou e mesmo assim nada serviu: `prove_at=10`,
`win=24/30` (depois 21/30), `pics=91`, `serr_drop=27`, mas
`pushed=0 pres=0 serve=0 proven=0 fallback=1
why=guest_left_movie` em todos os censuses do filme. Guest
CSC ~7,2 ms/frame (`csc avg_us=7276`), decoder ~11,1 ms/pic:
produtor lento, mas entregando.

O latch era do poll, não do guest: `ps2_movie_direct_poll`
latchava `guest_left_movie` quando `occupancy==0 &&
mono - last_push > 2 s`. `last_push` nascia **0** e só mudava
num push — e em shadow nunca há push (rt72), inclusive o
frame que prova era descartado. No 1º poll a 60 Hz depois da
prova, antes do próximo frame limpo chegar (~140–190 ms no
ritmo real), `mono - 0 > 2 s` latchava o serve pelo filme
inteiro. A sim host rt73 não pegou porque nunca chamava o
guest_left do poll.

Bug inverso no mesmo check: depois do 1º present o slot de
repeat fica ocupado p/ sempre, `occupancy` nunca zera e o
guest_left nunca latchava — fim/skip do filme prenderia a
tela no repeat e a legenda/gameplay do guest não voltava.

## O que mudou

- `src/present/cutscene_ring.hpp` (puro, provado host):
  - `cutscene_guest_left(serve, anchored, mono, last_frame)`:
    guest saiu = **2 s sem frame decodificado novo** (chegada
    do produtor, limpo ou serr). Occupancy/pushed fora da
    conta. Frame chegando = guest no filme.
  - `CutsceneProducer` observe-once: retry de backpressure
    (Full/TooFarAhead) não re-observa (sem contagem 2x, sem
    IndexJump), `last_frame_mono_us` marca a 1ª chegada de
    cada índice (hold >2 s latcha no poll e o retry descarta
    em shadow, destravando o worker p/ o fallback guest/L2).
  - `CutsceneFrameAction`: decisão **depois** de observar —
    o frame limpo que prova o gate já empurra (é o mais
    fresco que existe); serr nunca entra no ring (repeat
    cobre o PTS, índice avança: sync/legenda sem deriva);
    limpo sem serve descarta contado em shadow; falha dura
    no observe derruba `serve_on` e vira drop, nunca Push.
- `ps2_ipu_native.cpp`: `movie_on_frame` reescrito na ordem
  observe_once → action → push/drop → commit (pending retido
  no backpressure); poll usa `producer.guest_left`; census
  ganha `rt74c=1 frame_age_ms=` (idade do último frame do
  produtor; servindo tem que ficar no ritmo de chegada,
  `guest_left` só com >2000). Kill-switch, supply MB OFF,
  prewarm, fallback L2 e áudio intocados.
- `tools/check_rt74_cutscene_log.py`: exige census rt74c,
  `serve=1 proven=1 why=serving pushed>0 pres>0 closes=1`,
  `pushed>=pres`, `frame_age_ms` em [0,2000] servindo,
  `prove_at>=10`, janela ≥50%, pres crescendo. Rejeita o log
  rt73 real `1qd2`, rt72 `6qiw`, zero-census e pushed=0.
  Integração: trocar o componente C p/ este checker.
- `recomp/MANIFEST.sha256`: hashes dos 2 arquivos atualizados.

Não tocados: present/HUD/pisca/held/grace/Live/black guard,
quit, **áudio**, missão 2, save, supply MB, kill-switch.

## Simulação host (ritmo real do log)

`test_cutscene_ring`, ordem idêntica ao `movie_on_frame` +
guest_left do poll a cada tick 60 Hz, mono com base grande
(steady_clock real): 91 pics a cada 140 ms (~7,1/s; census
rt73 pics 17→54 em 5 s), 27 serr (período 10, resíduos
1/4/7 — `prove_at=10` e limpos 64/91 iguais ao log):

```
rt74 log-1qd2 serve=1 prove_at=10 pushed=58 pres=58
pres50=29 rep=635 serr_drop=27 shadow_drop=6 first_idx=9
last_idx=90 win=21/30 seen_tot=91 clean_tot=64 why=serving
```

A regra velha latcharia no tick da prova (assert na sim).
Quem prova empurra (`pushed_at_prove=1`, 1º servido idx=9),
pres acompanha a chegada e cresce, serr vira repeat,
`drop_late=0`, `closes=1`. Fim do filme: 2 s sem frame novo
latcha `guest_left_movie` mesmo com repeat ocupado, guest
volta; filme novo rearma shadow. Observe-once provado à
parte (retry sem 2x/IndexJump, serr segurado nunca Push).
Sim rt73 atualizada p/ a ordem nova: `prove_at=11 pres=58
first_idx=10 shadow_drop=6`.

## Provas host

- `pgrep -x ninja`/`ffmpeg` vazios antes. ASan/UBSan `-j1`,
  TMPDIR em disco (`build/tmp-rt74`), targeted
  `test_cutscene_ring` + `golden_crc`: build exit 0, teste
  OK (saída acima), golden **D1195719** rc0.
- TU `ps2_ipu_native.cpp` syntax `-Wall -Wextra -Wformat
  -Werror=format` exit 0 (decoder MIT só leitura da árvore
  principal via shim em `build/shim-rt74`, `ur_novo` → `src/`).
- Checker rt74: `--selftest` OK; no log rt73 real `1qd2`
  FAIL (census pré-rt74 / guest_left pushed=0), como deve.
- ctest completo e build Switch/NRO: só integração.

## Teto honesto / riscos

- Serve/pres provados **só no host**. Present CSC shader
  nunca apresentou frame real; fluidez, legenda e sync no
  Switch só com tela/log/gravação da mesma sessão. Sem Eden
  nesta frente: nada entregue.
- Pres acompanha a **chegada** (~7 pics/s, ~5 limpos/s no
  ritmo do log): serve não inventa frame que o produtor não
  entregou — se o guest/feed seguir lento, segue engasgo,
  só sem a cadeia CSC CPU+upload+quad do guest (CSC guest
  ~7,2 ms/frame sai do caminho do present; BDEC/CSC do guest
  continua p/ estado/fallback L2).
- Relógio segue mono (sem produtor de amostras de áudio
  ligado ao ring): deriva vs áudio/legenda é a do produtor,
  nomeada em `late_ms`/`frame_age_ms`. Áudio que pegou não
  foi tocado, mas sync áudio×vídeo servido não está provado.
- Legenda: PTS sintético por índice + repeat no serr
  preservam o tempo; se a legenda for overlay GS do guest
  (fora do frame CSC), o present do ring **não compõe** esse
  overlay — só a tela na mesma sessão diz se a legenda
  aparece servindo. Se sumir, o caminho é compor o overlay
  ou segurar o serve, não afrouxar o gate.
- Stall legítimo do produtor >2 s no meio do filme (CD)
  latcha guest_left e o resto do filme fica no guest (L2,
  nomeado): seguro, mas perde o serve até o próximo filme.
- Frame limpo pós-serr pode carregar referência degradada
  invisível ao serr (teto rt73, inalterado).

## Merge (integração rt74)

1. Merge `rt74-c` sobre a base combinada rt74; conflitos
   esperados só em `recomp/MANIFEST.sha256` (regenerar
   união) e census em `ps2_ipu_native.cpp` se outra frente
   tocar a linha.
2. Trocar o componente C do gate unificado p/
   `tools/check_rt74_cutscene_log.py`.
3. Relabel `id=rt74-...` é do coordenador; manter
   `rt72c=1 rt73c=1 rt74c=1` no census.
4. Build Switch só `build/switch`, TUs `-Wformat`, strings
   do id novo; leitura do teste: census com `prove_at` ~10,
   `serve=1 why=serving pushed>0`, pres crescendo entre
   censuses, `frame_age_ms` pequeno, `closes=1`, fluidez e
   **legenda** na tela/gravação da mesma sessão, áudio
   audível como na rt73.
