# rt69 frente C — cutscene ring + CSC shader + present direto

Base: rt68-tudo-combinada `dc64c37`. Branch `rt69-cutscene-ring`.
**Integração rt69-tudo-combinada:** default ATIVO gated, sem flag
manual (João: implementar tudo) — shadow+ring sempre, serve só
após gate provado; antes/falha, guest apresenta (L2). Kill-switch
`moviedirect.off`/`movienative.off` vence tudo.

## Diagnóstico (relatórios 26–27/12)

Decoder MIT full-frame: 2,74–2,82 ms/frame no host, 300/300, 0 erros
— não é o gargalo. O engasgo é a cadeia serial do guest: CSC CPU por
MB + upload de 1120 tiles 16×16 p/ VRAM + quad GS + present sem ring;
perder um vsync dobra o intervalo. Correção do estudo PC: ring 2–3
frames, CSC fundido no upload via shader, relógio de áudio próprio,
drop/repeat. GPL/NVDEC não integrado (decisão do João pendente).

## O que foi implementado

1. **Núcleo puro** `src/present/cutscene_ring.hpp` (sem deko3d/thread):
   - Ring de 3 slots YUV420 (teto 720×480), PTS sintético
     (índice × duração da sequência, fallback 30000/1001), janela de
     avanço de decode de 120 ms (backpressure, nunca drop silencioso).
   - Poll do present nunca espera decode: frame due mais novo
     apresenta, due antigos dropam (`drop_old`), frame >2 durações
     atrasado dropa (`drop_late`), sem due repete o anterior
     (repeat 2:1 normal separado de `starved`).
   - Quarentena por fence: slot apresentado só volta a Free após ack
     do submit que o amostrou; o último fica p/ repeat.
   - Geração: skip/reset/troca de sequência descarta frames velhos
     (`drop_gen`), nunca apresenta geração anterior.
   - Relógio de áudio mestre (`CutsceneAudioClock`): amostras tocadas
     mandam; sem produtor ou áudio parado >500 ms cai p/ monotônico
     ancorado, sem salto, contado (`drift_stale`). **Hoje o áudio é
     stub** (`ps2_runtime`: "no audren yet"), então o census diz
     `clock=mono` honestamente até a saída real chamar
     `ps2_movie_direct_note_audio_samples`.
   - CSC BT.601 limited com coeficientes exatos do guest
     (`ps2_ipu.c csc_pixel`: 149/128, 204/128, 104/128, 50/128,
     258/128) + referência float do shader p/ prova de paridade.
   - Gate shadow→serve + fallback latched com razão nomeada.
   - Contadores que fecham: `pushed = pres+drop_old+drop_late+
     drop_gen+occ` (campo `closes=` no census).
2. **Shader** `src/platform/shaders/cutscene_yuv_{vsh,fsh}.glsl`
   (triângulo fullscreen sem vertex buffer, 3 samplers R8, CSC no
   fragmento, filtro linear, aspect-fit por viewport). Compilado com
   `uam` do devkitPro (backup devkita64) via
   `tools/gen_cutscene_shaders.sh` → `src/platform/cutscene_shaders.hpp`
   (768 + 768 bytes).
3. **Present direto** em `ps2_switch_present.cpp`
   (`presentMovieYuvInner`): recursos preguiçosos no 1º frame servido
   (staging + 3 imagens R8 + descritores + shader), upload fundido
   copy→barrier→draw CSC no swapchain, fence próprio com timeout
   curto (nunca WaitIdle), mesma fila/mutex do present, overlay de
   FPS via `notePresentedFrame`. Hooks no present direto e no
   software: filme servindo substitui o quad GS naquele vsync;
   starved/falha = guest apresenta (fallback livre, nível L2).
4. **Worker IPU** em `ps2_ipu_native.cpp`: full-frame (MC+saída) só
   com flag; sem flag, records-only idêntico. Frame decodificado →
   gate + ring com backpressure (segura e retenta, teto via stop).
   Census `MOVIE-DIRECT ...` com gate/ring/clock/fallback/closes.

## Flags (arquivo ao lado do NRO, padrão do projeto)

| Flag | Efeito |
|---|---|
| *(nenhuma)* | **AUTO gated** — decode full + ring; serve **só após gate provado** |
| `moviedirect.shadow` | shadow-only: decode full + ring + gate, present intocado |
| `moviedirect.serve` | explícito, idem default auto gated |
| `moviedirect.off` / `movienative.off` | kill-switch, vence opt-in |

Env p/ teste host: `URBAN_MOVIE_DIRECT=shadow|serve|0`.

## Gate shadow→serve (seguro)

Serve exige todos: caminho ativo (auto default ou serve explícito),
90 frames íntegros consecutivos em
shadow (serr=0, dimensões estáveis, hash não-degenerado, índice
monotônico), sem fallback latched. Falha em serve (serr, dims, índice,
3 falhas seguidas de present/fence, guest saiu do filme por 2 s)
latcha fallback com razão nomeada até o próximo filme; reset rearma
shadow, nunca serve direto. Nível L2: guest continua BDEC/CSC com
estado íntegro — fallback a qualquer frame, só volta o quad GS.

## Prova host

`tests/test_cutscene_ring.cpp` (CMake `test_cutscene_ring`, ASan/UBSan):
steady 29,97→60 Hz (apresenta ~todos, repeat 2:1, sem drop), spike de
decode de 150 ms (repete, depois drop_old e volta), overload
(drop_late + repeat), quarentena de fence (slot em voo nunca reusado,
backpressure Full), janela de avanço/dims/geração, relógio de áudio
mestre + fallback mono sem salto, gate (89 não basta, 90 prova, shadow-only não serve, auto_default
serve só provado e rearma no filme novo, serr/kill/índice/dims
latcham nomeados), paridade CSC
shader×guest ≤1 LSB em grade amostrada, aspect-fit, hash estável.

## Limites honestos / próximas fatias

- **Sem prova no Switch** (sem NRO nesta frente): custo real de
  decode full no Tegra, fence/deko3d do draw e legenda overlay GS
  (queimada vs overlay) só a tela do João prova. Staging único do
  present do filme espera o fence anterior (curto) — se isso
  serializar demais, fatia seguinte é staging por slot do ring.
- **Gate é de integridade, não de pixel vs guest**: hash amostrado do
  frame nativo + serr/dims/índice. Comparar com a saída CSC do guest
  exige tap do CSC (fatia 1 do desenho 24/12) — antes de promover
  serve a default, esse hash tem que bater o filme inteiro.
- **Relógio de áudio sem produtor**: API pronta, áudio stub hoje;
  `clock=mono` no census até a saída real reportar amostras.
- Feed fantasma do DMA online (serr) herdado: em full-frame vira
  serr/frame errado — o gate latcha e o guest segue; shadow primeiro
  é exatamente p/ medir isso sem tocar a tela.
- B-skip no decoder: só se medição no Switch pedir (fatia 4).
