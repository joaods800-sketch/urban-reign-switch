# Auditoria independente — estado rt26–rt29
Formato: evidência · arquivos · reprodução · gravidade · causa · correção recomendada · teste comprobatório.

1. **Morte instantânea no combate sem nome** — Evidência: logs w1g6/390v param sem exceção/stall; João confirmou crash rt26/rt27b. Arquivos: gs_threaded_backend, deko3d_sink, present. Reprodução: combate minutos no Switch. Gravidade: crítica. Causa: [DESCONHECIDA] (abort/fault/OOM/terminate são hipóteses). Correção: stage.txt+fsync já na rt28; falta causa. Teste: crash reproduzido com stage nomeando ponto + correção provada em sessões longas.
2. **Flicker HUD/cenário preto** — Evidência: tela João rt26/rt27b "mesma coisa"; hudrefresh=0 até rt28b. Gravidade: alta. Causa parcial provada: overflow HUD descartava lote; preto parcial não detectado por nz global. Correção rt28b/rt29 sem prova de tela ainda. Teste: veredito João + hudrefresh>0 + stale=0 mesma sessão.
3. **Três autoridades de imagem** — Evidência: seed/rb/merge MB/janela. Gravidade: alta (desempenho+correção). Causa: desenho atual. Correção: autoridade única ou sincronização provada equivalente. Teste: equivalência visual + pacing.
4. **Destrutor join em worker preso** — Aberto desde rt24b. Gravidade: média. Teste: shutdown/restart forçado sem travar.
5. **Cobertura hardware incompleta** — VU0/VU1/scratchpad/timers/SCISSOR/TRXPOS sem inventário. Gravidade: alta para fidelidade. Teste: inventário + referência por componente usado.
6. **Sistemas do jogo não mapeados** — entidades/física/IA/animação/áudio/save sem mapa. Gravidade: alta para declarar port fiel. Teste: mapa + validação física por sistema.
7. **Regressões escondidas por contador** — rt26 anti-thrash ok com tela reprovada; mediana 33ms com média 95ms (rt23c). Gravidade: processo. Correção: gate de tela obrigatório (já adotado).
8. **Build reproduzível** — recomp subset versionado + manifest; runtime completo fora do repo público. Gravidade: média. Teste: build limpo a partir do snapshot.

## Classificação por área
- Boot/menu/entrada em combate: APROVADO COM RESSALVAS (inicia e joga, crasha depois).
- Estabilidade combate: BLOQUEADO (crash sem causa).
- Fidelidade gráfica: BLOQUEADO (flicker/preto/HUD sem prova de correção).
- HUD vida/especial: APROVADO COM RESSALVAS (vida 100% confirmada 23/12; dano pisca).
- Desempenho 30fps: BLOQUEADO (100–176ms medidos).
- Áudio/cutscene/save: BLOQUEADO (sem evidência funcional completa).
- Processo/gates: APROVADO COM RESSALVAS (plano prevenção + revisão GPT bloqueando de verdade).

## Etapas P1+P2 (25/12/2026, sem veredito do João)
- P1 watchdog TLS: APROVADO COM RESSALVAS — invariante violado
  provado por check_thread_tls (rc1→rc0), correção isolada;
  causa da morte instantânea NÃO provada, estabilidade BLOQUEADO
  até sessão longa na tela. Detalhe: P1-ESTABILIDADE-MORTE-INSTANTANEA.md.
- P2 páginas bitset: APROVADO COM RESSALVAS — equivalência por
  oráculo, host 7,1→2,4µs/chamada; gargalo dominante
  (seed/rb/merge ~20–25ms/present, worker 8/8) quantificado e
  NÃO atacado, desempenho BLOQUEADO até A/B na tela.
  Detalhe: P2-DESEMPENHO-GARGALO.md.
