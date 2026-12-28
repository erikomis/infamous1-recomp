# Roadmap

🌐 [English](ROADMAP.md) · **Português (BR)**

Estado do port nativo do inFAMOUS 1 (`NPUA80480`) para macOS/arm64 e o que vem
a seguir. `[x]` = feito e verificado; `[ ]` = a fazer. Evidências e logs estão em
[NOTES.md](NOTES.md); os recursos trazidos do port do inFAMOUS 2 estão em
[PORT_FEATURES.md](PORT_FEATURES.md).

## Estado em resumo (2026-12-28)

- **Roda:** boot, logos dos estúdios, vídeos Bink, a tela inicial 3D, START, a explosão de abertura e o Cole no tutorial do prólogo ("Use the right stick to look up at the chopper"). Jogado headless com um controle por script (`tools/play_prologue.sh`); o launcher também inicia o jogo numa janela Metal.
- **Velocidade:** ~44 fps no menu e nas cutscenes, headless, em Apple silicon (o console mirava 30). O fps em gameplay no Mac ainda não foi medido.
- **Android (experimental):** o mesmo jogo num tablet Snapdragon (Lenovo TB390FU, Adreno 825), em Vulkan com controles na tela, dos menus ao mundo aberto. Em 720p e distância de desenho 0,9: 12,5 fps na primeira execução (2026-12-18), mediana de cerca de 21-22 fps andando pela cidade agora, com a mesma imagem (conferida por vídeo). Ainda não chega a 30 fps; o chip fica no teto de 105 °C. Detalhes abaixo e em [infamous1-lle/notes/android/README.md](infamous1-lle/notes/android/README.md).
- **Rebuild:** o `infamous1-lle/tools/rebuild.py` compila o jogo a partir da cópia do jogador num comando; numa pasta limpa ele reproduziu o build testado byte a byte e bootou até o tutorial.
- **App:** o bundle macOS compila, 72 testes passam (3 opcionais ignorados) e o botão Jogar inicia o jogo (`BootCheck: type=2, titleId=NPUA80480`). A tela de instalação/rebuild foi religada (ainda não testada clicando); a atualização automática está desligada.
- **Release:** nenhum ainda.
- **O que falta para um "1.0 jogável no Mac":** jogar a história inteira (ninguém passou do tutorial) e corrigir o que aparecer, e um release do app. (Levar iluminação e SSAO para a GPU, como no inFAMOUS 2, não se aplica: este jogo não tem esses jobs SPU.)
- **O que falta no Android:** 720p a 30 fps constantes sem esquentar o tablet, com a mesma imagem.
- **Ainda não:** Windows e Linux.

## Histórico

*Guardado como registro de como o port chegou aqui.*

- **2026-11-06/08, bring-up:** o boot LLE (firmware, SPURS, policy module `Wws_Job`) no fork do inFAMOUS 1, seguindo o modelo do port do inFAMOUS 2. O boot travava no `boot4`/`boot5`, com `sys_memory allocate(0x100000)` retornando para sempre (26.865 tentativas, `ENOMEM` depois de 125 alocações até `0x4FF00000`).
- **2026-11-09, a tela inicial:** a correção da janela de memória (`PS3_MEM_ALLOC_SIZE`) e o boot por HDD (`CATEGORY` do `cellGame`) levaram o recomp à tela inicial 3D "Press the Start Button", e depois da explosão até o Cole no tutorial.
- **2026-11-10, o app e a comparação de recursos:** o launcher do inFAMOUS 2 adaptado (título, caminhos, ids e configurações próprios), anisotrópico 16× verificado, o candidato a job de luz achado, e este roadmap.
- **2026-12-17/18, Android:** o toolkit e o port compilados para `aarch64-linux-android31`, um backend Vulkan para o RSX, controles na tela; o jogo rodou no tablet até o mundo a ~12,5 fps no píer.
- **2026-12-21/23, velocidade no Android:** caminhos NEON para PPU/VMX, SPU e decodificação de texturas, decalques que leem o próprio render target como input attachment do Vulkan (GPU de 27 para 7,4 ms), posicionamento de threads, menos espera ativa, PGO: de 9,5 para 21-23 fps em janelas de 10 s com o Cole andando.
- **2026-12-22, o mapa dos jobs SPU:** um perfil mostrou que este jogo não tem job de iluminação nem de SSAO (a image 209 é animação), então os passes de GPU do inFAMOUS 2 não se portam.
- **2026-12-27, o caminho do RSX reescrito por velocidade:** o fluxo de draws deixa de imitar o console passo a passo (economias exatas no engine, memos por draw, multi-draw indireto, janelas de constantes), o runtime das SPUs (spurt v2) e as chamadas de runtime da thread principal ganham caminhos rápidos, dois codecs de vértice do Edge rodam como código nativo, e a geração de quadros ZeroFG vira opção.

