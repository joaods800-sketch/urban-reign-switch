# rt72 frente C — cutscene serve de verdade + census visível

Base: rt71 final `9ce30d5` (`rt71-tudo-combinada`).
Branch `rt72-frente-c-cutscene`. **NÃO entregue ao João.
Correção NÃO declarada** — só tela/log/gravação na mesma
sessão declara. Integração/relabel: `id=rt72-tudo-combinada`
(coordenador; esta frente não relabela).

## Causa provada (código + logs reais)

1. **Zero census no log rt71** (`urban__28__0_xrym.log`,
   14,7 s, boot quebrado, CD só até id=65, frame preto):
   o census `MOVIE-DIRECT` só saía a cada **30 s** no
   present (`ps2_runtime.cpp`). Sessão de 14,7 s ⇒ zero
   census por construção, `why/serve/pres` invisíveis
   justamente no log que precisava nomear o não-serve.
2. **Serve congelaria em `pres=1`** mesmo com o gate rt71
   provando: no log rt70 real (`7u0o`) as pictures chegam
   a ~5,3/s (62 em 11,6 s; guest/feed lento), mas o PTS
   sintético anda a 29,97/s e o relógio mono ancora no
   1º frame. Todo frame chega segundos "atrasado"; a
   regra rt69–71 (`late > 2 durações ⇒ drop_late+repeat`)
   apresentava 1 frame e dropava todos os seguintes —
   tela congelada em repeat, guest nunca volta porque o
   poll "serve" (`why=serving pres=1 rep→∞`). A simulação
   host rt71 assumia produtor/consumidor a 29,97/s e não
   pegava o ritmo real.
3. **1º frame servido velho**: em shadow o ring guardava
   os 3 primeiros frames sem consumidor; ao provar a
   janela (~frame 30) o 1º present era o frame ~2, flash
   fora de sync, além de copiar planos à toa (CPU contra
   unique).

Hipótese (não provada, não mexida): boot preto/CD id=65
do rt71 é frente A/B (guest não chegou ao filme; feed
nunca começou) — esta frente só garante que o census
nomeia `why=no_feed` nesse caso.

## O que mudou

- `src/present/cutscene_ring.hpp` (puro, provado host):
  - `poll`: nunca dropa o frame **mais novo** que chegou,
    mesmo atrasado (é o mais fresco possível; `late_ms`
    no census nomeia a deriva do produtor). `drop_late`
    só quando já existe frame Ready mais novo (burst/
    stall do consumidor ⇒ sync/legenda sem congelar).
    Repeat cobre gaps e o frame serr dropado (PTS pelo
    índice, sem deriva nova).
  - `cutscene_should_push`: frame limpo só entra no ring
    servindo. Shadow observa o gate e descarta contado
    (`shadow_drop`); o frame que prova também descarta e
    o próximo limpo é o 1º servido, fresco. Latch
    pós-serve volta a descartar sem backpressure.
  - `cutscene_why_name`: todo não-serve nomeado —
    `killswitch`/latch/`shadow_only`/`no_feed`/
    `no_frames`/`gate_window`/`gate_low_clean`;
    `serving` só servindo.
  - `cutscene_census_due`: 1º census aos 2 s, depois a
    cada 5 s (em 14,7 s saem 3; rt71 saiu com zero).
- `ps2_ipu_native.cpp`: shadow sem push (acima), census
  com `why=` nomeado + `idx=` + token `rt72c=1`.
  Serr segue fora do ring; supply MB OFF, kill-switch,
  fallback guest/L2 intactos; sem NVDEC/GPL.
- `ps2_runtime.cpp` (**interface indispensável declarada**:
  só a agenda do census): movie-census 2 s/5 s via
  `cutscene_census_due`; hang-diag pesado segue 30 s.
  Sem custo por frame — pisca/HUD/unique intocados.
  Present/quit/áudio não tocados.
- `tools/check_rt72_cutscene_log.py`: exige census com
  `idx/rt72c`, why nomeado coerente com serve, serve=1
  proven=1 why=serving pres>0 closes=1, pres crescendo
  entre censuses servindo e pres acompanhando idx
  (rejeita congelamento pres=1), serr_drop≤serr_ev.
  Rejeita log rt71 (zero census) e rt70 (why=serr).

## Proteção pisca/HUD/missão2/unique

Present/HUD/held180/grace3/Live parcial/black guard/
contador só quadro novo intocados (diff não toca
`ps2_switch_present.cpp` nem sink). Shadow sem copiar
planos reduz CPU/memcpy pré-serve. Census 5 s é linha
~1,5 KB sem custo por frame. Worker só tem backpressure
servindo; latch/shadow nunca seguram o decoder nem o
guest (missão2/save sem caminho novo). Filme servindo
substitui o quad do guest só durante o filme (L2);
legenda queimada no frame segue o PTS; legenda guest
sobreposta, se existir, é teto declarado abaixo.

## Teto honesto

Serve/pres provados só em host (sim ritmo real). Tela/
log/gravação do João decidem: boot precisa chegar ao
filme (frentes A/B), present CSC shader nunca apresentou
frame real, relógio é mono (sem produtor de amostras de
áudio ligado ⇒ deriva vs áudio/legenda guest é a do
produtor, nomeada em `late_ms`), guest segue BDEC/CSC
(L2: ganho é present sem esperar CSC/upload/quad, não
decode). `pres` acompanhando chegada ~5/s ainda é
engasgo se o guest/feed seguir lento — serve não
inventa frame que o produtor não entregou.
