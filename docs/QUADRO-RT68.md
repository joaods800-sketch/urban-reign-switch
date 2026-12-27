# QUADRO rt68 — produção real (id=rt68-tudo-combinada)

Base: log do João `urban__24__0_z40v.log` (rt67): gate
falhou produção, unique combate 2–6 (mediana 4, >60 s)
pior que rt66 (4–9), presented 8–11, pacing avg
99–127 ms nas janelas de combate, GS worker 95–101 %,
vsync ~15/s, EE spin ~55 % esperando flagB (bset p50
250 ms). **Correção NÃO declarada.** Só tela/log/gravação
do João na mesma sessão, mesmo clock/cena, declara.

## Gargalo provado (código + log)

- `rt17_us` cumulativo: barrier 54,76 s (maior custo
  nomeado), add 15,79 s, refuse 1,44 s, direct 2,68 s;
  dentro da barrier: mat 14,65 s, merge 8,05 s, submit
  7,47 s, rb 6,59 s, seed 5,72 s, wait 4,05 s.
- A write-only (rt67): mediana 698 barreiras/janela de
  30 presents (cum≥900), `wo_px=0` em TODAS as janelas,
  `wo_fb` mediana 120. O `flush_aggregate()` era
  incondicional: fragmentava o agregado (submits mediana
  291/janela, segs/submit 5,85; cada submit repaga
  seed-strips O(segs×valid), encode, fence ring) sem
  subtrair 1 px. Barreira disjunta na rt66 não flushava.
- B clip exato (rt67): clip mediana 206 + clip_fb 264,
  `matpartial` mediana 1166/janela. O clip exato furava
  o clip-worth rt28 (`gpu_mat_clip_worth` só no clip de
  página): economia pequena deixava keep que voltava no
  próximo parcial; a telemetria `clip_saved_px`
  coalescia as listas dirty 2× por clip.
- C seed_skip mediana 48 vs seed_dst ~1726 e D snap_ci
  ~13/janela: desprezíveis, mantidos sem mudança.
- `barrier_skip=598360` cumulativo: cada barrier copiava
  4 vetores de touch e `subtract_write_exact`
  reconstruía valid (área 3× + out + coalesce) mesmo sem
  hit; `gpu_rt68_subtract_dirty_rect` coalescia 2× mesmo
  sem overlap.

## Solução (antes de implementar) e implementação

Só exata, sem mudar semântica de pixel/ordem:

1. **Wo sem overlap não flusha.** Pre-check antes do
   flush: dirty de plano casado, dirty alias por página,
   cobertura pend de plano casado, páginas pend alias
   (`gpu_rt68_wo_needs_flush`, truth table 16 combos no
   host). Tudo disjunto: nada a subtrair/materializar, o
   draw futuro não toca a área escrita pelo CPU e
   `subtract_valid_all` (intacto) subtrai o valid para o
   seed repor da VRAM já escrita. Contadores
   `wo_skip`/`wo_flush` no `rt68quad_win`. Com overlap:
   caminho rt67 idêntico (flush + subtract/fallback).
2. **Clip exato passa pelo clip-worth rt28.** Economia
   pequena vira merge full que limpa o dirty de uma vez
   (contado `clip_full`); telemetria por soma de áreas,
   sem coalesce (mesmo critério do clip de página).
3. **Fast-paths sem hit.** Subtract dirty sem overlap
   retorna 0 sem coalesce; `subtract_write_exact` sem
   hit de célula/alias/exato não reconstrói valid; valid
   vazio não paga páginas de rect; barrier move os
   vetores de touch em vez de copiar.

Preservado: held 180/grace 3, Live parcial bloqueado,
black guard só fbw, HUD inteiro, amplo dual sem cópia,
exact só não-amplo, quit trace rt67, missão 2, decoder
shadow serve=0, contador unique só quadro novo completo.

## Provas

- Host: `test_gpu_sink_plan` (wo_needs_flush 16 combos,
  subtract disjunto intacto, exact/amplo, seed truth 64,
  golden CRC D1195719) — ver relatório da entrega.
- Gate `tools/check_rt68_log.py`: rejeita o log rt67
  real `urban__24__0_z40v.log`, passa sintético
  transformado dele (prova o gate, não a correção).
  Exige `wo_skip>0` e unique_fps mediano de combate
  (presented_total≥900) ≥7 — acima da faixa rt67 2–6 e
  dentro/acima da rt66 4–9; `blocked/cpu_ok` globais não
  exigidos (base rt67 blocked=0 em toda janela;
  consistência attempt==ok+cache+fail por janela segue).
- Build Switch/artefato: ver relatório da entrega.

## Rollback

- rt60: referência visual (pisca menor, missão 2).
- rt63: referência de desempenho (pacing mediano 25 ms).
- rt66: f26369e, unique 4–9.
- rt67: 6613f42, NRO c418c35f, unique 2–6 (regressão).
