# Plano de prevenção e gates — rt26 (pedido do João, 25/12/2026)

Origem: rt25 no combate — crash, HUD bugada, cenário bugando em
partes (log `urban__42__0_h5cb.log`). Regra: erro de hardware
não se corrige só no sintoma; vira teste, contador, contenção
e gate de próximo log. Recibo de consultor não é aprovação.
Tela do João manda sobre contador e mediana.

## O que o log provou

- Atlas em ping-pong: dois 576×576 expulsos/re-subidos ~1× por
  present; janelas finais `alloc_fail=retry_fail=unprot`
  43–46/30 presents, reupload 60–66, `tex_kb` 74–81 MB,
  vítima `576x576@age0`. Não era falta de área: fragmentação
  sem retângulo livre 576×576.
- HUD GPU cega por construção: snapshot nasce valid
  fullscreen; redesenho dentro da área valid não gerava diff
  (`hudgpu=0`). Strip CPU recopiava gap sem escrita nova
  (`seen` 7,0 Mpx) sobre o held — assinatura de cenário em
  partes.
- Crash sem nome no log: sem exceção, fence timeout, stream
  morto ou watchdog. Não declarar OOM/GPU fault sem prova.

## Prevenção implementada na rt26

1. **Nunca retry sem proteção.** Assemble pós-flush com custo:
   vítima quente/grande nunca vence alternativa fria e, se
   só houver quente, contém (rollback) em vez de expulsar;
   falha faz rollback completo. Limite declarado: working
   set grande acima do pin cai em reset/recusa contados —
   gate `victimhot=0` denuncia, tela decide.
2. **Pin de textura grande recente** (teto contagem+área),
   protegido em toda tentativa — prev FIFO de 32 expirava
   dentro do frame.
3. **Contenção anti-thrash:** reset defrag 1× por cooldown de
   1024 submits; dentro do cooldown, recusa contada p/ replay
   CPU. Nunca reset em loop, nunca thrash ilimitado.
4. **Teto de variantes por params** (live 441 p/ 239 params):
   variante velha sai por eviction dirigida respeitando
   pend/prev/hot.
5. **HUD por redraw desde o snapshot** (valid novo ∪ redraw),
   epoch/seq do snapshot gravados, gate ≤1/8 do frame.
   Strip CPU só com escrita CPU nova e só na interseção.
6. **Bounds de copy contados** (slot/dims/atlas/seed): violação
   vira kill nomeado + fallback, não GPU fault sem nome.
7. **Race do acquire fechada:** `inAcquire` nasce sob o mutex;
   fallback decide/abandona/retira swapchain sob o mesmo
   mutex. Timeout acorda a thread.
8. **Contadores de gate no log:** `asm`, `hotpin`,
   `victimhot`, `resetdefrag`, `refusethrash`,
   `variantevict`, `hudredraw`, `cpuskip`, `bounds`,
   `epochmis` por janela de 30 presents.

## Gates antes de qualquer entrega

- [ ] Teste puro do padrão do log (`test_rt26_pure`): atlas
      fragmentado + dois 576×576 quentes, rollback, pin,
      contenção, variante, HUD fullscreen+redraw, bounds.
- [ ] Host ASan/UBSan nos testes aplicáveis + golden CRC
      `D1195719`.
- [ ] TUs afetadas com `-Wformat -Werror=format` (formato é
      fatal; truncamento histórico só declarado).
- [ ] `tools/sync_recomp.sh` + `--check`; manifest recomp
      regenerado/conferido.
- [ ] Build só em `build/switch` (nunca `build/switch-gsnull`),
      archive fresco, `elf2nro --nacp`, TMPDIR em disco,
      um ninja por vez.
- [ ] Strings do NRO: `urban v30.1`, `GS-GPU`, labels rt26,
      contadores novos; ausência de `urban v13`.
- [ ] Revisão adversarial separada da pilha + revisão GPT
      pelo pai. Sem parecer de verdade = sem entrega.
