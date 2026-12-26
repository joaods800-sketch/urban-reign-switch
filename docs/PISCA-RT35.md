# Pisca rt35 — GPU desenha, direct present desligado

Fatos (tela do João):
- rt33 sink GPU OFF: pisca sumiu (gate OK, 3705 presents);
  troca pra segunda fase travou mesmo sem GPU (outra frente).
- rt34 GPU ligada + alocador atlas shelf pré-rt17: pisca
  VOLTOU. Hipótese guillotine (bisect rt17) morta como
  causa única.

Experimento rt35 (uma mudança sobre a rt34):
- `kRt35DirectPresentOff=true` no backend: nunca tenta
  direct present; todo present cai no fallback existente
  materialize RT→VRAM + scanout CPU. Sink GPU segue
  desenhando (atlas shelf, HUD GPU, tiers intactos).
- Atlas shelf/guillotine, held, HUD e grace intocados.
- Contador novo `rt35=grace/graceinv/directoff` no
  GS-PRESENT rt35; labels GS-LOGFULL/GS-PRESENT rt35,
  rt35snap(_win). Watchdog segue label rt32 (real).
- Gate `tools/check_rt35_log.py`: direct_win/cum/attempt
  =0, directoff>0, GPU submits/tris/rb_kb>0, ready/dead,
  snaplive<=2, janela >=900. Reprova log rt34 nomeado;
  sintético saudável passa.

Leitura (só a tela do João decide):
- Pisca sumir com GPU desenhando + scanout ⇒ causa na
  apresentação direct (seleção/epoch/held/snapshot do
  direct), não no desenho GPU.
- Pisca continuar ⇒ causa no desenho GPU/materialize
  (RT/atlas/HUD GPU), apresentação direct absolvida.

Ressalvas: materialize todo present paga seed/rb/merge
(~10,4MB/present medido rt13) — pacing/fps piores são
esperados e NÃO são o experimento; mudança de pacing é
confundidor declarado. Correção NÃO declarada sem tela.

Build: NRO 90943544 B sha256
847759d30715f2b94e304104a14031482f2394f66d61f1f081bb845843f7ceaa
(só build/switch, 5 TUs -Wformat -Werror=format, archive
74, elf2nro rc0, strings rt35=1/1 rt34 present=0).
Host test_gpu_sink_plan OK, golden D1195719.
Desligado no backend (não via flag gs_gpu_direct_present_off
do recomp, que volta device próprio = confundidor).
NÃO entregue; revisão GPT fica com o pai.
