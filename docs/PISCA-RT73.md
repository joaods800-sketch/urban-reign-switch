# rt73 frente A — present/feedback (base rt72 `3c4c930`)

Log base real `urban__29__0_6qiw.log` (rt72, 14,9 s, travou
na transição): boot nz_rgb cheio, direct 30/30 janelas
60–270, prepare_fail 0; janela 300: direct_win 9,
prepare_fail_win 13, switches 15, suspect 7, disp sai de
140/10 p/ double-buffer 0↔210 psm1 (CT24), zbp 210,
scanout frame_fbp 0/210 psm1 repetindo até o fim do log.
**NÃO entregue ao João. Correção NÃO declarada** — só
tela/log/gravação mesma sessão, mesmo clock/cena, declara.
Sem Eden (cancelado), sem GPL/NVDEC, sem replay CPU rt69,
sem exact amplo rt70, held180/grace3, black guard só
fbw==0, Live parcial bloqueado, HUD vida intocado,
contador só quadro novo.

## Causa provada × hipótese

### matpartial = 100% feedback de textura (provado, conta fecha)

Janelas matpartial 31,31,30,69,60,22,0,42,87,26 (mediano
31, cum 398), mas `rt70haz` read/writeonly/kind = 0 e
`rt14_barrier_partial=0` em todo o log: o ponto cego era a
chamada direta fora do caminho barreira nomeado na rt70.
Conta exata em toda janela: `matpartial = rt8_fbmat −
rt14_cross_full` (ex.: 417−19=398; boot 32−0=32).
`rt8_fbmat` é `feedback_materialized` do
`materialize_partial_ordered(footprint)` em `add_plan`;
cross_full é o full do guard A-B-A dentro dele (não é
parcial). `rt11_refuse_mat=43` é o `materialize_all` cross
da rt53 no refuse_fine (full, não parcial); barreira
touch/wo-alias pagou 0 parcial neste log.
Subclasse provada: `rt12_feedback_snapshot=0` e
`rt16_fbskip=0` — não é auto-feedback (dst×footprint), é
footprint × dirty anterior com dst disjunto. Boot
31/present com textoobig=0 (≥2 fontes era leitura errada:
textoobig correlaciona nas janelas tardias 87=87/26=26,
mas quem paga é o feedback; textoobig recusa no gate antes
do add_plan). Desperdício provado no boot: tex_dec=2 com
fbmat=32 na 1ª janela; cum tex_dec=80, decskip
residente=497 — materializa, hasheia, atlas hit subido,
decode pula: readback sem consumidor em parte dos casos
(quanto exatamente, o contador novo mede).

### prepare_fail = troca de chave sem epoch (provado)

Índice 0 do `rt72_prepfail_cand` é cand=−1 (DISPFB), não
ctx0: +13 exato na janela 300. Nokay cum +17 na janela =
noepoch 12 + wrongkey 5 + wrongpsm 0 (parte recuperada
pelo held retry, por isso 17≠13). Epochs no fim:
e0=140/10/140 e e1=0/0/210, dirtyb/validr/rec=0 — guest
virou double-buffer 0/210 CT24 e nenhum epoch servia o
DISPFB (210 ausente; 0 esvaziado/invalidado), então todo
present caía p/ materialize+scanout CPU (scanout
alternando 0/210 até 318, prims +11/present).
Hipótese nomeada (não provada): quem esvazia/invalida o
epoch 0 é subtract de xfer local-local fullscreen
(wexact xfer +14644 na janela) e/ou barreira sem touch;
o contador de motivo + última chave distingue no próximo
log. exact_segs 35673 na janela 120 e hudrefresh/live=0
seguem como estavam (fora do escopo A).

## O que entrou

