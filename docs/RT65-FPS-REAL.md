# rt65 — contador de FPS de verdade (preparado)

Pedido de João em 26/12/2026: contador de fps na próxima
build, em vez do V. Base fecha após o veredito da rt64;
esta frente está preparada sobre a rt64 (`c302afc`) na
branch `rt65-fps-real`, sem NRO entregue e sem correção
declarada.

## O que muda

1. Overlay verde canto superior esquerdo, L3+R3 liga/desliga
   (mantido), texto `<fps> FPS` — sem V, sem N.
2. FPS = presents bem-sucedidos/s medidos na camada de
   present: direct (`presentImageView` após
   `dkQueuePresentImage`) + software (`present()` com blit
   ok). Falha, fila morta e vsync guest não contam.
   Present repetido/held conta: foi apresentado na tela.
   Não é quadros novos de conteúdo.
3. Janela de 500 ms, inteiro arredondado
   (`GpuPresentedFpsMeter`, puro em `gpu_sink_plan.hpp`,
   prova host em `test_gpu_sink_plan`). Chave de upload da
   textura = fps+1: 0 FPS também sobe, re-upload só quando
   o inteiro muda — sem o pisca de décimos antigo.
4. Log 1x/s: `GS-RT65 id=rt65-tudo-combinada presented_fps=N
   presented_total=M window_ms=500`.
5. Gate `tools/check_rt65_fps_log.py`: ≥3 linhas, total
   monotônico estrito, janela 500, fps plausível e >0 em
   alguma linha. Gate da base segue valendo na combinada.

## Leitura no teste

Gravação + log da mesma sessão: contador verde `<fps> FPS`
parado no canto, sem V; valor coerente com a fluidez
sentida e com o pacing do log; L3+R3 some/volta; direct e
fallback CPU mostram o mesmo número sem salto de posição.
