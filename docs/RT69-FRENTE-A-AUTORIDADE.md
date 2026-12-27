# rt69 Frente A — autoridade única RT residente, present único

Base dc64c37 (rt68), branch rt69-autoridade. Estudo
`proactivity/2026-12-27-pc-estudo/RELATORIO.md` (GPL só ideia,
reimplementação limpa deko3d). Correção NÃO declarada sem
tela/gravação mesma sessão no Switch do João; sem NRO final.

## Eliminado do caminho quente

1. **Materialize antes do direct (rt37)**: `materialize_all`
   (readback+merge) antes de todo direct não-Held, por present,
   só para sincronizar RT→VRAM. Autoridade única não sincroniza:
   present lê o RT residente. `gpu_rt37_materialize_before_direct`
   agora é sempre false.
2. **HUD refresh sobre held (rt24 strips CPU + rt24b rects GPU)**:
   compunha HUD novo sobre cena velha (imagem que nunca existiu
   no guest, hud_divergent). Bloqueado por gate puro
   `rt69_hud_refresh_onto_held_allowed()=false`, contado
   `rt69_hud_refresh_blocked`; HUD entra no RT no mesmo frame
   guest da cena e aparece no snapshot completo seguinte.
   Acumuladores HUD liquidados no próximo snapshot (existente).
3. **Fallback CPU em fase de desenho com autoridade mesma
   chave**: held expirado (idade > gate rt56d) ou prepare do
   frame novo falhando repete a autoridade completa (mesma
   imagem, fonte única) em vez de Live parcial ou
   materialize+scanout CPU (source_switch + readback/merge).
   Teto de streak 600 presents; estourado, bootstrap CPU.

## Unique honesto

Só snapshot completo novo aceito, conteúdo mudado, exibido pela
autoridade (`rt69_unique_candidate` + candidato rt68). Repeat,
bootstrap e parcial nunca contam.

## Teto provado/declarado (não eliminado nesta frente)

- Barreira sem touch (acesso CPU desconhecido) e Materialize
  explícito (ReadVram/present CPU) ainda materializam full:
  quem chama precisa da VRAM CPU. Contado por motivo
  `rt69_full_mat_ceiling[cpuprim/xfer/materialize/flagoff]`.
- Sem autoridade residente (boot/chave nova/sem snapshot) o
  bootstrap CPU segue, contado `rt69_cpu_fallback`.
- Seed de gaps no direct/snapshot e readback parcial exato de
  barreira com touch seguem existindo (frentes de textura/
  blend/barrier atacam a frequência); gate mede o resultado.

## Gate

`tools/check_rt69_log.py log --baseline-kb=<seed+rb rt68 janela
mesma cena/clock>`: seed+rb <5% da base, matpartial=0,
hudrefresh/hudgpu=0, live parcial=0, source_switch <1%,
janela combate presents>=900. Sem baseline reprova (lição rt67).
Selftest do gate passa; log rt68 rejeitado.

## Prova host

- `test_rt_authority` novo (present/HUD/unique/barrier/gate).
- `test_gpu_sink_plan` atualizado (rt37 eliminado), exact 2016 /
  amplo 197 intactos, golden CRC D1195719.
- Sink deko3d compila+linka p/ Switch
  (`tools/build_deko3d_sink_switch.sh`), warnings pré-existentes.
- Backend: sem TU host no worktree (gs_backend.h externo);
  diff revisado, id/log rt69-autoridade.
- Suite host: 16 binarios compilados e OK (incl. alterados);
  TUs pesadas restantes nao compilaram nesta sessao por carga
  da VM (frentes paralelas), codigo delas inalterado.
