# Pisca rt43f — chamador completo dois estados, base rt43e 182c615
GPT: remover `drawing_phase &&` externo que escondia o estado false.
- `gpu_rt43f_caller_decide` pura: false=NormalSnapshot;
  true=Recapture só com todas proteções (held mesma chave,
  nenhum GIF novo, vsync avançou, DISPFB inalterado, Held
  idade>=4 ou Live); proteção falha=None Held/Live, parcial
  nunca liberado. Backend só aplica modo e conta.
- `false_ok`/`true_ok` contadores explícitos, só captura
  aceita (cb_ok + snap_state27==1 pós note_snapshot):
  false=snapshot normal aceito, true=recaptura aceita.
  Preto=2/inválido=0/cb falho não contam.
- Testes host chamador completo: dois estados, aceite/recusa
  nos dois, GIF novo, DISPFB alterado, held inválido,
  idade<4, vsync parado, Live+GIF novo.
- Gate check_rt43f_log.py: janela>=900 barrier>0 snapd=0
  mat_fail=0 liveexp=0 combate, attempt<=ok, menu congelado
  true_ok>0 attempt=ok, false_ok=newc true_ok=menu_ok.
Correção NÃO declarada; tela do João decide.
