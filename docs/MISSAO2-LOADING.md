# Missão 2 não carrega — equipe missão 2 (isolada do pisca)

Ordem João 25/12/2026: equipe separada do pisca, depois junta as duas.
Arquivos desta equipe: `docs/MISSAO2-LOADING.md`,
`tools/check_missao2_log.py`. Nenhum arquivo held/direct/HUD tocado.

## Fatos provados (log rt30 `z5ml`, 341 s, veredito João)

- CD saudável: `cdReq total=198 fail=0`, callback/status mortos como
  suspeitos (`cbRegs=0 stCalls=0`, igual ao log 23/12 que carregou).
- Carga parou cedo: só 2 arquivos de fase (#192, #196) e depois só
  streaming de áudio. O jogo parou de pedir arquivos.
- Fim: `dma=643597 gif=53901` congelados, stale30 sustentado,
  vsync 59,9/s, `csr=0x6108 AB9=127 cri(2e2c=1)`, sifEntries vazio,
  thread1 pc=0x2dfa14 inv=1, thread5 pc=0x2fa818.
- Assinatura igual ao travamento pós-filme 20/12
  (`docs/TRAVAMENTO-FILME-20261220.md`), mas sem STR preso
  (`gif chcr=0x70000045`, pendGif=0, emptyDma=3).

## Hipóteses (nenhuma provada)

1. Guest esperando sinal de fim de stream/skip CRI ou flag B.
2. Regressão de timing desde a build 23/12 que carregou
   (sink/direct/present_async/mtvu novos; nenhum log rt24–rt29
   chegou à missão 2).
3. Callback de áudio IOP nunca chegando (sem contador).

## Desconhecido

Flag/espera exata, semântica de AB9=127, se o Start era skip ou pausa.

## Gate reproduzível

`tools/check_missao2_log.py <log>`: PASS só com rajada CD >240,
dma/gif e setter avançando no fim e sem stale30 sustentado.
No `z5ml` ele FALHA nomeando a assinatura — prova de que o gate
detecta o estado atual, não de correção.

## Próximo passo isolado (para merge com equipe pisca + GPT)

Instrumentação mínima na árvore recomp externa (fora do snapshot,
arquivos que o pisca não toca): último submit GIF pc/ra, chamadas
handler GS/flag B por segundo, estado stream CRI e invocação id1 no
hang-diag de `ps2_runtime.cpp`. Bisect sem build alternativo: mesma
rt30 com `gs_gpu_off` até a missão 2 separa sink/direct de EE/IOP/CRI.
Nenhuma correção declarada sem gate PASS + tela de João.

## Quit rt31 — mesma assinatura (log `0en4`, veredito João)

João em 25/12/2026: Start depois Quit travou; áreas piscando
continuam (equipe pisca, fora daqui). Log `0en4`: 137 s,
gate `check_missao2_log.py` FAIL nomeado (cd_max=167,
dma/gif/setter congelados, stale30 x48, AB9=127). Stage
`avua`: pending=0, fila drenada. Mesma espera do loading
missão 2: guest para de submeter GIF e gira; não é crash.

## Instrumentação isolada (branch equipe-quit-missao2)

Retomada da instrumentação pausada, sem tocar held/HUD:
`ps2_runtime.cpp` com hang-diag rt31-load a cada 5 s com GIF
congelado (wait_candidate flagB/CRI/id1, último GIF pc/ra,
AB9, cri, id1 inv, áudio sdCb/remote) e `Audio.cpp` com
contadores sceSdCallBack (sdCb>0 + sdCbFired=0 nomearia
espera de callback). Só observação, nenhuma correção
declarada. Merge com equipe pisca + revisão GPT antes de
build; gate PASS + tela de João decidem.