1. **Nomeação por causa** (`Rt73MatPartialCause`):
   toda chamada parcial direta conta em
   `rt73_matpartial_cause[fb/refuse/barrier/woalias]`
   (soma == `rt27_mat_partial_calls`, gate confere) +
   cross_full por causa. Feedback por classe de hit
   (nohit/snapshot/plane) e desfecho (residentskip =
   mat sem consumidor provado × decode). Tokens
   `rt73mat/rt73fb/rt73prep/rt73boot` no GS-GPU-SINK,
   `rt73_win=` delta no GS-LOGFULL, `rt73_prepfail=` +
   `lastfail=disp/choice/psm/cand` no GS-PRESENT.
2. **Feedback exact-disjoint** (`rt73_fb_exact_disjoint`,
   puro host): textura == plano do epoch (tbp0=fbp*32,
   tbw=fbw, CT32/CT24 família ou CT16/CT16S idêntico) e
   amostrado exato rt72 disjunto de todo dirty (incl.
   pend do ativo) = nenhum texel amostrado sujo: pula o
   parcial (`exactskip`). Depth dirty cruzando nunca
   prova (xor Z); outra geometria materializa como antes.
3. **Bootstrap seed VRAM da troca de chave**
   (`rt73_bootstrap_seed_ok`, puro host): prepare
   SnapshotLive sem epoch (noepoch/wrongkey/staleempty)
   materializa dirty GPU, semeia epoch novo integral da
   VRAM (mesma imagem do scanout CPU, CT24 alfa FF) e
   apresenta direct+snapshot — sem Live parcial, sem
   fabricar conteúdo. Alias Z/wrongpsm/nofbw/Held seguem
   fallback contado por motivo (`Rt73PrepareFail`, todo
   fallback do prepare nomeado). Alvo: epoch mesma chave
   esvaziado > slot inválido > não-ativo.
4. **Gate** `tools/check_rt73_log.py`: prepare_fail_win=0
   toda janela, nz_rgb>0 pós-30, combate ≥900
   matpartial_win0 + hudrefresh/live0 + soma das causas
   fecha, unique_fps≥3 em ≥3 linhas. Selftest OK;
   rejeita o 6qiw.

## Teto honesto

- **matpartial=0 no combate NÃO provado.** Exact-disjoint
  só corta o subconjunto provado disjunto; se o footprint
  cruza texel sujo de verdade (textura = frame anterior
  redesenhado), o parcial segue — aí o alvo é textura
  residente GPU/autoridade única, não este corte. O
  contador residentskip×decode diz quanto sobra.
- **prepare_fail=0 na transição NÃO provado** sem log
  real: bootstrap depende de seed/snapshot no Switch
  (fence, snapblack) e pode custar seed fullscreen
  (~1,1 MB) por present se xfer esvaziar o valid toda vez
  (contado bootseed/bootkb). Imagem é a do scanout por
  construção, mas tela manda.
- Quit/missão 2/áudio/cutscene fora da frente A, sem
  toque. Integração relabela id (tokens rt73 ficam).

## Leitura do teste controlado (se liberado)

Mesma sessão, mesmo clock/cena, gravação+log: boot
nz_rgb>0; transição 140→0/210 sem prepare_fail_win>0
(bootseed>0 esperado 1–2×, não todo present); combate
≥900 matpartial_win0 com causas somando 0, hudrefresh/
live0, unique≥3, HUD vida 100%, pisca na tela manda.
Gate `check_rt73_log.py` no log da sessão. Qualquer item
falho = correção NÃO declarada, hipótese morta declarada.

---

# rt73 tudo combinada FINAL (id=rt73-tudo-combinada)