---

## O que falta para ser 100% jogável

### Repositório (ganhos rápidos, 2026-11-11)

- [x] O patch do toolkit neste repositório: `tools/setup_toolkit.sh` e `rebuild.py` procuravam `ps3recomp-fork-770660a-with-upstream-prs.patch`, que só existia na árvore do inFAMOUS 2, então um checkout limpo não compilava. Agora está em `infamous1-lle/patches/`, gerado a partir do checkout do toolkit contra o qual o port compila: o patch do inFAMOUS 2 mais a correção `PS3_MEM_ALLOC_SIZE`. Verificado: o `setup_toolkit.sh` aplica num clone limpo do `770660a`.
- [x] Screenshots do port em `docs/screenshots/` e uma galeria no topo do README, como nos repositórios do inFAMOUS 2 e do Resistance (frames headless do `out/start-run`).
- [x] CI do launcher (macOS, Windows, Linux) e das ferramentas Python/shell (`.github/workflows/`), mais o Dependabot para os pins das actions. Cada passo rodou localmente antes: os self-tests das ferramentas, o staging, `rebuild.py --check-json`, `npm run typecheck/build`, `cargo test --locked` (72 passaram).
- [x] O mock da interface do launcher (`launcher/scripts/ui-mock.js`) mostrava nomes, caminhos e saves do inFAMOUS 2.
- [x] O `rebuild.py` não levava o `runtime_overrides/cellGame.c` (a correção do boot por HDD) junto com os fontes do port, então um rebuild perderia a correção; a checagem do staging pegou isso. Faltava também o `infamous1-lle/README.md`, que o rebuild copia.

### Bloqueadores

- [x] Boot além da janela de memória (o alocador terminava 256 MB depois da base; agora `PS3_MEM_ALLOC_SIZE`, 768 MB no `run.sh`). Evidência: `out/boot/boot7.log`, zero `null-write`, 66 chamadas de alocação no total, o fluxo inteiro até os vídeos Bink e a "Game State Thread".
- [x] Tela inicial → gameplay: START (`0x0008`, não ✕) sai da tela inicial; a explosão e o tutorial renderizam (`out/start-run/`).
- [ ] **Jogar a história inteira.** Ninguém passou do tutorial. O `tools/play_prologue.sh` grava os primeiros minutos; as missões seguintes pedem uma sessão em janela com controle.
- [ ] Estabilidade em sessões longas: memória, streaming, travamentos e engasgos ao longo de horas.
- [ ] Salvar e carregar na campanha inteira, verificado em janela (o gerenciador reconhece `BCUS98119_INFAMOUS_*`; nenhum save original foi alterado).

### Gráficos

