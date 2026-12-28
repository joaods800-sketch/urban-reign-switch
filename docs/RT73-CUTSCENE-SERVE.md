# rt73 frente C — cutscene serve (prova antecipada do gate)

Base: rt72 final `3c4c930` (`rt72-tudo-combinada`), worktree
`urban-rt73-c-wt`, branch `rt73-frente-c`.
**NÃO entregue ao João. Serve no Switch NÃO provado** — só
tela/log/gravação na mesma sessão declara. Sem build
Switch/NRO nesta frente (integração). Sem NVDEC/GPL.

## Causa provada (log real rt72 `urban__29__0_6qiw.log`)

Census apareceu (correção rt72 ok): 2,83 s/7,83 s
`why=no_feed pushed=0 pres=0`; 12,83 s `feed=1 fed_kb=125
pics=11 win=6/10 serr_ev=4 serr_drop=4 shadow_drop=6
why=gate_window serve=0 pres=0`; sessão acabou ~14,9 s.

O gate rt71/rt72 exigia janela **cheia** de 30 observados
com ≥20 limpos. A ~5,3 pics/s (ritmo real do guest/feed),
30 observados levam ≥5,7 s de feed só para encher a janela —
na sessão real só houve 10 observados (6 limpos descartados
em shadow + 4 serr fora do ring) antes do census e a sessão
acabou. Pior: 20/30 = 66,7% limpos fica acima da taxa limpa
sustentada do padrão real (6/10 = 60% no rt72; sim rt73 com
serr 4/11 = 63,6% limpos oscilaria a janela cheia entre
19–20/30 e o `proven` piscaria). Integridade por frame
estava ok (dims/índice/hash, serr dropado) — o que faltava
era o gate poder provar com a amostra que o ritmo real
entrega. Decoder MIT (2,74–2,82 ms host) segue não-gargalo;
o engasgo é a cadeia serial guest CSC+upload+quad+present
sem ring, que o serve do ring contorna (L2).

Histórico: rt69 `serve0 pushed0`, rt70 `pushed3 why=serr
serve0`, rt71 sem census, rt72 `gate_window`.

## O que mudou

- `src/present/cutscene_ring.hpp` (puro, provado host):
  - **Prova antecipada**: amostra ≥10 observados, ≥6 limpos
    e ≥60% limpos na janela corrente, frame corrente limpo.
    `kCutsceneGateCleanMin` 20→18 (60% de 30, coerente).
  - **Histerese**: provado, só revoga (sem latch, guest
    volta, pode reprovar) se a janela cair abaixo de 50%
    limpos. Latch duro inalterado: kill, dims, hash zero,
    índice pulado (vale também em frame serr), tempestade
    serr (10 seguidos ou janela cheia ≤10/30 limpos).
  - **Frame serr nunca entra no ring** (inalterado): repeat
    do anterior cobre o PTS, índice avança — sync/legenda
    sem deriva nova. Shadow sem push inalterado: o frame
    que prova descarta contado, o próximo limpo é o 1º
    servido, fresco.
  - Contadores do gate: `total_seen/total_clean/
    proven_at_total/prove_events/revoke_events`.
  - `why` nomeado mantido, limiar novo: `gate_low_clean`
    quando amostra ≥10 e limpos <60%; senão `gate_window`.
  - `cutscene_prewarm_wanted(shadow_on, anchored)`: feed
    mais cedo (abaixo).
- `ps2_ipu_native.cpp`:
  - **Feed mais cedo**: `ps2_movie_direct_poll` pré-aquece o
    worker decoder antes do 1º frame ancorar (thread +
    decoder fora do caminho do 1º feed DMA; worker fica
    bloqueado na fila, sem CPU). Kill-switch embutido em
    `shadow_on`; supply de MB segue OFF (`g_enabled`
    intocado); fallback guest/L2 livre inalterado.
  - `ensure_worker/stop_worker` serializados por
    `g_worker_mu` (poll e feed podem chamar; stop segura a
    trava no join, worker não pega essa trava — sem
    deadlock; prewarm fora de `g_movie_mu`).
  - Census mantém `why=/idx=/rt72c=1` e acrescenta
    `rt73c=1 prewarm= seen_tot= clean_tot= prove_at=
    prove_ev= revoke_ev=`.
- `tools/check_rt73_cutscene_log.py`: exige census rt73c,
  why coerente, serve=1 proven=1 why=serving pres>0
  closes=1, `prove_at>=10`, janela servindo ≥50% limpos,
  pres crescendo entre censuses servindo. Rejeita o log
  rt72 real `6qiw`, zero-census rt71 e pres congelado.
  **O checker rt72 rejeita log rt73 servindo com win=19/30**
  (limiar antigo 20/30): a integração deve trocar o
  componente C do gate unificado para este checker.
