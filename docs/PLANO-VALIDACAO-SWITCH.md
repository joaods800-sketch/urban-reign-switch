# Plano de validação em Switch físico
Build só aprovada com testes críticos no hardware real. Boot ≠ port concluído.
Mesma cena/clocks registrados em toda comparação; log completo + stage.txt sempre; veredito de tela do João registrado literal.

| Área | Teste | Métricas | Critério |
|---|---|---|---|
| Inicialização | Boot frio 3× | tempo até menu, crash | 3/3 sem crash |
| Menus | Navegar todos | input latency, flicker | sem preto/pisca |
| Carregamento | Missão 1 e 2 | tempo load | carrega sem travar |
| Gameplay/combate | 10 min combate contínuo | FPS, frame p50/p95/p99, pacing avg/max | sem crash; p95 ≤33ms p/ declarar 30fps |
| Animações/efeitos | Combos, especiais, transparências | artefato visual | zero bloco/preto |
| HUD | Dano, vida, especial segmentada | hudrefresh>0, stale=0 | sem piscar, vida 100% |
| Áudio | Música, vozes, efeitos | dropouts | sem silêncio indevido |
| Cutscenes | Abertura + missão, Start e sem Start | engasgo, sync | fluida ou limitação declarada |
| Transições/save/retorno | Salvar, voltar menu, recarregar | integridade save | sem corrupção |
| Estabilidade | 30 min sessão | crashes, memória, temperatura/clocks | zero crash |
Coletar sempre: FPS, frame time p50/p95/p99, CPU/GPU (proxy declarado), memória, load, erros gráficos, crashes, travamentos, degradação tardia (janelas finais vs iniciais).
Comparar com build anterior mesmo protocolo; regressão em qualquer área crítica = BLOQUEADO.
