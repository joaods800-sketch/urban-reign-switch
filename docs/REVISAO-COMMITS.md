# Revisão de commits e integração (formato obrigatório)
Cadeia linear main conferida; descrição não presumida, diffstat lido.

Commit: f2c9781 (rt28b, local 4085a7b)
Objetivo: skip refresh HUD não descartar hud_deferred.
Alterações: deko3d_sink settle puro único clear, contadores retain/restore/pend, gate rt28b; 11 arquivos +627/−80.
Evidências: teste host; log dg6p HUD voltou a atualizar 17–24/janela; huddrop ~11k segue.
Riscos: Médio — HUD/sink; descarte classe0 ainda possível.
Testes necessários: tela HUD sem piscar, huddrop0=0.
Decisão: LIBERAR TESTE CONTROLADO (já integrado; não produção).
Justificativa: risco delimitado, critério de validação existe.

Commit: b205021 (rt29, local 0829a03)
Objetivo: decode sob demanda, veto vítima quente, HUD coalesce classe0.
Alterações: sink atlas/HUD, gate rt29; 11 arquivos +738/−116.
Evidências: log 4ooz combate 87–175ms, fim cena parada; veredito tela não dado.
Riscos: Alto — atlas+decode+HUD juntos, prova combate aberta (decskip=0 janelas paradas).
Testes necessários: texdec/decskip/victimhot combate, tela.
Decisão: LIBERAR TESTE CONTROLADO.
Justificativa: hipótese medida dg6p, sem prova de correção.

Commit: 10bad35 (P1, local 4a451c1)
Objetivo: watchdog TLS init.
Alterações: gs_threaded_backend +11, check_thread_tls, doc; 3 arquivos +166.
Evidências: check rc1→rc0; rt30 341s sem crash (não prova causa).
Riscos: Baixo no delta; Alto residual — causa crash desconhecida, join shutdown aberto.
Testes necessários: sessões longas repetidas, shutdown.
Decisão: LIBERAR TESTE CONTROLADO.
Justificativa: invariante violado provado; correção isolada.

Commit: 8487759 (P2, local 8ade384)
Objetivo: páginas escritas bitset512.
Alterações: gpu_sink_plan, sink, teste oráculo; 5 arquivos +139/−6.
Evidências: host 7,1→2,4µs/chamada, golden intacto; ganho Switch não declarado (~0,06ms/present estimado).
Riscos: Baixo — equivalência por oráculo.
Testes necessários: A/B mesma cena/clock.
Decisão: LIBERAR TESTE CONTROLADO.
Justificativa: equivalência provada, impacto pequeno declarado.

Commit: 73534a7 (rt30, local 753edf8)
Objetivo: integrar P1+P2, labels/gate rt30.
Alterações: present/backend/sink labels, gate; 7 arquivos +329/−45.
Evidências: tela João — missão2 não carrega, pisca áreas, menus mais fluidos; log z5ml 341s sem crash, combate 80–155ms.
Riscos: Crítico p/ progressão — missão2 quebrada; Alto flicker.
Testes necessários: missão1→2 repetida, gate rt30, stage.
Decisão: BLOQUEAR como produção/estável; teste controlado já feito e reprovado em missão2.
Justificativa: regressão de progressão na tela manda sobre contador.
