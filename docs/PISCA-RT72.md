# rt72 tudo combinada (id=rt72-tudo-combinada)

Merge em worktree nova `urban-rt72-final-wt`, branch
`rt72-tudo-combinada`, base rt71 `9ce30d5`:
A present `dacb00f` (merge `e2650c3`) + B quit/áudio
`2ee2cc0` (merge `f537abc`) + C cutscene `9f97e24`
(merge `b6f61c3`). Conflito só
`recomp/MANIFEST.sha256` (regenerado união B+C,
54 entradas, `sha256sum -c` OK; hashes de A e do
relabel recalculados junto). `ps2_runtime.cpp`
auto-mergeou B+C sem conflito (rt72audio/rt72ring
+ agenda census rt72c presentes).
Log base rt71 `urban__28__0_xrym.log`: boot quebrou
(prepare_fail106, nz_rgb0, refuse_feedback
490/137760, submits0 até present60), quit não
exercitado, áudio duplo-count (legado
dropped_nostream=submitted, play0), census zero.
Log rt70 `7u0o`: quit2 travou, matpartial292,
cutscene serve0.
**NÃO entregue ao João. Correção de present/boot,
matpartial, quit, áudio e cutscene NÃO declarada**
— só tela/log/gravação mesma sessão, mesmo
clock/cena, declara. Revisão GPT antes de teste.

## O que entrou junto

- **A present** (`dacb00f`): footprint feedback
  inventava páginas do crop 704x512 cruzando plano
  de escrita fbp140 -> refuse_feedback todo batch,
  epoch nunca nascia, prepare_fail nokey; fix
  footprint amostrado exato (pré-margem, texelFetch
  nearest). copy140_skip incondicional apresentava
  140 preto no fallback CPU (nz_rgb0); agora copy140
  só pula após direct provado no present anterior,
  default executa. Contadores `rt72_copy140_exec`,
  `rt72_prepfail_cand`, `rt72_win=footexact`.
- **B quit+áudio** (`2ee2cc0`): ring agregação por
  chave em todo ring vivo (rt71 só último slot;
  intercalação k16/k17 não fundia e expulsava core)
  + `snapshot_diag` últimos 16 core atrás de
  ack/IMR (trans48, `rt72ring(keyagg/core48)`);
  produtor guest segue hipótese nomeada
  `flagB_clear_producer_stopped_sif_alive_rpc_stale`
  **sem fabricar** ABA/SIGNAL/FINISH/vsync —
  correção do produtor NÃO declarada. Áudio
  duplo-count corrigido: fonte única audout,
  `rt72audio(peak/nonzero/silent/coherent)`,
  append_fail discard sem contar released, flush
  parcial, interface `ps2xRt71AudioSubmit` bool +
  Flush/Counters.
- **C cutscene** (`9f97e24`): census 30s->2s/5s,
  why nomeado (`no_feed/no_frames/gate_window/
  gate_low_clean/shadow_only/latch/...`, `rt72c=1`);
  poll nunca dropa frame mais novo atrasado
  (drop_late só burst com Ready mais novo); shadow
  descarta contado, primeiro servido fresco sem
  cópia de planos. Supply MB OFF, kill-switch/
  fallback L2 intactos, sem NVDEC.

Preservados: HUD vida (não mexer), held180/grace3,
Live parcial bloqueado, black guard só fbw==0,
contador só quadro novo, missão 2, save, sem
GPL/NVDEC no NRO.

## Teto honesto

**matpartial=0 no combate NÃO provado** (A ataca
boot/feedback/copy140; leitura real
cpuprim/materialize+fbmat pode sobrar). Quit
repetido (quit1+quit2 mesma sessão) e som audível
NÃO provados — produtor guest é hipótese nomeada,
áudio coerente no log não é ouvido. Cutscene
serve provado só no host (sim ritmo real pres47);
fluidez/serve no Switch NÃO provados. Gate exige
tudo junto no log real; não aceita "quase".
Teto de teste pré-existente (rt71): em Debug
(assert ligado) `test_alpha_test` aborta no
FbOnly — arquivo não tocado pela rt72, mascarado
pelo NDEBUG do RelWithDebInfo; não corrigido aqui.

