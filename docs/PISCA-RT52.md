# Pisca rt52 — mapa novo: igualdade/precisão do depth test real

Base: rt49 (`392a48b`), menu start 99% perfeito, cenário pisca
preto em algumas áreas, HUD às vezes. Rt50 (blit nearest)
regrediu o menu; rt51 (swapchain RGBX8/alpha do frame) igual
no cenário/HUD e menu com impressão de piora. Ambas mortas,
base volta à rt49.

## Mortas (não voltam sem evidência nova)

Graça/snapblack do held, alocador guillotine, held-view,
materialize pré-direct, barrier Full, barrier Fragments,
fonte única, captura só fase completa (causa principal),
recaptura held expirado, refresh HUD sem cap, cena no
refresh, blit nearest, alpha/formato do frame. Fatos que
mandam: sem GPU pisca sumiu (rt33); direct off melhorou mas
restou menor (rt35); refresh HUD inteiro cap128 = melhora
absurda (rt44); blend não-identidade replay CPU = melhora
considerável (rt47b); flush ordenado = alguma melhora (rt48);
menu 99% na rt49 com z fixed=0 no log (Z residual não
exercitado, melhora não atribuível a ele).

## Mapa novo (causas ainda não testadas)

1. **Igualdade/precisão do depth test real (rt52, atual).**
   Survey antigo: ZTST só ALWAYS/GEQUAL (GREATER=0). CPU
   interpola Z inteiro afim, GEQUAL passa no igual; GPU
   interpola z01 float no rasterizador — superfície
   coplanar/redesenhada pode cair abaixo do Z guardado e
   GEQUAL rejeita = buraco preto intermitente em cenário/HUD.
2. Fill-rule/subpixel: gaps pretos entre triângulos vizinhos
   (raster GPU × GS), seams que piscam com a câmera.
3. Atest dual-pass × early-Z: profundidade escrita em pixel
   que o discard deveria preservar.
4. Atlas: alloc_fail/evict servindo texel velho/preto.
5. Seed/merge por subrects: gap não semeado marcado válido.
6. Held refresh defer residual: huddefer_win 34–45/janela e
   hudpend ~54 no log rt49, mesmo com cap128.
7. Interpolação float de UV/cor: floor de texel na borda.
8. Feedback recusado (12/janela) e textoobig: replay CPU
   fora de ordem com o desenho GPU vizinho.

## Experimento rt52 (uma mudança)

Depth bias constante positivo (`dkCmdBufSetDepthBias` 32,
slope 0, clamp 0; maior = mais perto no GS) só em segmento
com ztest GEQUAL real (`gpu_rt52_depth_bias`). ALWAYS e
zwrite-sem-teste intactos. HUD cap128, blend replay, flush
ordenado, Z efetivo rt49, atlas, ABA e captura intactos.
Labels rt52; `rt52bias_win=gequal/bias` por janela.

Ressalva de sinal: convenção padrão (GL/Vulkan) soma o bias
à profundidade. Se o Tegra/deko3d inverter, a tela piora —
piora mata o experimento como aplicado, não prova sozinha
que igualdade de depth é inocente.

## Gate

`tools/check_rt52_log.py`: toda LOGFULL ≥900 com blend
refused>0 exige gequal>0 e bias>=gequal na janela; blend
replay completo drawn=0; ordem flush>=cross por janela e
cross>0 no conjunto; barrier>0, snapd=0, mat_fail=0,
hudrefresh>0, view held>0, sem morte, rejeita labels
rt51/rt50/rt49. Z fixed contado, não gate.

## Leitura

Mesma cena/clocks da rt49, menu start (não regredir os 99%)
+ áreas do cenário/HUD que piscam preto, log + gravação.
Preto menor/sumido com gate OK = igualdade de depth
participava. Igual/pior = bias morto como aplicado, próximo
corte fill-rule/subpixel (mapa item 2). Correção NÃO
declarada sem tela do João.

## Build/provas

Host `test_gpu_sink_plan` OK (7 CHECKs rt52 novos), golden
D1195719. Gate sintético (log rt49 relabelado + bias
injetado) OK; bias insuficiente FALHOU nomeado; log rt49
real rejeitado nomeado. Sync recomp OK + `--check` OK.
Rebuild limpo completo 90 TUs só `build/switch` da árvore
recomp, `-Wformat -Werror=format` rc0 (threaded -O3, sink
-O2, resto -Og), archive fresco 74 membros, relink
libdeko3d não-debug rc0, elf2nro --nacp rc0. Strings
`GS-PRESENT/GS-LOGFULL rt52`, `rt52bias_win`, `GS-RT52
barrier` presentes; rt49/rt51/blit=nearest/RGBX8 ausentes.
Artefato `entrega-jogo/urban-gpu-rt52.nro`, 90.955.832 B,
sha256 `95db18db180dd2a21fb61a1d81fb36040dd839ffd9a5a43fe2a016f3d52f4886`.
NÃO entregue; revisão pai/GPT decide.