- [x] Filtragem anisotrópica até 16× (`out/aniso-smoke.log`, `out/aniso16/`).
- [x] SMAA + FXAA (2026-11-15): SMAA na resolução interna e FXAA depois da escala com limites menores (0,0833 / 0,0312), para os degraus que a escala deixa; no launcher, no menu F1 e no `recomplauncher.json`. O perfil Qualidade do launcher agora é 4K interno + SMAA + FXAA + 16× + MetalFX. `test_metal_hybrid_aa`; só comparação parada, a cintilação em movimento não foi medida.
- [x] Culling FRONT_AND_BACK (2026-11-15): era desenhado como FRONT (as faces de trás apareciam); nesse estado os triângulos não são mais enviados (`test_cull_both`).
- [x] A sombra fragmentada da captura do Erik: não é erro de tradução. O próprio mapa de sombra do sol (1024×1024), filtrado em 2×2 texels como no PS3, faz um degrau por texel com o sol baixo do terraço (cada etapa da sombra alternada ao vivo na cena: o recorte e a ordem da comparação estão certos, as outras não mudam nada). Acima de 720p interno, o `PS3_SHADOW_FILTER` (auto) agora filtra em 4×4 texels: a sombra do Cole no chão aberto fica com borda suave, mesma cena antes/depois (`infamous1-lle/notes/rendering-20261115.md`). Sombras muito finas (arame farpado) ficam mais fracas.
- [x] Corte de malhas desligado em resoluções escaladas (2026-11-15): o "Disable Mesh Trimming" do RPCS3 escreve `bi $0` sobre a primeira instrução de uma função do Edge geometry (job `jobmod_2e6aac472eee_ec2c0`, LS `0x8520`), código recompilado que um patch na RAM não alcança; o `--insn-guard ADDR=SÍMBOLO:ret` do lifter retorna ali em tempo de execução (`mesh_trim.c`, `PS3_MESH_TRIM`, como no port do inFAMOUS 2). Conferido: o jogo passa pelo guard, os dois modos renderizam, nada some; buracos com o corte ligado não apareceram no close-up da intro em 2x comparado, então o ganho aqui ainda não foi mostrado.
- [~] O pop-in de fato: a distância de desenho foi achada e tem controle, `PS3_DRAW_DISTANCE` / "Distância de desenho" no launcher (`infamous1-lle/notes/popin/README.md`): a classe de distância de cada nó da cena indexa uma tabela de oito distâncias em `0x78AE90`, lida pelo job de SPU "visprog". Medido no terraço: 10,3 mil draws por frame em 1x, 17,9 mil em 4x, ao vivo e reversível. Falta ver jogando: na rua, em movimento (o que surgia agora aparece antes?), e as trocas de impostor / streaming, que ele não muda.
- [x] Supersampling (2026-11-13): uma resolução interna acima dos pixels da janela é reduzida para a janela com um filtro Lanczos (MetalPerformanceShaders, `PS3_DOWNSCALE=0` desliga) em vez de a camada amostrá-la; `tools/test_metal_downscale.py` (um xadrez de 1 pixel reduzido 3x sai num cinza uniforme). Ainda não comparado a olho numa janela.
- [~] Capturas A/B das alavancas de imagem na mesma cena, com o `tools/capture.sh`: 720p nativo contra o perfil Qualidade (3x interno, SMAA+FXAA, anisotrópico 16x), a grade do terraço na saída em 720p (`infamous1-lle/notes/aa/`): os fios passam de grossos e em degraus para finos e contínuos. Falta: em movimento (cintilação), MetalFX, nitidez.
- [ ] Verificar a renderização em cenas mais adiante (iluminação, sombras, água, partículas) em janela; as correções do inFAMOUS 2 foram achadas assim.

### Estabilidade

- [ ] Rodar o `tools/profile_run.sh` em gameplay: fps por período e código mais quente, como linha de base antes do trabalho de iluminação na GPU.
- [ ] Engasgos no áudio durante o carregamento da intro (2026-11-14, uma execução sem janela e muda com `AUDIO_WAV`): os 40 s depois do START têm 99 buracos de um bloco e 468 estalos na mixagem, enquanto a intro e o tutorial depois dela ficam limpos (0-3 estalos a cada 10 s, sem buracos); a mixagem fica para trás enquanto o jogo carrega. Também 5.109 amostras saturadas em cenas altas, já na mixagem antes do volume (o nível do próprio jogo ou a redução de 8 para 2 canais: a verificar).
- [x] Sem vazamento de memória da GPU (2026-11-14): o port do inFAMOUS 2 travou o Mac com um (~100 MB/s de objetos Metal autoreleased nunca liberados). Aqui o uso fica estável sem janela, do boot à intro e ao tutorial (1,15-1,18 GB em 220 s; o build de 10/11 igual em 90 s); cada drenagem do FIFO e cada leitura de volta agora rodam no próprio autorelease pool mesmo assim.
- [x] Engasgos de primeiro uso dos shaders (2026-11-13): os pipelines novos são compilados em paralelo num grupo de threads e cada draw espera só pelos seus, nenhum é pulado (do port do inFAMOUS 2, onde o pior engasgo foi de 338 → ~100 ms com cache e de 3 s → 1 s sem).
- [x] `shufb` e acesso à memória local enxutos no lifter de SPU (2026-11-13, do port do inFAMOUS 2, idênticos bit a bit por testes exaustivos). Um rebuild com eles chegou às mesmas cenas nos mesmos momentos que o build anterior, lado a lado sem janela; os 4-6% a menos de ciclos de SPU medidos no inFAMOUS 2 não foram medidos aqui.

### Saves