Merge em worktree nova `urban-rt73-final-wt`, branch
`rt73-tudo-combinada`, base rt72 `3c4c930`:
A present/feedback `93c296f` (merge `4a32585`) +
B quit/áudio `5f683e6` (merge `f29fd3c`) +
C cutscene `04727f1` (merge `6f544a2`). Merges limpos,
sem conflito (manifest auto-merge B+C); manifest
regenerado união (55 entradas, hashes de A e do
relabel recalculados, `sha256sum -c` OK).
Log base rt72 `urban__29__0_6qiw.log` (14,9 s, travou
na transição, quit NÃO exercitado); log rt71
`urban__28__0_xrym.log` (boot quebrado).
**NÃO entregue ao João. Correção NÃO declarada** —
só tela/log/gravação mesma sessão, mesmo clock/cena,
declara. Revisão GPT (humano) antes de teste.
Sem Eden (cancelado pelo João), sem GPL/NVDEC.

## O que entrou junto

- **A present/feedback** (`93c296f`, doc acima):
  causa provada no log 6qiw — matpartial cum398 =
  100% feedback de textura (`rt8_fbmat417 −
  cross_full19`, barrier/rt70haz=0, dst disjunto) +
  prepare_fail janela300 cand=-1 DISPFB (troca de
  chave 140/10→0/210 CT24, epoch ausente/esvaziado).
  Correção só da causa provada: feedback
  exact-disjoint puro (textura==plano, epoch amostrado
  exato disjunto dirty+pend pula parcial; depth/outra
  geometria materializa) + bootstrap seed VRAM
  SnapshotLive (noepoch/wrongkey/staleempty;
  alias/wrongpsm/nofbw/Held fallback contado).
  Nomeação `rt73_win` causas somam matpartial,
  `rt73_prepfail` motivo de todo fallback.
- **B quit/áudio** (`5f683e6`, `docs/PISCA-RT73-B.md`):
  conjunto de causas do quit — SIGNAL metade alta
  SIGLBLID travada (merge sig_hi/sig_half_preserved),
  defer gate worker+fila+handler e VIF0 defer
  (kill `PS2X_RT73_DEFER_GATE=0`), SIF/ADX drain
  swap reentrante+join sem worker, IOP resíduo
  <8192 idade≥2ms posta, ring freeze precoce ≥1s,
  wait nomeado; áudio flush padded/stale 150ms,
  janela `rt73audio` peak_win/nonzero_win/
  silent_win/submit_age/first_nonzero/underrun.
  Sem escrever ABA, sem fabricar SIGNAL/FINISH/vsync.
- **C cutscene** (`04727f1`,
  `docs/RT73-CUTSCENE-SERVE.md`): gate janela cheia
  30≥20 inalcançável a 5,3 pics/s (win6/10
  why=gate_window serve0; taxa limpa real 60–63,6%
  piscaria em 19–20/30). Prova antecipada amostra
  ≥10, ≥6 e ≥60% limpos, corrente limpo, dims/hash/
  índice duros, serr fora do ring, repeat cobre PTS,
  histerese revoga <50% sem latch, prewarm do
  decoder no poll, census `rt73c`
  prewarm/seen_tot/clean_tot/prove_at/prove_ev/
  revoke_ev. Checker rt72 rejeitaria win19/30 —
  componente C trocado pelo checker rt73.

Preservados: HUD vida intocado, held180/grace3,
Live parcial bloqueado, black guard só fbw==0,
contador só quadro novo, missão 2, save, golden
D1195719, sem GPL/NVDEC, sem fabricar sinal.

## Relabel / gate unificado

5 pontos `id=rt73-tudo-combinada`
(GS-PRESENT/GS-LOGFULL/GS-RT73
watchdog/barrier/presented_fps), sem id rt72 em
string de log (tokens históricos rt72c/rt72audio/
rt72ring/rt72_win/rt71ring ficam; gates dependem).
Gate novo `tools/check_rt73_tudo_log.py` combinando
A (`check_rt73_log`: prepare_fail_win=0 TODA janela,
nz_rgb>0 após present30, combate≥900
matpartial_win0 hudrefresh/hudgpu0 live0, causas
rt73 somam, unique≥3) + B (`check_rt73_b_log`:
rt73audio peak_win/coherent, hang exige
rt73quit/rt73iop/ring/wait nomeado) + C
(`check_rt73_cutscene_log`: serve/why=serving/
pres/closes rt73c prove_at≥10) + identidade.
Selftest OK (4 gates); rejeita logs reais rt72
`6qiw` e rt71 `xrym` (exit1 os dois).

