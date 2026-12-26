# Pisca rt53 — combinada: TODAS as causas 2–8 de uma vez

Base: rt52 (`a4e3a8b`, depth bias GEQUAL), melhora mínima
na tela do João, gate OK. Ordem do João em 26/12/2026:
atacar TODAS as causas restantes de uma vez só, uma build
combinada. Identificador no log (pedido dele):
`id=rt53-all-causes-2-8` em GS-PRESENT, GS-LOGFULL e
GS-RT53 barrier. Missão 2: watchdog morto na rt52m;
próximo log/fsync/IPU/áudio em equipe separada depois.

## Frentes (mapa rt52 itens 2–8)

2. **Fill-rule/subpixel**: tri não-sprite expande 1/64 px a
   partir do centroide (`gpu_rt53_fill_expand_px`), fechando
   seam de 1 ulp do transform NDC float entre triângulos
   vizinhos. Sprite exato fora (borda inteira não cruza o
   centro do pixel). Contador `fill`.
3. **Atest × early-Z**: batch com segmento atest recusa
   contado (`GpuSinkRefusal::Atest`) e replay CPU bit-exato;
   discard GPU fora do caminho. Log rt52: atest=0 na cena —
   contador `atest seen/refused`, gate exige refused==seen.
4. **Atlas alloc_fail/evict**: memo de chave de textura
   desligado; hash de conteúdo inteiro em todo batch
   texturizado, nunca hit velho por memo. Contador `atlas`
   (rehash). Log rt52: alloc_fail ~0–3/janela, evict ativo.
5. **Seed/merge subrects**: todo segmento semeia cor (e
   depth se usa Z) e o subrect vira o bbox inteiro do run —
   sem gap não-semeado marcado válido. Contador `seed`.
   Custo declarado: seed/readback sobem.
6. **Refresh defer residual**: rects fresh do held
   coalescem (união ≤ soma das áreas) antes da fatia
   cap128 da rt44 — menos rects, mesmo px, menos adiado.
   Contadores `refresh merged/deferred`. Log rt52:
   huddefer_win=0, hudpend 18–33.
7. **Interpolação float UV/cor**: UV +1/512 texel em tri
   texturizado não-sprite (`gpu_rt53_uv_epsilon`), o floor
   não cai no texel anterior por erro float na borda
   inteira. Contador `interp` (vértices).
8. **Feedback/textoobig ordem**: TODA recusa cruzando dirty
   residente faz flush ordenado completo
   (`materialize_all(true)`) antes do replay CPU — rt48 era
   só BlendReal e cross=0 no log rt52. Feedback
   19–27/janela e textoobig ativo no log rt52.
   Contadores `order cross/flush/kept`.

Mantidos da base: HUD refresh cap128 (rt44), blend real
replay CPU (rt47b), flush ordenado BlendReal (rt48), Z
efetivo (rt49), depth bias GEQUAL (rt52), atlas/ABA/
captura. Labels rt53; `rt53all_win=fill/atest/atlas/seed/
refresh/interp/order` por janela.

## Gate

`tools/check_rt53_log.py`: identificador obrigatório nas
três linhas, rejeita labels rt52 e anteriores; proteções
rt52 (blend replay janela, bias GEQUAL, barrier, snapd=0,
mat_fail=0, view held, hudrefresh); janela com blend
refused>0 exige fill>0, atlas>0, seed>0, interp>0;
atest refused==seen; order flush>=cross. Sintético (log
rt52 relabelado + rt53all injetado) OK; log rt52 real
rejeitado nomeado.

## Leitura

Mesma cena/clocks da rt52, menu start (não regredir),
cenário/HUD que piscam preto, log completo + gravação.
Preto menor/sumido = alguma das 2–8 participava (build
combinada não separa qual — ordem do João). Igual/pior =
mapa 2–8 morto como aplicado. Correção NÃO declarada sem
tela do João; revisão pai/GPT decide o teste.

## Build/provas

Host `test_gpu_sink_plan` OK (CHECKS rt53 novos), golden
D1195719. Sync recomp OK + `--check` OK. Rebuild limpo
completo 90 TUs só `build/switch` da árvore recomp,
`-Wformat -Werror=format`, archive 74 membros, relink
libdeko3d não-debug, elf2nro --nacp. Artefato e hash no
commit; NÃO entregue.