- [x] Gerenciador de saves: listar, backup, restaurar, zip e troca com o RPCS3, testado em pastas temporárias.
- [ ] Verificar com o save de uma sessão real, em janela.

### Controles

- [x] Controle, teclado e mouse mapeados pelo runtime compartilhado, bindings testados.
- [ ] Todas as combinações de dispositivos em janela (DualSense, DualShock 4, Xbox, teclado e mouse).
- [x] Gatilhos adaptáveis do DualSense (2026-11-13): o gatilho ligado ao raio (R1) tem clique e dispara no clique, o outro tem uma resistência leve, e vibra enquanto dispara; `test_pad_adaptive` no patch do toolkit, uma chave no launcher e no `recomplauncher.json`.
- [x] O resto do DualSense (2026-11-13): luzes de jogador, a barra de luz (azul elétrico, vermelha com os golpes), mira por giroscópio segurando a mira (L1), o primeiro efeito limpando os bits de economia de energia que outro programa deixou, uma linha no log quando a Steam está aberta; no `test_pad_adaptive` e em Controles no launcher.
- [ ] Senti-los num DualSense, com a Steam fechada (o Steam Input reescreve a saída do controle: era por isso que nada chegava a ele também nos ports do Resistance).
- [x] Batimento com pouca vida (2026-11-13): a vida do Cole achada (`[0x8F7580] +0x750/+0x754`, `infamous1-lle/notes/health/`), o batimento do port do inFAMOUS 2 e o `cellPad_host_pulse` do toolkit; conferido escrevendo a vida dele no tutorial (liga em 30%, mais rápido em 5%, desliga em 100%, a imagem do próprio jogo cinza e de volta).
- [ ] O batimento com um golpe de verdade e com uma morte e o renascimento (o ponteiro acompanha o herói novo?), e mudo em cenas que mantêm o relógio do mundo andando.
- [x] A barra de luz seguindo o karma do Cole (azul/vermelho) pela memória do jogo: f32 em `0x7D6128` (a imagem do save no objeto de progresso `0x7D6110`), níveis pela tabela do próprio jogo (`infamous1-lle/notes/karma/README.md`). Lido no jogo com o save do Erik (50.0, Guardian) e o do tutorial (0, neutro); falta ver num DualSense com uma mudança de karma.
- [ ] O menu no jogo (F1 / Cmd+, / L3+R3) neste jogo.

### Rebuild

- [x] Portar o `infamous1-lle/tools/rebuild.py` para este jogo (2026-11-11). Ele era a receita do inFAMOUS 2. Agora: `--code-end 0x55EB44`; o policy module `Wws_Job` recortado do endereço `0x69E400` (11.648 bytes, achado pelos program headers; o do inFAMOUS 2 ficava em `0x8E5B00`); a image de áudio com relift dos retornos de chamada (`relift_spu_returns.py`); o `jobmod_542edebc6499_e80` com relift em `0x18BB0`; sem módulos de dados nem relocáveis; o EBOOT testado é APP_VER 01.00, SHA-256 `5e22402a…`.
- [x] Um `rebuild.py` de ponta a ponta numa pasta limpa: todos os passos passaram (DLC pulado, não existe), `lle/`, `lle_spu/`, `recompiled/` e o `spu/` inteiro saíram idênticos byte a byte ao build testado, e o binário novo foi dos logos, pela tela inicial e a explosão, até o tutorial numa execução headless de 200 s, sem abort de SPU.
- [ ] A tela de instalação/rebuild do app: religada (ela roda o `rebuild.py`), ainda não testada clicando.
- [ ] O passo do toolkit clonando pela rede dentro do `rebuild.py` (a execução acima usou `--toolkit` num clone limpo que o `setup_toolkit.sh` tinha preparado).
- [ ] Procurar os relocatable job lifts do inFAMOUS 2 neste EBOOT em outros formatos: o scanner achou zero blobs com a assinatura esperada (isso não exclui outros formatos).

---

## Depois de jogável (melhorias)

### Velocidade: iluminação e SSAO na GPU (não se aplica)

No inFAMOUS 2 isso levou a caminhada de New Marais de 12 para 15 fps e de 21 para 28 fps. Neste jogo não há o que mover:

- [x] Identificar em um trace de gameplay os jobs que produzem iluminação e SSAO (2026-12-22, um perfil no tablet Android): não existem. Os jobs SPU pesados são a geometria Edge (image 202, 13% das amostras: culling de triângulos e skinning), o áudio (as task images, 8,7%), o culling de visibilidade "visprog" (4,8%, o resultado volta para a PPU no mesmo quadro) e a animação (image 209, 3%: não é iluminação, como este roadmap supunha). O código deles divide no máximo 0,7% dos opcodes com o job de luz do inFAMOUS 2, então `gpu_light.c` / `gpu_ssao.c` não se portam.
- O trabalho de velocidade foi para o runtime das SPUs, o job Edge, a thread principal e o caminho do RSX (veja Android abaixo; as mudanças no toolkit ajudam a build do Mac também).

### Android (experimental)

O aparelho: Lenovo TB390FU, Snapdragon 8s Gen 4 (SM8735, Adreno 825), Android 16, tela de 120 Hz. Todo número é em 720p com distância de desenho 0,9 (nunca menos), andando por uma rota fixa na cidade, mediana da execução; a imagem de cada mudança é conferida gravando um vídeo e procurando piscadas nele.

Feito:

- [x] O port no Android (2026-12-18): backend Vulkan para o RSX, controles na tela, o jogo copiado com `push_data.sh` da instalação do próprio dono, saves copiados e nunca sobrescritos. ~12,5 fps no píer.
- [x] Primeira rodada de velocidade (2026-12-21/23): caminhos NEON para PPU/VMX, SPU e decodificação de texturas; decalques que leem o próprio render target como input attachment (259 cópias de cor por quadro para 0, GPU de 27 para 7,4 ms); threads fora dos núcleos lentos; pausas em vez de espera ativa na espera de jobs da thread principal; turbo da Adreno desligado e o ADPF informado do tempo de CPU de cada quadro; duas folhas do culling de visibilidade como código nativo (29 M chamadas conferidas, 0 diferenças); PGO. De 9,5 para 21-23 fps em janelas curtas.
- [x] Flags de build (2026-12-27): ThinLTO, ordem de símbolos quentes, ajuste `cortex-a720`, registradores da PPU como variáveis locais, float da SPU no arredondamento para zero da própria SPU (`SPU_FLOAT_RZ=1`).
- [x] A thread do RSX deixa de imitar o console passo a passo (2026-12-27), cada peça exata e conferida no aparelho antes de ser ligada por padrão:
  - escritas de registrador do FIFO direto no estado, pacotes de constantes de uma vez (36 M palavras conferidas, 0 divergências);
  - sete economias no engine (memos de fragment program, geometria, textura de vértice, layout e superfície, sem cópia de textura, binds mais enxutos) e um memo de estado de draw entre quadros;
  - memos por draw no Vulkan (gerações de descritores, memo de draw, fusão de descriptor sets), o vertex buffer ligado uma vez numa base comum (`VK_VB_BASE`), as constantes de vértice e de fragmento lidas por janelas móveis em vez de religar por draw (`VK_VS_WINDOW`, `VK_FS_WINDOW`);
  - multi-draw indireto (`VK_MDI`): sequências de cerca de 6 draws viram uma chamada indireta, 0 diferenças no modo de verificação.
  - Medido junto: 21,3 / 22,1 fps contra 19,0 / 18,2 sem elas na mesma rota (+12-17%), vídeo limpo.
- [x] Caminhos rápidos no runtime das SPUs (spurt v2: fence, canais inline, DMA direto) e nas chamadas de runtime da thread principal (`PS3_PPU_LEAN`); a thread principal espera seus jobs SPU com um futex.
- [x] Dois codecs de vértice do Edge como código nativo (`INFAMOUS1_NATIVE_EDGE`), exatos sob o arredondamento para zero da SPU: 1,04 M chamadas conferidas no aparelho, 0 diferenças; sem `SPU_FLOAT_RZ` eles voltam sozinhos para o caminho antigo.
- [x] Geração de quadros ZeroFG como opção (`PS3_FRAMEGEN=1`, desligada): cerca de 28-31 fps exibidos a partir de 15-20 quadros reais, 1,2-1,8 ms de GPU por quadro gerado, latência de 65-83 ms; um quadro borrado num corte de câmera em um minuto de jogo. Com ela, `PS3_FPS_CAP` limita os quadros reais.
- [x] Um pedido de taxa de 30 Hz para a tela (`PS3_SURFACE_FPS=30`) e um limite de 30 fps, para a tela de 120 Hz e a GPU não trabalharem por quadros que ninguém vê.