## Relabel / gate unificado

5 pontos `id=rt72-tudo-combinada`
(GS-PRESENT/GS-LOGFULL/GS-RT72
watchdog/barrier/presented_fps), sem
`id=rt71-tudo-combinada` em string de log/código/NRO
(strings NRO: rt72=5, rt71id=0). Tokens históricos
rt70haz/rt70wait/rt70auth/rt71_win/rt71audio/
rt71ring ficam (gates dependem deles).
Gate novo `tools/check_rt72_tudo_log.py` combinando
A (`check_rt72_log`: nz_rgb>0 após present30,
prepare_fail_win0 última janela, footexact/
copy140_exec) + B (`check_rt72_b_log`: áudio
ready/play/peak/coherent, hang exige ring/wait) +
C (`check_rt72_cutscene_log`: census why/serve/
pres/closes) + identidade/unique_fps>=3 em >=3
linhas + janela combate presents>=900 com
matpartial_win0, hudrefresh0/hudgpu0, live0.
Selftest OK; rejeita logs reais rt71 `xrym` e
rt70 `7u0o` (exit1 os dois). Selftests B/C OK.

## Provas host / build / artefato

- Host ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-asan-j1`, RelWithDebInfo): build
  exit 0, **ctest 26/26 exit 0**, `golden_crc` =
  **D1195719**. Manifest 54 `sha256sum -c` OK.
- Sync produção OK (`sync_recomp.sh` + `--check`;
  devkitPro restaurado via symlink do backup local,
  /opt apagado). Antes do build `pgrep -x ninja`
  e `ffmpeg` vazios. Só `build/switch` da árvore
  recomp (nunca gsnull): 11 TUs padrão rt71
  `-Wformat -Werror=format` rc=0 (threaded -O3,
  deko3d_sink -O2, present/runtime/memory/frontend/
  CD/Audio/ipu_native/ipu.c/iop -Og), archive
  fresco 74/74 + IOP 27/27, relink libdeko3d
  não-debug, elf2nro rc=0.
- Artefato: `entrega-jogo/urban-gpu-rt72.nro`
  (árvore principal urban-reign-novo)
- sha256 `758e4a1fbe4bf5ff29992ff3a76a30be10f0da9c5e962e7ae0331ea15c46c380`
- tamanho 91189304 B
- strings: `rt72-tudo-combinada`=5,
  `rt71-tudo-combinada`=0, `rt72_win`/`rt72audio`/
  `rt72ring`/`rt72c`=1, `MOVIE-DIRECT`=4.
- Rollback: rt71 `9ce30d5`/NRO `fa27c6fc`, rt70
  `25a4e76`, rt60 visual, rt63 desempenho.
  Snapshot público limpo (sem ISO/NRO/assets/
  segredo) na branch `rt72-tudo-combinada` do
  repo público (hash no relatório da integração).

## Leitura do teste controlado (se GPT liberar)

Mesma sessão, mesmo clock/cena, gravação+log:
1) boot: imagem logo/menu sem bloco/cinza,
   nz_rgb>0 após present30, prepare_fail_win0 na
   última janela, footexact/copy140_exec>0;
2) combate presents>=900: matpartial_win0,
   hudrefresh/hudgpu0, live0, unique_fps>=3,
   HUD vida 100%, pisca na tela manda;
3) quit1 e quit2 repetidos voltando ao título sem
   travar (se hang: ring keyagg/core48 + frozen/
   aggregated + trans48 core + rt70wait nomeado);
4) áudio audível + rt72audio peak>0/coherent=1,
   dropped_nostream<sub, play>0;
5) cutscene: census cedo why nomeado, serve=1
   pres crescendo closes=1, fluidez na tela.
Gate `check_rt72_tudo_log.py` no log da sessão.
Qualquer item falho = correção NÃO declarada,
hipótese morta declarada, sem vender a próxima.