## Provas host / build / artefato

- Host ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-asan-j1`, RelWithDebInfo): build
  exit 0, **ctest 27/27 exit 0 (26 da rt72 + test_produtor_rt73)**, `golden_crc` =
  **D1195719**. Manifest 55 `sha256sum -c` OK.
- Sync produção OK (`sync_recomp.sh` + `--check`,
  espelhos ur_novo atualizados; devkitPro restaurado
  via symlink do backup local, /opt apagado).
  Antes do build `pgrep -x ninja`/`ffmpeg` vazios,
  nunca 2 ninja no mesmo dir. Só `build/switch`
  da árvore recomp (nunca gsnull): 11 TUs padrão
  rt71/rt72 `-Wformat -Werror=format` rc=0
  (threaded -O3, deko3d_sink -O2, present/runtime/
  memory/frontend/CD/Audio/ipu_native/ipu.c/iop
  -Og), archive fresco 74/74 + IOP 27/27, relink
  libdeko3d não-debug, elf2nro --nacp rc=0.
- Artefato: `entrega-jogo/urban-gpu-rt73.nro`
  (árvore principal urban-reign-novo)
- sha256 `ccdcd8599d359fbcb5bc017d7471ee5798300d715b62584accb437cd81be6b01`
- tamanho 91209784 B
- strings: `rt73-tudo-combinada`=5,
  `rt72-tudo-combinada`=0, `rt73_win`/
  `rt73audio`/`rt73quit`/`rt73iop`/`rt73c` presentes.
- Rollback: rt69 anti-pisca, rt68 quadro novo 7–8,
  rt60 visual, rt63 desempenho (rt72 `3c4c930`/NRO
  `758e4a1f` é a base). Snapshot público limpo (sem
  ISO/NRO/assets/segredo) na branch
  `rt73-tudo-combinada` do repo público
  (hash no relatório da integração).

## Teto honesto

matpartial=0 em combate, prepare_fail=0 na
transição, quit repetido, áudio audível, cutscene
serve, unique e pisca NÃO provados no Switch.
Exact-disjoint só cobre subconjunto disjunto;
bootstrap pode custar seed fullscreen/present se
xfer esvaziar o valid; quit é conjunto de causas
sem causa específica provada; cutscene pres ~5/s
se guest lento, frame limpo pós-serr pode ser
referência degradada. Autoridade única GPU segue
sendo o teto arquitetural, não este corte.

## Leitura do teste controlado (se GPT liberar)

Mesma sessão, mesmo clock/cena, gravação+log:
1) boot/transição: imagem sem bloco/cinza,
   nz_rgb>0 após present30, prepare_fail_win=0 em
   TODA janela (bootseed 1–2× esperado, não todo
   present), chave 140→0/210 sem travar;
2) combate presents≥900: matpartial_win0 com
   causas rt73 somando 0, hudrefresh/hudgpu0,
   live0, unique_fps≥3, HUD vida 100%, pisca na
   tela manda;
3) quit1 e quit2 repetidos voltando ao título sem
   travar (se hang: rt73quit/rt73iop + ring
   keyagg/core48 + frozen + rt70wait nomeado);
4) áudio audível + rt73audio peak_win>0 em regime,
   rt72audio coherent=1;
5) cutscene: census rt73c why nomeado, prove_at
   ≥10, serve=1 why=serving pres crescendo
   closes=1, fluidez/legenda na tela.
Gate `check_rt73_tudo_log.py` no log da sessão.
Qualquer item falho = correção NÃO declarada,
hipótese morta declarada, sem vender a próxima.
