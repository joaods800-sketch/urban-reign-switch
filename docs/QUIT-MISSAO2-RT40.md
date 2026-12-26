# Quit/missão2 rt40 — produtor ABA no código guest (estático)

Fatos: quit travou rt31–rt38, nunca chegou ao host (sem QuitBegin),
ABA=0, AC9=0, AB9=127, sdCb=0; missão 2 travou até GPU off rt33.
Amostragem rt37: sets=clears (244/244 rt38), ou seja, toda subida
observada de ABA foi seguida de descida; pc/ra amostrados são do
thread rodando, não do escritor (WRITE8 normal não passa por Store8).

## Quem escreve/lê ABA (generated/, struct base 0x3597C0, ABA=+0xABA)

- `0x10c680` (chamada pelo main `0x129148`): se AC9==0, limpa
  ABA/ACA e gsStruct+0x6A/0x7E/0x7F e chuta DMA (`0x10a728`);
  se AC9!=0, seta ABA=1, ACA=1, gs6A=1 e inverte buffer gs+0x74.
- Handler GS `0x10bc38`: em `0x10bd78` lê ABA e só seta 1
  (`0x10bd88`) se gsStruct+0x6A != 0.
- AC9=1 é guarda transitória: `0x122378` seta AC9=1, chama
  submit `0x121b90`, restaura AC9. Outros escritores: `0x142c50`,
  clear `0x146944`.
- Init `0x128880`: AB9=ABA=1. AB9 é contador que satura ~127
  (`0x128368`: 127→126; incrementos `0x1285b0`/`0x1287f4`), não flag.
- Espera ABA: loop `0x1298a8` (lb ABA; beqz volta), só entra se
  AB9<=0 signed; com AB9=127 o main pula essa espera.

## Hipótese isolada (não provada)

Na transição quit/missão2 o caminho de submit `0x122378` para de
rodar: AC9 fica 0, `0x10c680` limpa ABA+gs6A a cada chamada e o
handler `0x10bc38` não pode mais setar ABA (gs6A=0) mesmo se
FINISH chegar. ABA fica 0 sem produtor — não é fila SIGNAL nem
callback de áudio (sdCb=0, handlerBusy=0, sigQueue=0 nos logs).

## Instrumentação rt40 (só observação, nenhum valor escrito)

Hang-diag ganha `rt40(aba_age_s ac9_trans ab9_signed
gs(6a/74/7c/7e/7f) ae0 ae4 threads[id:st/inv/pc/ra ...])`:
idade da última transição ABA, transições AC9 amostradas, struct
GS e todas as threads guest (antes só id1+run).

Leitura no próximo log: ac9_trans parado + gs6a=0 + aba_age_s
subindo confirma a hipótese; ac9_trans subindo com ABA=0 mata a
hipótese e aponta o submit/kick DMA; thread parada em `0x1298a8`
nomeia a espera ABA direto.

Gate: `tools/check_quit_rt40_log.py` reprova log rt38 do João
(sem rt40) e passa sintético completo. Correção NÃO declarada;
merge com pisca + revisão GPT pelo pai antes de entregar/build.
