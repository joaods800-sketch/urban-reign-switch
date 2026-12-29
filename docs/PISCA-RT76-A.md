# rt76 frente A gráfico/atlas (id=rt76-tudo-combinada)

Worktree `urban-rt76a-wt`, branch `rt76a-grafico`, base rt75
final `33f8e3a`. João recusou rt75 sem o melhor dos projetos
abertos (relatório 28/12/2026). Sem Eden, sem GPL/NVDEC:
CTTR-NX e GT4 Revisited são MIT — ideias adaptadas em código
limpo próprio, sem copiar fonte. **NÃO entregue ao João.
Correção NÃO declarada** — só tela/log/gravação mesma sessão,
mesmo clock/cena, declara. Preservados: combate rt74 suave
sem pisca, áudio que pegou, HUD vida intocado, held180/
grace3, Live parcial bloqueado, black guard só fbw==0,
contador só quadro novo, sprite dual CPU rt75, shelf
materializada rt75, golden D1195719.

## O que entrou

1. **CTTR pools kept × transiente** (`GpuTexAtlasT` em
   `src/gs/gpu_sink_plan.hpp`): slot ganha `kept`. Sprite
   (menu/HUD/Capcom) entra no pool kept até o teto de 1/4 do
   atlas; hit de sprite residente promove (`mark_kept`,
   upload persistente). Tri/combate/feedback é transiente e
   **nunca expulsa kept** (`rt76_kept_blocked`); alloc kept
   prefere vítima transiente (custo ×16 no assemble, rank+3
   no multi, desempate no alloc_evict) e só expulsa kept do
   próprio pool como último recurso. Variante velha
   (`evict_key`, o varevict da rt74) nunca expulsa kept.
   Defrag de contenção vira `reset_keep_kept`: kept sobrevive,
   transiente vira free em quarentena.
2. **CTTR proteção do batch corrente**: `batch_keys` no atlas
   (sink registra a chave ao agregar, limpa no flush);
   nenhuma expulsão (alloc_evict/multi/assemble/evict_key)
   tira entrada do batch, além do protect explícito que já
   existia (`rt76_batch_blocked`).
3. **CTTR guarda de serial + GT4 fence+3 presents**: slot
   guarda `use_serial`/`use_present` do último submit que o
   amostrou (`note_submit` no flush, serial = `seq` do sink;
   `note_present` via backend a cada Present, vtable
   append-only em `GpuDrawSink`). Vítima expulsa entra em
   quarentena: o espaço só reusa quando o fence passou do
   serial (`note_fence_done(seq-3)`, anel de 3 fences) **e**
   passaram 3 presents desde o uso. Quarentena conta do
   último uso submetido (o hazard real é a GPU ainda
   amostrando), não da expulsão: vítima fria LRU já passou
   fence+3p e reusa na hora; vítima quente bloqueia contado
   (`rt76_quar_blocked`/`rt76_quar_reused`). Slot nunca
   amostrado (`use_serial=0`) não tem hazard e reusa direto.
   Restos de split/coalesce herdam quarentena/use do pai.
   Escape só na contenção pós-flush: espera os 3 fences
   (serial satisfeito) e reusa contado (`rt76_quar_escape`)
   se os 3 presents ainda não passaram — liveness sem
   esconder o desvio.
4. **CTTR snapshot interseção / Exact word-set** (planner
   rt71): `copies_for` copia só `cover ∩ frame − valid`
   (economia contada `rt76_isect_saved_px`: fora do frame +
   já válido) e funde cópias da mesma faixa y com gap ≤64px
   numa CopyImage só (`rt76_word_merged`; gap é scratch do
   feedback, não lido — pixel idêntico).
5. Token `rt76_win=kept_slots/kept_px/kept_blocked/
   batch_blocked/quar_slots/quar_blocked/quar_reused/
   quar_escape/kept_promoted/isect_saved_px/word_merged`
   no GS-LOGFULL. Relabel `id=rt76-tudo-combinada` nos 5
   pontos (GS-PRESENT/GS-LOGFULL/watchdog/barrier/
   presented_fps); tokens históricos rt75/rt74/rt73 ficam.
6. Gate `tools/check_rt76_a_log.py`: id+rt76_win,
   sprite_exact_refused=0 toda janela, combate ≥900
   matpartial0 exact>0, shelf não cega, kept_slots>0,
   quar_reused+quar_blocked>0, isect_saved_px>0,
   unique≥3 em ≥3 linhas. Selftest OK; rejeita os logs
   reais `urban__31__0_4csu.log` e `urban__30__1_1qd2.log`
   (exit 1 nos dois).

## Provas host / build

- `test_gpu_sink_plan` ASan/UBSan (g++ -O1, TMPDIR em disco,
  sem ninja concorrente no mesmo dir): **OK**, incluindo os
  3 blocos novos rt76 (pools kept/batch, quarentena
  fence+3p/escape/vítima fria, interseção/word-set) e toda a
  suíte antiga do atlas/planner. Primeira rodada pegou
  quarentena bloqueando slot nunca amostrado — corrigido
  (`use_serial=0` sem hazard) e reprovado verde.
- `golden_crc` = **D1195719**.
- TU Switch `deko3d_sink.cpp` compilada com devkitA64
  (`-O2 -Wformat -Werror=format`, libnx do backup local):
  rc=0. `gs_novo_backend.hpp` só compila na árvore recomp
  (include `runtime/gs/gs_backend.h`); mudança lá é chamada
  virtual `note_present` + relabel — conferir na integração.
- Gate selftest OK; logs reais 4csu/1qd2 rejeitados exit 1.

## Teto honesto

- Kept é só sprite (menu/HUD/Capcom) com teto 1/4 do atlas;
  textura de combate persistente não promove (promover
  combate encheria o pool e travaria alloc transiente em
  textoobig). Se o menu precisar de mais de 1/4, o excedente
  segue transiente e pode ser expulso — `kept_px` no log
  mostra o teto batendo.
- Quarentena conta do último uso, não da expulsão (GT4
  conta da liberação): para vítima quente os dois coincidem
  a menos de 1 present; para vítima fria o reuso imediato é
  seguro pelo fence, mas é um desvio declarado da letra do
  GT4. Escape de contenção idem, contado.
- `gpu_done_serial = seq-3` é conservador (anel de fences),
  não leitura de fence por slot; pode segurar reuso 1 submit
  a mais, nunca a menos.
- Contadores kept/batch_blocked inflam por varredura de
  candidatos (assemble tenta várias vezes): servem como
  ">0 exercitado", não como contagem de eventos.
- Buddy allocator e identidade por bloco 256B do CTTR não
  entraram (shelf+materialize rt75 segue); word-set é fusão
  de cópias por faixa, não o Exact palavra-a-palavra do
  CTTR no caminho de barreira. Autoridade única GPU segue o
  teto arquitetural.
- Menu/HUD/Capcom sem embaralhar, matpartial=0 em combate,
  unique e pisca NÃO provados no Switch.

## Integração

- Conflitos prováveis com B/C: relabel id nos 2 arquivos
  recomp (threaded/present) e `gs_novo_backend.hpp`
  (note_present + id); `gpu_draw.hpp` vtable append-only.
  Áudio/quit/cutscene não tocados.
- Headers espelhados (`src/gs|integration|platform/*.hpp`)
  precisam de `tools/sync_recomp.sh` na integração; os
  espelhos untracked `recomp/.../ur_novo/` não foram
  tocados aqui.
- Manifest sha256 regenerar na integração (arquivos novos:
  este doc + gate rt76).
