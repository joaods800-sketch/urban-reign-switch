# Sistemas do jogo — evidência e desconhecidos (P0)
[FATO]/[HIPÓTESE]/[DESCONHECIDO]. Nenhuma estrutura inventada.

| Sistema | Estado | Evidência workspace | Desconhecido |
|---|---|---|---|
| Memória/alocador guest | [HIPÓTESE] | sp alto, threads=6, RAM rdram no runtime, mem host 3186/3189MB | heap, alocador, pools, fragmentação guest |
| Entidades | [DESCONHECIDO] | combate roda na tela (João) | estrutura, spawn, lifetime |
| Animação | [DESCONHECIDO] | observação visual; cutscene engasga | esqueleto, clips, blend, timing |
| Física/colisão | [DESCONHECIDO] | gameplay de luta observado | solver, hitbox, timestep |
| IA | [DESCONHECIDO] | inimigos em combate (tela) | estados, percepção, dificuldade |
| Áudio | [FATO parcial] | CRI ADX via IOP/SPU citado; audio ready=0/dropped em logs | mixagem, sync, se toca correto |
| Arquivos/fases | [FATO parcial] | ISO+SLUS carregam; missão 2 carrega (João 23/12); 977 falas v_*.adx em DVD001.AFS (registro dublagem) | formato fases/assets, streaming, save |
| Renderização | [FATO] | src/gs + deko3d_sink + present/held; golden D1195719 | equivalência visual completa (flicker/preto abertos) |
| Cutscene/IPU | [FATO parcial] | IPU em logs/docs; filme engasga | decoder definitivo (NVDEC GPL aguarda João) |
| Input | [FATO parcial] | INPUT present_n/latência nos logs; padrão PlayStation (regra) | equivalência completa de comandos |
| Save | [DESCONHECIDO] | sem evidência funcional | formato, slots, corrupção |

Conclusão P0: sistemas guest seguem caixa-preta observada pela tela/log. Fidelidade de gameplay/física/IA/animação NÃO está provada; só boot/combate/HUD parcial têm evidência.
