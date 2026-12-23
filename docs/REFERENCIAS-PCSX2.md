# Referências ao PCSX2 (somente leitura, GPL fora do NRO)

Política: lido só para confirmar comportamento do hardware. Código nosso escrito
de forma independente. Nada copiado, nada linkado. Decisão do Victor (19/12/2026).

## Conferido
- [x] Tabelas de swizzle PSMCT32 (blockTable32 / columnTable32): idênticas às de gs/vram.hpp.

## A conferir (ordem de uso)
- [ ] Convenção de centro de pixel e regra de cobertura do rasterizador
- [ ] Arredondamento da interpolação Gouraud
- [ ] Semântica de sprite (cantos, cor do 2º vértice)
- [ ] Tabelas PSMCT16 / PSMT8 / PSMT4 e CLUT
- [ ] Alpha blend (fórmula, PABE, COLCLAMP) e Z-test
- [ ] Regras de linhas e pontos