A fazer:

- [ ] **720p a 30 fps constantes, sem esquentar.** Duas cadeias passam, cada uma, de 33 ms: a thread do RSX (~78-82% ocupada; ~3 ms por quadro esperando fences, ~3,5 ms entregando quadros ao apresentador) e a thread principal esperando seus jobs SPU (culling de visibilidade → geometria Edge). As duas precisam baixar.
- [ ] A janela de constantes de fragmento segurando o bloco de pixel ao lado do slot de vértice (corrigida no 5d95e22; no aparelho, antes disso, 84% dos draws caíam fora), e a tabela de texturas bindless (`VK_TEX_TABLE`, desligada: no modelo, sequência média do multi-draw de 5,5 para 8,5, 12,7% menos instruções do backend por draw). As duas para medir no aparelho.
- [ ] O calor: o chip fica em 105 °C e é limitado a 2,3-2,6 GHz; com a geração de quadros ligada, menos apresentações (uma por slot de 30 Hz).
- [ ] Sessões longas e o resto da história no tablet.

### Ultrawide e o HUD

- [ ] Mapear as câmeras e o shader de composição final. O patch de câmera existente é limitado ao hash do EBOOT do inFAMOUS 2, por isso a opção está oculta aqui.

### O app

- [ ] Assistente de instalação/rebuild (veja Rebuild).
- [ ] Atualização automática com endpoint e chave próprios; os do inFAMOUS 2 não estão ativos.
- [ ] Um `.dmg` de release assinado.
- [ ] RecompLauncher: o perfil (`recomplauncher.json`), o `--prepare` e o `--play` sem janela do launcher e o `scripts/package-recomplauncher.sh` já estão aqui (2026-11-12), e o jogo está na lista do recomplauncher.com (`infamous1-recomp`). A v0.1.2 levou esse zip, a v0.1.3 não: o workflow de release agora o monta, e sob o RecompLauncher as configurações, o build, os saves e os logs vão para a pasta `{data}` dele (2026-12-23). Falta: uma release com esse zip e um prepare completo num Mac limpo pelo RecompLauncher (README do launcher, "RecompLauncher").

### Outras plataformas

- [ ] Windows e Linux.

### Fora do escopo por enquanto

- Missões secundárias repetitivas: design de jogo, não defeito técnico.

---

## Problemas do jogo original

Levantados pelo Erik (2026-11-10), com o plano técnico de cada item. Os problemas de imagem e desempenho o port ataca por natureza (alavancas do runtime); os de lógica de jogo exigem patches cirúrgicos no lift (`game_patches.cpp` / runtime overrides), cada um com engenharia reversa própria.

### Prioridade alta

| Problema | O que acontecia no original | Plano no port | Estado |
|---|---|---|---|
| Quedas de FPS | Oscilações durante explosões, combates e áreas movimentadas | 1) O recomp já roda ~44 fps no Mac (o console mirava 30). 2) Levar luz/SSAO para a GPU não se aplica aqui (não existem esses jobs); os caminhos de CPU foram acelerados no lugar (Android: de 9,5 para 21-22 fps em 720p). 3) O cache de shaders evita engasgos de tradução | 🟡 parcial (Android ainda não a 30) |
| Aliasing | Bordas serrilhadas em prédios, fios e objetos | `PS3_AA=fxaa/smaa` + `PS3_UPSCALE=metalfx` + `PS3_RES_SCALE=2` (1440p), já no launcher; A/B estático na grade do terraço feito (`infamous1-lle/notes/aa/`), falta em movimento | 🟢 disponível, A/B em quadro parado validado |
| Escalada | O Cole agarrava objetos indesejados ou não alcançava o ponto certo | Patch de lógica no lift: mapear raycast/agarramento (`game_patches.cpp`); pode precisar de ajuste por constante | ⚪ não iniciado (pesado) |
| Pop-in | Objetos e detalhes surgiam conforme o jogador se aproximava | O streaming já roda de SSD local (mais rápido que o PS3). Distância de desenho: a tabela de distâncias do jogo, multiplicada pelo `PS3_DRAW_DISTANCE` ("Distância de desenho" no launcher) | 🟡 parcial (controle pronto, falta testar jogando) |

### Prioridade média

