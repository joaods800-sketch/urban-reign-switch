# Pisca rt43e — menu sem desenho dois estados, base rt43d b2939d3
GPT: cobrir drawing_phase false e true sem liberar parcial.
- false: fase completa, snapshot normal (false_ok=newc janela).
- true: recaptura só com todas proteções (true_ok=menu_ok):
  held válido mesma chave, nenhum GIF novo, vsync avançou,
  DISPFB inalterado, Held idade>=4 ou Live.
- Testes host: GIF novo, DISPFB alterado, held inválido,
  idade<4 e Live+GIF novo todos recusam; false aceita.
- Gate check_rt43e_log.py: janela>=900 barrier>0 snapd=0
  mat_fail=0 liveexp=0 combate, attempt<=ok, menu
  congelado true_ok>0 attempt=ok, false_ok=newc true_ok=menu_ok.
Correção NÃO declarada; tela do João decide.
