# Urban Reign — Switch (recomp, projeto novo)

Recomp/port de Urban Reign (PS2) para Nintendo Switch, reiniciado do zero em
19/12/2026. Este repositório existe para revisão externa (humanos e IAs) do
código e do problema atual de GPU — commits locais são a memória do projeto.

> **Sem ISO, sem NRO, sem assets do jogo.** Nenhum arquivo da Namco entra
> aqui. Para rodar qualquer coisa é preciso a sua própria cópia do jogo.
> A árvore de recompilação que consome este backend GS não está neste repo;
> aqui está o backend GS novo (`src/`), os testes host (`tests/`), as
> ferramentas (`tools/`) e a documentação/decisões (`docs/`).

## Estado em 23/12/2026 (noite)

- Jogo abre, luta, missão 2 do modo história carrega no Switch real.
- HUD de vida aprovado pelo dono ("100%"); barra de especial segmentada
  corrigida (causa: prims AA1 descartadas; `skip_aa1=0` no log).
- Fluidez ainda fora da meta: combate em `present_int` p50/p95 ≈ 50/75 ms
  no caminho CPU (meta: ≤33 ms/frame = 30 fps padrão PS2; 1080p depois).
- **Problema atual: a GPU quase não trabalha.** Com overclock de GPU em
  921 MHz, no jogo ela fica em ~400 MHz e ~2% de uso, CPU em 98%.
  A GPU está faminta: a CPU segura o trabalho e a alimenta em micro-rajadas.

### Linha do tempo GPU (logs reais no Switch)

| Build | Resultado |
|---|---|
| bringup isolado | fence OK → clear OK → copy pendurou e envenenou o present (tela preta). Gate refeito em degraus 2B buffer→buffer, 2C buffer→imagem, 2D imagem→buffer, 2E repetição |
| gate3 | GPU desenha de verdade: 986 submits, `dead=0`, mas seed+readback de 2,2 GB na sessão (≈2,2 MB/submit fullscreen ida+volta); present 50/75/150 ms, ms **maior** que CPU |
| rt (RT residente/epoch) | present 50/100/150; seed/readback não caiu (2,58 GB); `refuse_tier=1.179.493` |
| rt2 (clamp REGION_REPEAT) | `refuse_clamp=0`, mas `refuse_tex=416.464`, `tex_kb=0`; present 50/75/100 |
| rt3 (teto textura 1024) | atlas T4 512×1024 era recusado pelo teto 512×512; corrigido, mas apareceu **artefato preto** e o fps caiu: present 50/150/251, `tex_kb=0`, 551 submits |

### Diagnóstico consolidado (revisão GPT + Gemini, 23/12)

- `tex_kb=0` é o sinal principal: textura não está chegando ao upload/draw
  da GPU, então o trabalho pesado nunca sai da CPU.
- Artefato preto = problema de correção (bind de textura recusada/evictada,
  epoch/bbox não invalidado, draw antes do fim do upload, barrier/flush).
- Ordem segura: **texture first** — instrumentar o ciclo completo da textura
  (request→validação→cache→upload→fence→bind→draw) com motivos de recusa;
  upload mínimo real com fence e quad conhecido comparado à CPU; só então
  triângulos opacos texturizados, sprites, blending, Z. RT residente por
  epoch e readback fora do caminho quente; nunca bind de textura recusada
  (fallback CPU contado, nunca silencioso); LRU respeitando fences.
- Não apagar o rasterizador CPU ainda: ele é o fallback e a autoridade de
  imagem. Otimização de CPU aposentada pela GPU só sai em fatias, depois
  de equivalência visual provada.

## Arquitetura / regras

1. **VRAM única é a autoridade de imagem.** Nada de duas cópias de VRAM;
   GPU desenha e devolve para a mesma VRAM (seed/draw/merge) até o RT
   residente provar equivalência.
2. **Blocos/artefatos primeiro, fps depois.** Zero artefato é o portão nº 1.
3. Metas: 30 fps estáveis (20 é marco), 1080p é a maior meta. Entrega só
   a ≤33 ms/frame provado no Switch em combate (p95, não só mediana).
4. Nenhuma sonda/diagnóstico automático ligado por padrão que possa travar
   o console; watchdog desliga o sink GPU e volta pra CPU.
5. Só MIT/zlib/BSD linkáveis no binário; GPL (PCSX2, vcs_nx, celosia-nx…)
   é só referência de desenho, nunca código copiado.
6. Golden de regressão: CRC `D1195719` (`tests/test_gif.cpp`).

## Estrutura

- `src/gs/` — core GS: VRAM, raster CPU, pixel pipe, classificador GPU
  (`gpu_classifier.hpp`), plano do sink (`gpu_sink_plan.hpp`)
- `src/platform/` — sink deko3d (`deko3d_sink.cpp`) + shaders
- `src/integration/` — backend que liga o core ao recomp
- `tests/` — testes host (equivalência pixel a pixel CPU × sink-modelo)
- `docs/` — lições (`LICOES.md`), classificação GS→GPU
  (`PASSO2-CLASSIFICACAO-GS-GPU.md`), sink (`PASSO2-SINK-DEKO3D.md`),
  referências e contexto

## Testes host

```sh
cmake -S . -B build-host && cmake --build build-host && ctest --test-dir build-host
```

Teste host prova lógica/equivalência; **não** prova raster Tegra nem ms.
Fluidez só se mede no Switch real, mesmo clock e mesma cena.