| Problema | O que acontecia | Plano no port | Estado |
|---|---|---|---|
| Câmera | Enquadramentos ruins em espaços apertados e durante escaladas | Mapear as funções de enquadramento/colisão da câmera no lift e ajustar; o `PS3_ASPECT=21:9` é separado e também pendente | ⚪ não iniciado |
| Combate | Inimigos com precisão elevada atacando de longe | Patch de lógica: achar as constantes de precisão/alcance no código do jogo | ⚪ não iniciado |
| IA dos inimigos | Comportamentos repetitivos, reações pouco naturais | Idem: cada comportamento é um ponto de mudança; custo alto, ganho subjetivo | ⚪ não iniciado |
| Checkpoints | Trechos que obrigavam a repetir partes frustrantes | Achar os pontos de respawn/save no código do jogo e afrouxar o espaçamento | ⚪ não iniciado |
| Texturas | Superfícies com baixa definição e nitidez | **Validado 2026-11-10**: aniso 16×; mais `PS3_RES_SCALE`, `PS3_SHARPEN` e MetalFX no launcher; mods de textura (pacotes PNG) também disponíveis | 🟢 validado |

### Ordem de ataque

1. **Validar os presets de imagem** (AA + `RES_SCALE` 1440p): A/B de captura, entrega imediata, zero risco (sem tocar no código do jogo).
2. **`profile_run.sh`**: fps por período e código mais quente em gameplay, linha de base antes da iluminação na GPU.
3. ~~**Iluminação/SSAO na GPU**~~: não se aplica (não existem esses jobs neste jogo, 2026-12-22); o trabalho de velocidade está nos caminhos de CPU e na thread do RSX (seção Android).
4. **Pop-in/LOD**: caçar as constantes de streaming no EBOOT.
5. **Câmera / escalada / combate / IA / checkpoints**: cada um um projeto de engenharia reversa separado, por ordem de incômodo.

### Notas técnicas

- Patches de lógica seguem o padrão do `game_patches.cpp`: filtrados pelo hash do program header, nunca aplicar um patch do inFAMOUS 2 neste EBOOT.
- Toda validação de imagem é A/B de captura (`tools/capture.sh`) na mesma cena, com a máquina livre (o `tools/profile_run.sh` se serializa sozinho).
- Toda mudança de velocidade mantém a imagem idêntica: modos de verificação no aparelho primeiro, depois um vídeo gravado e varrido em busca de piscadas; a distância de desenho nunca fica abaixo de 0,9.

---

## Feito e concluído

### Boot e pipeline

- [x] Boot LLE com o firmware (liblv2, libsysmodule, libsre) no fork do inFAMOUS 1.
- [x] Extrator dos módulos de job embutidos no EBOOT (`extract_eboot_jobmods.py`), o lift deles (`lift_spu_jobs.sh`, `lift_datamods.py`, `lift_relocmods.py`) e os retornos SPU (`relift_spu_returns.py`).
- [x] Boot por HDD: o `cellGame` lê o `CATEGORY` do `PARAM.SFO`; o `run.sh` passa `PS3_BOOT_PATH`. Teste isolado `tests/test_game_boot.c`.
- [x] A janela de memória (`PS3_MEM_ALLOC_SIZE`).
- [x] A limpeza recursiva achada com o trace do sistema de arquivos (`func_00105550`).

### Do menu ao gameplay

- [x] Logos dos estúdios, vídeos Bink (`splash_america.bik`, `tv_default_feed_2x2.bik`), música e streaming.
- [x] Tela inicial 3D, START, a explosão, o Cole no tutorial.
- [x] `tools/play_prologue.sh` reancorado nas evidências do `out/start-run` (o mundo começa em 145-200 s).

### Gráficos e desempenho

- [x] Janela Metal em 1280×720, 32 pipelines de shader compilados no boot.
- [x] Filtragem anisotrópica até 16×.
- [x] ~44 fps no menu e nas cutscenes, headless.
- [x] Android em Vulkan, dos menus ao mundo, 720p a cerca de 21-22 fps andando (veja a seção Android).

### App e ferramentas

- [x] Launcher Tauri adaptado (título, caminhos, ids, configurações, inglês/português), 72 testes passam, bundle gerado.
- [x] Detecção da instalação pelo `PARAM.SFO` (`NPUA80480`); saves `BCUS98119` aceitos, `BCUS98125` rejeitados.
- [x] O `tools/capture.sh` recorre ao venv do toolkit ou ao `python3`.