- [ ] Commit local + snapshot público limpo (sem ISO/NRO/
      assets/segredos) commitado e pushado.

## Gate do próximo log/hardware

Rodar `tools/check_rt26_log.py <log>` (janelas de combate):
`unprot=0`, `victimhot=0`, `resetdefrag≤1`/janela,
`reupload≤10`, `tex_kb≤16384`, `bounds=0`, `dead=0`,
`direct_win≥24/30`, `stale/snapinv=0`, pacing sem cauda
recorrente de 250 ms. Comparar ms só mesmo clock/cena.

Teste controlado (se GPT liberar): combate por minutos sem
crash, flicker zero/quase zero, HUD de dano/vida/especial
corretos na tela, cenário sem partes bugadas, `hudgpu`
refresh>0 se HUD estiver no caminho GPU. Qualquer item
vermelho = não é integração estável nem distribuição; volta
p/ diagnóstico com o log inteiro lido e específico.

## Regra permanente daqui pra frente

Crash/bug novo ⇒ (1) ler log inteiro, (2) separar provado de
hipótese, (3) reproduzir o padrão em teste puro quando
possível, (4) contador nomeado + contenção que não mascara,
(5) gate objetivo no próximo log, (6) revisão separada,
(7) registro append-only em `docs/LICOES.md`. Sem isso, a
build não sai — mesmo que “pareça” corrigida.

## rt28b (bloqueio GPT rt28: adiado descartado no skip)

Defeito provado por leitura: em `direct_present_prepare5()`
o caminho `skip_reason != None` executava
`held_redraw.clear()` sem recolocar `hud_deferred` (o
sucesso recolocava). Refresh recusado descartava a
atualização HUD adiada → parte velha no held (pisca
residual). Auditoria dos demais clears: epoch mismatch
(descartava silencioso), snapshot aceito (consumo legítimo
sem contador), `held_clear_tracking`/kill (descarte sem
nome); early-returns de flush/fence/snapshot-preto/fallback
não limpavam, mas sem prova nem contador.

Prevenção implementada: `gpu_hud_accum_settle()` puro é o
único ponto de clear do acumulador. Só consome após
aplicação confirmada (refresh com fence OK ou snapshot
aceito); skip/falha/fallback retêm tudo e recolocam o
adiado explicitamente; descarte legítimo (epoch mismatch,
sink morto) devolve contagem p/ contador nomeado
(`hudretain_win`, `hudfailretain_win`, `hudrestore_win`,
`huddiscard_epochmis_win`, `hudsnapconsume_win`,
`hudkilldiscard_win`, `hudpend`). Teste puro
`test_rt28b_pure` força skip com adiados e prova pendência,
falha snapshot/fallback sem perda, aplicado/snapshot
consome, descarte nomeado. Gate `tools/check_rt28b_log.py`:
`huddefer_win>0` sem retain/failretain/restore = falha
(perda silenciosa); `hudkilldiscard_win>0` = falha.

## rt29 (log dg6p rt28b: degradacao tardia)
Provado: tex_dec 1100-1500/janela x tex_up 42-156 (decode
pre-atlas de residente subido), victimhot 60-94 com
reset/refuse=0 (veto quente so existia no assemble;
alloc_evict/multi expulsavam), huddrop 11k sem nome por
classe, draw26/complete4 stale9 com gsQueue 8/8.
Prevencao: decode sob demanda pos-atlas (decskip_win),
veto quente em toda eviction LRU/multi (hotblocked_win,
contencao reset-cooldown/recusa volta a disparar, pin
65536px cobre 320x320), HUD coalescido na coleta com
classe0 indespejavel e despejo por classe, drawstreak_max
nomeado. Gate tools/check_rt29_log.py: texdec_win<=300,
decskip_win>0, victimhot=0, huddrop0_win=0,
huddrop_win<=2500, reset nao repete <5 janelas e
reupload/tex_kb so estouram na janela do reset, stale0,
pacing/direct como antes. Tela do Joao decide o resto.
