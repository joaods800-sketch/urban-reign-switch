# P2 Desempenho — gargalo quantificado + 1 mudança isolada (25/12/2026)
Sem veredito do João, sem declarar ganho sem medição. Comparação só
mesmo clock (1581/460); cena de combate não idêntica entre sessões.

## Gargalo dominante [FATO, janelas GS-LOGFULL ativas, 30 presents]
Medianas por janela ativa (seed+rb+merge / wall; por present):
- w1g6 rt26: seed 100ms, rb 355ms, merge 232ms; 23,4% do wall;
  21,6ms/present; seed_kb med 48,9MB, rb_kb 64,9MB por janela.
- 390v rt27b: seed 109, rb 362, merge 183; 21,6%; 21,3ms/present.
- dg6p rt28b: seed 110, rb 360, merge 199; 19,8%; 22,4ms/present;
  fila GS 8/8, gsw ~99% na degradação (worker é o teto).
- 4ooz rt29: seed 180, rb 384, merge 212; 19,7%; 25,1ms/present.
Ou seja ~1,7MB seed + ~2MB readback por present, quase frame
inteiro cor+depth indo e voltando CPU↔GPU a cada present, com o
worker GS saturado (fila 8/8). Direct quase nunca apresenta
(cum 18/955 numa janela dg6p): feedback força materialize.
Este é o gargalo dominante; pacing de combate 83–176ms NÃO se
resolve com micro-otimização de CPU — exige reduzir o vai-e-volta
(autoridade única na GPU / menos feedback), mudança arquitetural
que só se prova em A/B mesma cena/clock na tela do João.
Não implementada aqui: sem prova de tela, seria declarar ganho
sem medição e arriscar fidelidade (HUD/flicker/preto abertos).

## Mudança isolada aplicada (medida em host, equivalência provada)
Materialize registrava páginas escritas com vetor de duplicatas +
sort + unique a cada merge (~13,5 materializes/present no dg6p:
mat=28457/2100 presents). VRAM tem 512 páginas: substituído por
GpuPageBitset (8×uint64, sem alocação na acumulação), produzindo
a MESMA lista ordenada única para note_write_pages e subtract do
outro epoch. Semântica idêntica por construção + oráculo
test_p2_pages_bitset (wrap 511, PSM16 page_h64, rect vazio/
negativo) em test_gpu_sink_plan.
Antes/depois host (-O3, 128 rects cor+depth, 280 páginas únicas,
200k chamadas, 3 repetições): vetor+sort 7,1µs/chamada →
bitset 2,4µs/chamada (~3×; ~63µs/present em escala host a
13,5 mat/present). **Ganho no Switch/pacing NÃO declarado**:
é ~0,06ms contra pacing ~100ms; vale como remoção de alocação/
sort do caminho quente do worker, não como otimização do gargalo.
Alternativa testada e descartada: gpu_z24_quantize sem double
(oráculo 21,4M valores idêntico, mas 44–47 vs 75–84 Mpx/s host —
mais lenta; não aplicada).

## Verificação
- Host ASan/UBSan: ctest 21/21 antes; test_gpu_sink_plan OK
  depois (com p2_pages_bitset), golden_crc D1195719 intacto.
  Build host completo com -j deu OOM na VM (cc1plus killed);
  rebuild serial dos alvos afetados OK.
- Sink Switch (devkitA64 backup, -Wformat -Werror=format):
  compila, deko3d_sink.o 303104 B (antes 303784 B),
  sha256 78c017a36124164e250fa9bd2fe83c0d66f9702e0cfb4cec9eb2f2f986edba31,
  strings GS-GPU-SINK presentes, 2 warnings pré-existentes
  (misleading-indentation raster.hpp, unused psm) sem relação.
- NRO do jogo NÃO gerado/entregue (build do jogo fora do repo;
  build/switch é o demo). Nada entregue ao João nesta etapa.

## Classificação da auditoria desta etapa
APROVADO COM RESSALVAS (mudança isolada equivalente e medida em
host; gargalo dominante quantificado mas NÃO atacado — segue
BLOQUEADO até A/B mesma cena/clock na tela do João; 30fps em
combate segue não provado).