- `recomp/MANIFEST.sha256`: hashes de
  `cutscene_ring.hpp` e `ps2_ipu_native.cpp` atualizados.

Não tocados: present/HUD/pisca/held180/grace3/Live parcial/
black guard/contador só quadro novo, quit, áudio, missão 2,
save, supply MB (OFF), kill-switch, fallback L2.

## Simulação host (pior que o log)

`test_cutscene_ring`, ordem idêntica ao `movie_on_frame`,
chegada a cada 190 ms (~5,3 pics/s), serr 4/11 sustentado
(resíduos 1,4,7,9 — os 10 primeiros são exatamente o
`win=6/10` do census rt72), poll 60 Hz, 101 pics:

```
rt73 pior-que-log serve=1 prove_at=11 serve_on_ms=1900
pres=57 pres50=25 rep=958 drop_late=0 serr_drop=37
shadow_drop=7 first_idx=11 last_idx=99 win=19/30
seen_tot=101 clean_tot=64 revoke=0 why=serving
```

No ponto do census rt72 (i=9): `win=6/10 why=gate_window
serve=0` (reproduz o log); no observado seguinte limpo
(i=10, 7/11) prova; 1º servido fresco `idx=11`; pres
cresce (25 aos 50 pics → 57), serr vira repeat, nenhum
frame serr apresentado, `closes=1`, sem revogação a
63,6% limpos. Histerese provada à parte: 15/30 mantém,
14/30 revoga sem latch (`why=gate_low_clean`, guest volta).

## Provas host

- `pgrep -x ninja`/`ffmpeg` vazios antes. ASan/UBSan
  `-j1`, TMPDIR em disco (`build/tmp-rt73`), targeted
  `test_cutscene_ring` + `golden_crc`: build exit 0,
  teste OK (saída acima), golden **D1195719**.
- TU `ps2_ipu_native.cpp` syntax `-Wall -Wextra -Wformat
  -Werror=format` exit 0 (include do decoder MIT só
  leitura da árvore principal; shim `ur_novo` em build/).
  TU do teste idem exit 0.
- Checker rt73: `--selftest` OK; no log rt72 real
  `6qiw` FAIL (census pré-rt73 / não serviu), como deve.
- ctest completo e build Switch/NRO: só integração.

## Teto honesto / riscos

- Serve/pres provados **só no host**. Present CSC shader
  nunca apresentou frame real; fluidez, legenda e sync no
  Switch só com tela/log/gravação da mesma sessão.
- Relógio segue mono (sem produtor de amostras de áudio):
  deriva vs áudio/legenda guest é a do produtor, nomeada
  em `late_ms`. Pres acompanhando chegada ~5/s ainda é
  engasgo se o guest/feed seguir lento — serve não inventa
  frame que o produtor não entregou.
- Prova antecipada serve com amostra menor (10 vs 30):
  mitigado por integridade dura em todo frame, serr fora
  do ring, corrente limpo, ≥60% e histerese/revogação —
  mas frame limpo pós-serr pode carregar referência
  degradada invisível ao serr; se a tela mostrar artefato,
  o caminho é subir a amostra mínima, não o ratio.
- Prewarm cria a thread do worker no 1º poll (gameplay
  inclusive), bloqueada na fila: custo é a thread idle no
  core do worker; se o GPT/integração vir risco, o prewarm
  é removível sem tocar o gate (só volta o spawn no feed).

## Merge (integração rt73)

1. Merge `rt73-frente-c` sobre a base combinada rt73;
   conflitos esperados só em `recomp/MANIFEST.sha256`
   (regenerar união) e possivelmente census em
   `ps2_ipu_native.cpp` se outra frente tocar a linha.
2. Trocar o componente C do gate unificado para
   `tools/check_rt73_cutscene_log.py` (o rt72 rejeita
   `win=19/30` servindo, limiar antigo).
3. Relabel `id=rt73-...` é do coordenador; esta frente não
   relabela. Manter `rt72c=1` + `rt73c=1` no census.
4. Build Switch só `build/switch`, TUs `-Wformat`, strings
   do id novo; leitura do teste: census cedo com
   `prewarm=1`, `prove_at` ~11, `serve=1 why=serving`,
   pres crescendo entre censuses, `closes=1`, fluidez e
   legenda na tela/gravação da mesma sessão.
