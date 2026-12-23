# Briefing pro Claude maestro — Urban Reign do zero

Victor cancelou o projeto anterior inteiro (19/12/2026) e mandou reiniciar
do zero, 100% com ajuda das outras IAs. **Você é o maestro e o único a
mexer em código.** GPT só entra quando seu limite acabar, e pra código só
no modo code dele; você revisa depois.

## Correção explícita do Victor
Ele NÃO quer o jogo rodando da forma como roda agora. **Do zero de verdade:**
nada de reaproveitar a arquitetura/renderização atual, nada de portar o
card deko3d nem as duas cópias de VRAM. O projeto velho
(`~/workspace/proactivity/urban-reign-switch/`, arquivado em
`~/workspace/urban-reign-arquivo-20261219/`) é só referência histórica e o
NRO v30.1 é só preservação — **não são base**. Arquitetura nova decidida
por você a partir da pesquisa dos ports; código novo escrito por você,
commitado em git em `~/workspace/urban-reign-novo/`.

## Metas e regras
- **Blocos primeiro, fps depois.** Zero artefato em blocos é o portão nº 1:
  a versão antiga limpa tinha uma memória só; blocos nasceram com duas cópias.
- **Uma autoridade só de imagem** (lição dos ports PS2 com IA: nenhum port
  que funciona otimiza cópia entre duas VRAMs).
- 30 fps estáveis no Switch (20 é marco); **1080p é a maior meta**, acima
  até dos 30. Tela e sensação do Victor mandam sobre contador interno.
- Build grande de maior ganho; ~1% acumula. Nenhuma sonda automática
  ligada por padrão. Comandos no padrão PlayStation. GPL do PCSX2 não
  entra no NRO sem decisão expressa do Victor.
- Eden não prova renderização (aborta por limite do host); só o Switch
  do Victor prova. Soak/teste host prova lógica, não GPU.
- Nunca entregar build sem prova; relink parcial exige recompilar todos
  os TUs que incluem header com layout alterado.

## Referências (ler, não copiar código)
- `docs/LICOES.md` neste repo — o que funcionou e o que falhou.
- Pesquisa dos ports: `ANALISE-PORTS-PS2-IA-20261218.md` e
  `ANALISE-DBZ-INFINITE-WORLD-PORTS-20261217.md` no arquivo do projeto velho.
- Jornada completa: `PROGRESS.md` no arquivo (append-only, histórico).

## Primeiro passo pedido
1. Propor a arquitetura nova (uma autoridade só de imagem) a partir da
   pesquisa dos ports, com o porquê de cada escolha e o que ela evita
   das falhas listadas.
2. Definir o esqueleto mínimo que prova a arquitetura na tela do Switch
   sem blocos, antes de otimizar fps.
3. Escrever o código novo em `src/`, testes em `tests/`, commitando em
   git a cada passo. Pedir os arquivos que faltarem em vez de chutar.
