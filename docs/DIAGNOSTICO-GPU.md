# Diagnóstico GPU — por que não assume efetivamente
[FATO] GPU desenha (direct 30/30, atlas 4096×2048) mas frame time combate 80–176ms: CPU saturada no vai-e-volta seed+readback+merge 21–25ms/present (P2), fila GS 8/8, queue_lock 250ms. GPU ociosa esperando CPU sincronizar é o padrão dos logs, não falta de desenho. Objetivo: frame time total com fidelidade; % GPU isolado não conta; VRAM única intacta; fallback funcional não substituído sem prova.

| Hipótese | Evidência necessária | Função | Mecanismo | Teste isolado | Esperado | Reprovação |
|---|---|---|---|---|---|---|
| Seed/rb de frame quase inteiro | seed/rb KB+ms janela | deko3d_sink materialize | 3 autoridades sincronizam | mesma cena/clock, reduzir região | pacing cai proporcional | KB cai, pacing não |
| Fila/worker teto | tempo/chunk estágio | gs_threaded_backend | worker serial 8/8 | timer por estágio | estágio dominante nomeado | tempo difuso |
| Fence/acquire espera | wait_ms, contention | ps2_switch_present | present espera fence | log wait vs pacing | wait explica cauda | wait baixo, cauda alta |
| Atlas thrash/decode | texdec/victimhot/reupload | deko3d_sink atlas | evict/reupload tardio | combate longo rt29+ | victimhot=0, pacing estável | degradação tardia volta |
| Held velho/parcial | stale/epochmis/snapblack | sink held/snapshot | frame velho apresentado | stale=0 sessão | sem preto/pisca tela | stale>0 ou tela reprova |
| Command buffer/flush | submits/batches/draws | sink submit | batches pequenos/fragmentados | histograma batches | submits caem, pacing cai | submits caem sem ganho |
| Blending/depth recusado | refuse_win por motivo | gpu_classifier | batch cai p/ CPU | refuse por motivo janela | recusa dominante nomeada | recusa baixa, CPU alta |
| Framebuffer desatualizado | epochmis, DISPFB chave | present direct | chave/epoch errado | gate chave completa | zero epochmis | epochmis>0 |

Riscos nomeados: tela preta (snapshot parcial), framebuffer velho (held expirado), HUD some/pisca (overflow/descarte), fila envenenada (stream morto rt24b), deadlock (join worker preso, aberto), watchdog (contention 250ms), GPU ociosa/CPU saturada (padrão atual).
