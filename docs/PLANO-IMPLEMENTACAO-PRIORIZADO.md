# Plano de implementação priorizado (nada implementado nesta fase)
Ordem: fidelidade → estabilidade → desempenho. Cada item: hipótese · arquivo/função · teste · critério de integração.
Ciclo obrigatório: inspecionar → hipótese → alteração isolada → compilar → testes → comparar referência → documentar → decidir. Revisão: Claude maestro, depois GPT, depois Gemini, contexto completo/commits; auditoria independente classifica.

## P0 Fidelidade/compreensão
1. Inventário do executável e sistemas do jogo. Hipótese: runtime recompilado cobre sistemas sem mapa. Arquivos: runtime fora do subset + docs. Teste: mapa com endereços provados. Critério: João aprova mapa.
2. Inventário VU0/VU1/scratchpad/timers/SCISSOR/TRXPOS: uso real ou ausência provada. Teste: referência por componente usado.
3. Áudio/save/cutscene: estado funcional provado ou limitação declarada.

## P1 Estabilidade
4. Causa da morte instantânea. Hipótese a testar uma por vez (fault/OOM/terminate). Arquivos: gs_threaded_backend/deko3d_sink/present. Teste: reprodução com stage + sessões 30min sem crash.
5. Flicker/preto/HUD: prova de tela da rt29 antes de nova mudança; se persistir, hipótese isolada por sintoma.
6. Destrutor join worker preso: shutdown provado.

## P2 Desempenho (só gargalo medido)
7. Vai-e-volta seed/readback/merge: hipótese e medição em DESEMPENHO-MEDIDO.md; mudança isolada, antes/depois mesma cena/clock, regressão visual zero.
8. Worker GS throughput/fila 8/8: tempo por estágio antes de paralelizar.
9. Atlas/decode: provar rt29 no combate (texdec/decskip/victimhot) antes de novo delta.
Meta 30fps estáveis só declarada com p95≤33ms em combate no Switch; 1080p interno só depois (decisão registrada), apresentação 1080p já.

## Estado P0 (25/12/2026)
P0 compreensão documental entregue; P0 de inventário de funções/sistemas guest NÃO fechado por falta de símbolos/desassembly no workspace — não declarar port fiel. P1 estabilidade bloqueado até: veredito tela rt29 + hipótese isolada da morte instantânea com reprodução. P2 desempenho segue só com gargalo medido e antes/depois mesma cena/clock.
