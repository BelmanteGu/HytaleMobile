<!--
Copyright (C) 2026 Hyprism Launcher
SPDX-License-Identifier: GPL-3.0-only
-->

# Progresso: Hytale no Android pelo Hyprism

Diário do port. O objetivo é rodar o cliente **macOS arm64** do Hytale nativamente no Android, sem emulador de CPU (sem FEX e sem Box64), com o Hyprism como launcher. As instruções arm64 do jogo rodam direto no processador; só as interfaces do sistema operacional são traduzidas.

- Aparelho de teste: Galaxy S23 (Snapdragon 8 Gen 2, Adreno 740, Android 16).
- Cliente: Hytale release build 34 (v0.7.2), cópia da instalação do Mac.
- Branch: `feature/android-apk`.
- Documentação técnica: [arquitetura](../Docs/content/en/architecture/android.mdx) e [desenvolvimento](../Docs/content/en/development/android.mdx).

## Estado atual

| Área | Estado |
| --- | --- |
| Launcher Hyprism no Android | Funciona: login oficial e envio dos tokens para o jogo |
| Carregador Mach-O | Carrega o cliente e as dylibs do macOS |
| Gráficos (OpenGL 4.1 via MobileGlues) | Cena 3D, interface, logo, botões e ícones aparecem |
| Áudio (OpenAL Soft) | Funciona |
| Rede e HTTPS | Funciona: perfil, skins, cosméticos, configuração online, gateway e lista de servidores |
| Menu principal | Completo: Worlds, Mods, Minigames, Servers, My Avatar, Settings e Quit |
| Personagem no menu | Funciona: o avatar da conta aparece no centro do menu |
| Entrar em servidor online | Ainda não: o certificado de sessão (mTLS) não é gerado; o servidor responde `Client certificate required for mTLS connection` |
| Entrar em mundo local | Ainda não: o cliente sobe o servidor do mundo como outro processo (Java), que ainda não existe no Android |
| Toque | Só como mouse |

## Linha do tempo

### 1. Hyprism no Mac

O Hyprism foi clonado e validado no Mac: o launcher abriu a instalação do Hytale para macOS, que já é arm64. A ideia veio daí: se o jogo do Mac é arm64, o processador do Android executa as mesmas instruções.

### 2. Launcher Hyprism como APK

Commits `a80465b7`, `e360374b` e `385e50b3`.

- O conteúdo da janela virou `MainView`, que o Android mostra direto na activity.
- O Core passou a entregar o lançamento para um host externo (`IExternalGameHost`), com nome, UUID, modo de autenticação e tokens.
- Novo projeto `Hyprism.Android` (Avalonia para Android).

![Launcher Hyprism rodando no S23 com a instância Hytale 34](img/01-launcher-android.png)

### 3. Carregador Mach-O nativo

Commit `cd76f200`.

Um carregador próprio mapeia o executável do macOS e as dylibs, aplica os fixups e liga os imports do macOS a "shims" sobre a libc do Android (Bionic), SDL 3, MobileGlues e OpenAL Soft. O APK host (`org.hyprism.game`) é uma activity SDL que roda o cliente.

Os primeiros testes chegaram à janela do jogo e foram passando erro por erro:

![Primeira janela: falha ao inicializar a biblioteca OpenGL](img/02-primeira-janela-erro-gl.png)

![O jogo pede um contexto OpenGL 4.1; resolvido configurando o MobileGlues para 4.1](img/03-contexto-gl41.png)

![OpenAL ausente; resolvido com OpenAL Soft compilado para Android](img/04-openal.png)

![Falta de memória causada pelo pool de thunks do .NET; resolvido com vm_remap alinhado a 16 KiB](img/05-memoria-thunks.png)

Também foram corrigidos `___chkstk_darwin` (tamanho em `x9`), o espelho de errno, a tabela de `ctype` do macOS (que fazia o XAML do Noesis falhar) e um bug do MobileGlues em `glShaderSource`.

### 4. Menu sem imagens

O jogo chegou ao menu com cena 3D, texto e áudio, mas sem as imagens da interface.

![Menu com a cena 3D e só os textos de alguns botões](img/06-menu-sem-imagens.png)

### 5. Imagens, HTTPS e menu completo

Commits `026447cd` e `1d02698d`, documentados em `2cbef9d4`.

Três defeitos explicavam o menu incompleto:

1. **Atlas da interface vazio.** No macOS arm64, argumentos de função passados pela pilha ficam compactados (4 bytes cada); no Android cada um ocupa 8. `glTexSubImage3D` tem 11 argumentos, então o tipo do pixel chegava errado e o envio do atlas falhava. Agora um trampolim lê a pilha com o layout do macOS.
2. **Botões sumidos.** O shader da interface usa `gl_FragCoord` com origem no canto superior esquerdo, o que o OpenGL ES não suporta. Com o Y invertido, só o que estava no meio da tela passava no teste de máscara. O shader agora é reescrito para inverter o Y.
3. **Sem HTTPS.** O SecureTransport do macOS agora roda sobre o TLS do próprio Android (`SSLEngine`), com validação de certificados pela loja do sistema. Junto veio a correção do errno 11 (`EAGAIN` no Linux, `EDEADLK` no macOS), que fazia toda leitura de socket parecer erro.

Com isso o jogo baixa perfil, skins e configuração online, e o menu aparece inteiro:

![Menu principal completo no S23: Worlds, Mods, Minigames, Servers, My Avatar, Settings e Quit](img/07-menu-completo.png)

### 6. Personagem no menu

Commit `cd32d9ea`.

O personagem era desenhado, mas invisível. O shader dos modelos declara valores padrão em uniforms, como `uniform float uGlobalTransparency = 1.0;`, e o GLSL do OpenGL ES não tem isso: o valor virava 0. A prévia do avatar usa esse caminho, então saía com transparência 0. Agora os valores padrão são lidos do código do shader e aplicados depois de cada `glLinkProgram`.

![Menu principal com o personagem da conta no centro, no S23](img/08-personagem.png)

### 7. Rumo à primeira partida (em andamento)

Para entrar em qualquer servidor, online ou local, o cliente gera um certificado de sessão autoassinado (RSA 2048) e o usa no QUIC (`libquiche`) com mTLS. No macOS isso passa pela API de chaves da Apple (`SecKey*`), pelo `SecItemExport`/`SecItemImport` e por um keychain temporário. Já existe:

- `SecKey*`, `SecIdentity*`, `SecItem*` e keychains em memória (`src/security.c`), com a criptografia no Java do Android (`KeyBridge.java`).
- Exportação da chave privada como PKCS#8 cifrado (PBES2), que o .NET lê. Foi testado no Mac contra o .NET de verdade, com e sem senha.

**Certificado de sessão.** Dois defeitos impediam a geração. O .NET cifra a chave exportada com 3DES-CBC, e o shim do `CCCryptor` só tinha AES (erro `-4305`). Depois ele reimporta a chave como PKCS#1 sem cifra pelo `SecItemImport`, que não aceitava o formato OpenSSL (erro `-25257`). Os dois estão corrigidos em `src/crypto.c` e `src/security.c`; o 3DES foi conferido contra o `openssl`.

**QUIC e entrada em servidor.** Faltavam funções do macOS no `libquiche`. As que importavam foram implementadas em `src/shims.c` e `src/posix.c`: `pthread_once` (sem ela o BoringSSL embutido nunca inicializava e a chave falhava com `-10`), semáforos do dispatch, `writev`, `dirfd`, `feof`/`ferror`/`fgets` e as consultas ao dyld. As funções de exceção C++ continuam sem implementação, e só importam se alguma exceção for lançada. O cliente conecta ao servidor online, baixa os assets e entra no mundo, depois de duas funções do CoreGraphics (`CGAssociateMouseAndMouseCursorPosition` e `CGSetLocalEventsSuppressionInterval`) virarem no-ops.

![Hytale dentro de um mundo num servidor online, no S23](img/09-em-jogo.png)

Defeitos conhecidos dessa primeira partida:

- A cena 3D sai escura: o terreno fica preto e só o que emite luz aparece (fogueira, partículas, vidro). Nenhum shader falha ao compilar ou ao fazer link (o cliente registra isso agora), todos os framebuffers ficam completos e não há erros de GL. A fogueira não ilumina o que está ao redor, o que aponta para a luz dinâmica (grade de clusters) ou para as texturas de terreno. Ainda sem causa confirmada.
- `std::sort<unsigned short>` (`__ZNSt3__16__sortIRNS_6__lessIttEEPtEEvT0_S5_T_`) do `libquiche` ainda não tem implementação.
- `backtrace`, `newlocale` e as fontes do CoreText seguem como `UNIMPLEMENTED`.

O mundo local é outra frente: o cliente sobe o servidor Java (`Server/HytaleServer.jar`, Java 25) com bibliotecas nativas que só existem para `linux-x64`, `win-x64` e `osx-arm64` (`libquiche`, `librocksdb`, `libzstd`). Rodar o Java do macOS pelo carregador exigiria ~450 funções novas, incluindo desenrolamento de exceções C++; a alternativa é um JDK para Android e recompilar essas três bibliotecas.

## Próximos passos

1. Achar a causa da cena escura (ver defeitos conhecidos). O `glClearTexSubImage` já recebe os argumentos de pilha no layout certo, mas isso não mudou a imagem.
2. Implementar `std::sort<unsigned short>` e as demais funções do `libquiche` que ainda são stubs.
3. Decidir o caminho do servidor local (Java do macOS pelo carregador ou JDK para Android). O `HytaleServer.jar` também precisa estar no aparelho.
4. Tela cheia: feito, a barra de status e a de navegação ficam escondidas (`HytaleActivity`).
5. Controles de toque.
6. Launcher: sair do estado "Launching" depois de abrir o jogo, e corrigir o menu de três pontos da conta.

## Continuar em outra máquina (Linux)

Tudo o que é preciso está no repositório, menos os arquivos do jogo, que já estão no S23.

1. Instale o .NET 10 SDK com a workload `android`, o JDK 21, o Android SDK (build tools 35, platform 35, NDK), CMake, Ninja e Git. Defina `ANDROID_HOME` se o SDK não estiver em `~/Android/Sdk`.
2. Clone `BelmanteGu/HyprismMobile` e use o branch `feature/android-apk`.
3. Siga o [guia de desenvolvimento](../Docs/content/en/development/android.mdx): `deps.sh`, `build.sh` e `android/build-apk.sh` dentro de `Sources/Hyprism.MachOLoader`, e `dotnet publish` para o launcher.
4. Os arquivos do Hytale (`Client`, `Assets.zip`, `UserData`) continuam em `/sdcard/Android/data/org.hyprism.game/files` no aparelho. Reinstalar o APK host com `adb install -r` não apaga esses arquivos; desinstalar apaga.
5. Para testar: abra o launcher, selecione a instância e toque em **Launch**. Para entrar num servidor sem tocar na tela, rode `android/test-server.sh` em `Sources/Hyprism.MachOLoader`; para o fluxo de mundo local, `android/test-world.sh`. Logs: `adb logcat -s HytaleLoader Hytale`.

Só os testes que comparam com as bibliotecas da Apple (`tests/crypto_vs_commoncrypto.c` e `tests/cxx_string_vs_libcxx.cpp`) precisam de um Mac.

## Atualização de 22/11/2026

- **Mundo local funcionando:** o cliente inicia sozinho um OpenJDK 25 (build do Termux) dentro do app, com as bibliotecas nativas do servidor compiladas para Android (quiche 0.30.0 com as três funções da Hypixel, RocksDB 11.2, zstd e zstd-jni). O host passou a `targetSdk 28` para poder executar o Java, e um *wrapper* troca o Shenandoah pelo G1 porque o seccomp do Android bloqueia `get_mempolicy`. Ferramentas em `Sources/Hyprism.MachOLoader/server`.
- **Carregador:** `fork`/`execve`, `-[NSProcessInfo environment]`, `newlocale`, `strtod_l`, `backtrace` e `-[NSArray lastObject]`.
- **Gamepad na tela:** um controle virtual do SDL; o jogo o reconhece como controle Xbox.
- **Desempenho:** 48 → 60 FPS com escala de render 50% e distância de visão de 64 blocos.
- **Iluminação:** corrigida. O cliente cria o alvo de luz do G-buffer (`outColor2`, "Full light") com `GL_RGB10` (`0x8052`), formato que só existe no OpenGL de desktop: o OpenGL ES não permite desenhar nele, então a luz do terreno nunca chegava à tela. O loader (`fix_TexImage2D` em `gl.c`) troca esse formato por `GL_RGB10_A2`. Como isolar: `HYPRISM_SHADER_REPLACE` mostrou albedo, normal, oclusão e uniformes do sol corretos e só a luz zerada; o `HYPRISM_GL_TRACE` mostrou o formato do anexo 2 do framebuffer. Imagens 14 a 16 do README.
- **Medição:** `HYPRISM_PERF=1` loga FPS e tempo de quadro a cada 2 s. No S23, em movimento, o modo de economia de energia do Android (GPU presa em 220 MHz) derrubava a média de ~69 para ~46 FPS; a memória (cliente ~2,5 GB, 1,4 GB deles de gráficos, mais ~950 MB do servidor Java) também pesa.
- **Suavidade (branch `dev`, ainda sem teste no aparelho):** o cliente roda sem VSync e sem limite, então no S23 (tela de 60 Hz) renderizava 70 a 100 quadros por segundo que ninguém via; isso só esquenta o SoC, que passa a limitar a GPU. Agora o loader força VSync (`HYPRISM_VSYNC=0` desliga) e o host Android se declara jogo (`appCategory`), pede modo de desempenho sustentado, fixa a atualização em 60 Hz (`HYPRISM_REFRESH` no `env.txt`, 0 deixa para o sistema), mantém a tela ligada e avisa quando a economia de energia está ligada ou o aparelho está quente. `android/bench.sh` repete o benchmark de movimento. **Validar com o aparelho:** comparar `bench.sh` com e sem `HYPRISM_VSYNC=0` e `HYPRISM_REFRESH=0`, mesmo lugar do mundo e aparelho frio. Mods de servidor de desempenho (HyFine, LeanCore, QuantumHy) ainda não foram testados com o servidor do build 34.
- **Servidor mais leve (branch `dev`, medido no emulador Android, ainda sem teste no S23):** o cliente sobe o servidor com as opções do desktop (`-Xms768M` e nenhum `-Xmx`), então a JVM cresce até 1/4 da RAM e não devolve memória. O wrapper `server/java` agora limita e encolhe o heap (256 MB a 1,5 GB, `HYPRISM_SERVER_HEAP`; G1 devolve memória ociosa), usa 2 threads de GC e 2 de JIT, roda o servidor fora do(s) núcleo(s) mais rápido(s) (`HYPRISM_SERVER_CORES`) com prioridade abaixo do jogo, e cria no aparelho um cache AOT do JDK 25 (1º mundo grava, 2º cria o cache em segundo plano, depois usa; `HYPRISM_SERVER_AOT=0` desliga). O APK leva o wrapper em `assets/java` e o instala em `files/java` ao abrir. Medido com o servidor do build 34 num emulador arm64 (API 35, JDK do Termux, mundo novo, sem jogador): RSS de 1.161–1.173 MB para 689–746 MB, CPU para subir de 46–48 s para 41–44 s, boot de 15,5–19,5 s para 13–14,5 s. No Mac (JDK 26): memória comprometida de 3.208 MB para 656 MB. Falta medir no S23 com jogador andando (heap com chunks carregados, temperatura).
- **Reescrever o servidor fora do Java:** não é viável. O `HytaleServer.jar` é código fechado da Hypixel (107 MB), muda a cada atualização e carrega plugins e mods por reflexão; compilá-lo com GraalVM `native-image` exigiria um alvo Android/Bionic que o GraalVM não suporta e distribuir um derivado do servidor. O caminho é afinar a JVM, como acima.

## Atualização de 24/11/2026

Tudo medido no Galaxy S23 com o jogador no mundo, salvo onde indicado.

- **Servidor do mundo:** com o jogador andando, o servidor gastava 1,9 núcleo; quase três quartos de um núcleo eram o G1 marcando memória sem parar, porque o heap estava apertado demais (`MaxHeapFreeRatio=30`). O wrapper `server/java` agora usa heap de 512 MB a 1,5 GB, regiões de 4 MB (os arrays de chunk deixam de ser objetos "gigantes"), marcação a partir de 70% fixos, metaspace e code cache já grandes, 3 threads no pool comum e nenhum GC periódico. O servidor também recebe `--boot-command "sleep offset --offset=0"` (o loop de tick girava a CPU nos últimos 3 ms de cada tick), `world tps 20` (`HYPRISM_SERVER_TPS`, o padrão do desktop é 30) e `--disable-file-watcher`. Resultado: ~1 núcleo, ~700 MB, coletor fora da lista dos que mais gastam. O log do GC fica em `files/server-gc.log`.
- **Pesa ao explorar:** andando para áreas novas, o servidor gasta ~1,5 núcleo gerando terreno; parado, ~0,06. A memória viva estabiliza em ~800 MB (não é vazamento). Uma área de 2 × 2 km em volta do jogador foi pré-gerada no Mac com o mesmo `HytaleServer.jar` (`ChunkConfig.PregenerateRegion` no `config.json` do mundo, 4.225 chunks em ~4 min) e copiada para o celular; a opção é tirada depois, senão o mundo tentaria pré-gerar a cada abertura.
- **Cache AOT:** a JVM só grava a configuração quando o servidor fecha normalmente (sair pelo menu); fechar o app mata o servidor. Depois de três tentativas sem sucesso o wrapper para de gravar.
- **Áudio:** `<files>/alsoft.conf` é criado pelo loader com estéreo simples (`panpot`) e reamostragem linear; `ALSOFT_CONF` aponta para ele. A maior parte do custo de áudio é do próprio Hytale (saída de áudio e difração, ~20% de um núcleo).
- **Controles na tela:** botões quadrados com o ícone da ação (Lucide, ISC) e a letra do controle no canto, seguindo os atalhos reais do Hytale vistos em Configurações > Controles: A pular, R3 agachar/deslizar/rolar, L3 correr, RT/LT ações, X interagir, RB + Y/X/B/A habilidades, D-pad ← emotes, → item utilitário, ↓ largar item, B voltar. Os botões de habilidade seguram o RB e apertam o outro 40 ms depois.
- **Login:** uma renovação de token que falhava por rede (celular sem internet por um instante, erro 5xx) apagava a sessão; agora só um 400/401 do servidor de tokens encerra a sessão, e só uma renovação roda por vez (o servidor de login da Hytale revoga a família de tokens se um token usado volta). A troca do código tenta por 3 minutos, porque o Android 15+ corta a rede do app em segundo plano enquanto o navegador está na frente. O link de login aparece no log (`adb logcat -s Hyprism`): quando o Cloudflare não passa no navegador do celular, abre-se o link no computador com `adb forward tcp:PORTA tcp:PORTA`. O `OfficialLaunchGate` trocou o `Mutex` por um arquivo travado, porque o `Mutex` era liberado em outra thread depois de um `await` e toda inicialização oficial falhava no Android.
- **Launcher:** no Android, sem a faixa de título do desktop, barra lateral de 196 dp com o logo do Hytale e a versão, sem o cartão da conta (a conta fica em Perfis), tela cheia, nome "Hytale" e ícone novo.
- **Mods de desempenho:** HyFine só traz presets e é anterior ao Update 5; LeanCore e o PerformanceSaver da Nitrado reduzem a distância de visão sob pressão e limitam o TPS, o que o wrapper já faz (TPS) ou piora o jogo (distância). Nenhum acelera a geração de terreno.
- **Mais leve, parte 2 (branch `dev`, compilado, falta testar no S23):**
  - Threads do cliente: quando o jogo dá nome a uma thread, o carregador tira as auxiliares (montagem de chunks, áudio, pacotes, pools) do núcleo mais rápido e baixa a prioridade da montagem de chunks; a thread principal fica com todos os núcleos (`HYPRISM_THREADS=0` desliga).
  - MobileGlues com `enableNoError: 2`: sem `glGetError` depois de cada chamada.
  - Sombras em meia resolução: a textura de profundidade quadrada de 1024+ é criada com metade do lado, e viewport/scissor acompanham enquanto o framebuffer dela está ligado (`HYPRISM_SHADOW_DIV`, 1 desliga).
  - Texturas grandes em meia resolução (`HYPRISM_TEXTURE_HALF=1`, desligado por padrão): RGBA8 de 2048+ por lado, com mipmaps e atualizações remapeados.
  - Perfil de GPU por programa (`HYPRISM_GPU_PROFILE=1`): consultas de tempo do driver, os mais caros no log a cada 5 s. É o passo para escolher qual shader emagrecer.
  - Pré-geração no celular: "Pré-gerar mundo" no menu ⋮ da instância abre uma tela no app do jogo que roda o servidor sozinho com `PregenerateRegion` em volta do jogador (1, 2 ou 4 km), mostra o progresso e para o servidor do jeito certo no fim. O jogo limpa uma região esquecida ao abrir.
- **Monstros sumindo (corrigido):** criaturas, NPCs e carrinhos de trilho apareciam e sumiam na frente do jogador. O teste de oclusão dos modelos (`HiZCullVS`) lê uma pirâmide de profundidade montada com geometry shader e lida por nível de mip com `texelFetch`; pelo MobileGlues no OpenGL ES ela sai errada e escondia modelos visíveis. O carregador reescreve o teste para marcar tudo como visível, mas continua lendo a pirâmide, porque o jogo exige que `uHiZBuffer` exista (com `return 1;` ele recusava os shaders com "Graphics Driver Error"). `HYPRISM_HIZ_CULL=1` mantém o teste original.
- **Medido no S23 depois disso, jogando na área pré-gerada:** servidor 0,6 núcleo e ~490 MB; jogo ~1 núcleo (thread principal 54%, montagem de terreno ~6%, áudio ~15%); GPU em 55% a 220 MHz; status térmico 1 (leve). As threads auxiliares ficam nos núcleos 0–6 e a principal em 0–7.
- **Servidor ainda mais enxuto (estudo medido no Mac, falta medir no S23):** o heap vivo do servidor sem jogador é ~295 MB (assets ~140, métricas por sistema ~35, builders de NPC ~34, módulos ~27, worldgen ~25), então 150 MB não é alcançável; o piso realista é ~450–500 MB de footprint parado. Feito: `ActiveProcessorCount=3` (geração de terreno com 3 workers em vez de 6; com 2 o plugin de worldgen v2 cria um pool de 0 e o servidor não sobe), 2 threads no pool comum e no Netty, code cache de 96 MB (71 → 56 threads, medido no Mac), e o `patch-server-jar.py` passa a amostrar as métricas de cada sistema ECS 1 vez por segundo em vez de 30 (heap vivo 325 → 290 MB, medido). Opcionais: `HYPRISM_SERVER_GC=serial` (~50 MB a menos, pausas maiores) e `HYPRISM_SERVER_JIT=c1` (menos compilação, código mais lento). Desligar plugins pelo `config.json` (`"Mods": {"Hytale:X": {"Enabled": false}}`) só economizou ~5 MB e ficou de fora.
- **Medido no S23 com o servidor enxuto (2 min depois de entrar no mundo, 25/11 12:16):** servidor 0,52 núcleo e 56 threads, `ActiveProcessorCount=3` aplicado; memória viva depois das coletas mistas 463–520 MB (de manhã, com 10 min de jogo, 614–653 MB); RSS 580 MB (pico de 1,1 GB ao subir); nenhuma coleta full; status térmico 1 a 49,9 °C. Falta repetir com o jogo estável e explorando terreno novo.

## Atualização de 25/11/2026

- **Tocar na tela, estilo Bedrock (compilado, falta testar no S23):** opção do painel de configurações do jogo. A mira fica fixa no centro da tela e um dedo na área de câmera age nela, onde quer que toque: toque rápido = gatilho esquerdo (usar/colocar), segurar 220 ms = gatilho direito (quebrar/bater) enquanto o dedo ficar, dedo que se move = só câmera. O botão de bater/quebrar (espada) some nesse modo e o de defender (escudo) continua; o analógico passa para o canto inferior esquerdo, e o resto da tela recebe os toques. (Uma primeira versão virava a câmera até o ponto tocado com movimento de mouse injetado; era o contrário do que se queria, e saiu junto com `nativeMouseMove`, o campo de visão e o ajuste da mira.)
- **Barra superior:** o olho troca a visão da câmera (tecla V, ação `SwitchCameraMode` do cliente, pelo caminho de teclas do SDL; o Hytale não tem botão de controle para isso) e um ícone de gamepad mostra e esconde os controles (segurar abre o editor de layout).

- **Configurações dentro do jogo (compilado, falta testar no S23):** as opções do celular saíram do launcher e passaram a um painel nativo do Android desenhado sobre o jogo (`GameSettingsPanel`), aberto pela engrenagem na barra superior dos controles (ou pelo botão do olho quando o pad está desligado). A tela de opções do próprio Hytale é do cliente e não aceita itens novos; mexer nos arquivos dela violaria os termos e quebraria a cada atualização. O painel tem: resolução do 3D (540p a 240p), modo bateria, texturas mais leves, pré-gerar mundos novos, tamanho geral dos controles (vale na hora) e o editor de posição e opacidade. Resolução, bateria e texturas são lidas na partida: o painel avisa e oferece "Reiniciar o jogo agora" (`RestartActivity`, num processo `:restart`: manda SIGTERM ao servidor do mundo para salvar, encerra o processo do jogo e abre o `SetupActivity` de novo com os mesmos extras, sessão incluída). As opções ficam em `GameSettings` (SharedPreferences do processo do jogo).
- **HUD do jogo maior (pesquisa):** o jogo não tem escala de interface nas opções (`Settings.json` só tem `RenderScale`), e a escala da interface do cliente segue a altura da janela ÷ 1080, então a HUD ocupa sempre a mesma fração da tela: nenhum truque uniforme (janela virtual, resolução) a aumenta. O cliente importa `SDL_GetDisplayContentScale` e tem uma propriedade `UiScale`; `HYPRISM_CONTENT_SCALE=<x>` no `env.txt` responde esse valor, para ver no S23 se a interface o segue. Falta testar; se não seguir, o caminho é um patch em memória do cálculo do `UiScale` no cliente.


- **Controles na tela com o visual do jogo mobile:** barra superior com sete botões escuros (sair, chat, menu, lista, relógio, olho, convidar), botões octogonais para correr, bloquear, pular, agachar, atacar e inventário, e o joystick num quadrado translúcido com losango em degraus. Os glifos foram recortados da imagem de referência; as cores e proporções foram medidas nela. As posições são relativas à altura da tela e à borda esquerda, direita ou ao centro, então o desenho mantém a proporção em 16:9 e em 19,5:9. Botões sem glifo na referência (interagir, habilidades, hotbar anterior e próxima, largar item) ficam com os ícones Lucide no mesmo estilo. O botão do olho liga e desliga o pad; segurar abre o editor de layout. As posições salvas antes deste ajuste são ignoradas (chave `pos2.`).
- **Toque direto nos menus (compilado, falta testar no S23):** o pad só aparece enquanto o jogo é dono do ponteiro (`nativeCaptured`: modo relativo do mouse ou cursor escondido). Em menus e modais o toque vira mouse comum. Até o jogo ser visto capturando o ponteiro uma vez, os controles ficam sempre visíveis, para o caso de o cliente não usar esse estado. Dois dedos rolam listas: o movimento vira eventos de roda do mouse (`w_PollEvent` em `sdl_scale.c`); quando o segundo dedo encosta, o botão esquerdo que o primeiro apertou é solto, para o jogo não começar a arrastar um item, e a contagem de dedos zera ao perder o foco. Validado no código: o cliente importa `SDL_SetWindowRelativeMouseMode` e tem os campos `MouseRelativeMode`/`MouseGrabbed`, e o SDL guarda esse estado numa marca da janela que `nativeCaptured` lê, independente de haver mouse; o cliente não importa `SDL_HideCursor`/`ShowCursor`, então só o modo relativo conta. Falta ver no S23 se o cliente liga o modo relativo ao jogar com o gamepad virtual (`adb shell setprop log.tag.HytalePad VERBOSE` mostra cada mudança).
- **Hotbar por toque (compilado, falta testar no S23):** tocar numa faixa de nove slots no centro, abaixo da barra de vida, injeta as teclas 1 a 9 pelo caminho que o próprio SDL usa para teclas reais no Android (`SDLActivity.onNativeKeyDown/Up`), que atualiza o estado do teclado além de enfileirar o evento: o cliente importa `SDL_GetKeyboardState` e `SDL_PollEvent`, então os dois jeitos de ler funcionam. (A primeira versão usava `SDL_PushEvent`, que não atualiza o estado.) Não aumenta o HUD do jogo, só a área de toque.
- **Gamepad físico:** ao conectar um controle USB ou Bluetooth, o pad virtual é desanexado e escondido, e o toque continua como mouse; ao desconectar, volta ao que estava salvo.

## Atualização de 29/12/2026: Hytale 0.8.3, S25 e A32

Aparelhos: Galaxy S25 (Snapdragon 8 Elite, Adreno 830, Android 17) e Galaxy A32 4G (Helio G80, Cortex-A75/A55, Mali-G52, 4 GB, Android 13).

![Mundo local no Galaxy A32](img/a32-mundo-0.8.3.jpg)

### O que impedia de jogar

| Problema | Causa | Conserto | Conferido em |
| --- | --- | --- | --- |
| Servidor não preparava (#33, #34) | A 0.8.3 tem `native/linux-arm64` e não chama mais o Quic no `HytaleServer`; a 0.8.0 usa `QuichePlatform` | `ServerSetup` e `patch-server-jar.py` reconhecem os três formatos (0.7, 0.8.0, 0.8.3); a troca das métricas nunca mais impede de abrir | S25, A32 |
| Cliente fechava ao abrir | O cliente passou ao .NET 11, que calcula hashes com o CryptoKit (Swift) | `dotnet_crypto.c` acha os pontos de entrada pelo que cada um chama e os aponta para `crypto.c` | S25, A32 |
| Servidor local não subia | O .NET 11 abre processos com `posix_spawn` | `process.c` | S25, A32 |
| Download parava (#32) | O Android corta a rede 5 s depois de o app sair da tela, e a falha apagava o arquivo parcial | Serviço em primeiro plano; mais tentativas; retomada (vista em duas quedas reais) | S25 |
| Fechava em Cortex-A78, A75... (#29, talvez #4 e #24) | Faltam LRCPC2, SHA3 e SHA512 | `cpu_compat.c` reescreve cada instrução na primeira vez; SHA512 é emulado. Parte da ideia veio do PR #28, de jh6618360-crypto | A32 |
| Jogo em pé e chiado na tela (talvez #30) | O SDL liberava a orientação do usuário; em pé, o buffer de profundidade quadrado era confundido com mapa de sombra | Sempre deitado; só potência de dois conta como mapa de sombra | A32 |
| Sombra andava com a câmera (#31) | O raio de `uFarCorners` não bate com a geometria | O raio sai de `InvViewProjectionMatrix` | S25 |

Os testes `cpu_compat_test.c` (19.041 comparações no S25) e `cpu_sha512_test.c` (400.000 no Mac) comparam as substitutas com as instruções reais.

### Desempenho no A32

O A32 fechava por falta de memória ao entrar no mundo. O perfil de pouca memória (menos de 5 GB) liga sozinho.

| Medida | Antes | Depois |
| --- | --- | --- |
| Memória de vídeo no menu | 850 MB | 376 MB |
| FPS no menu 3D | 19 | 42 |
| Entrar no mundo | Fechava | Entra em cerca de 3 min 40 s |

Trocas feitas ao vivo, no mesmo quadro e na mesma sessão (o FPS muda com a hora do jogo e a temperatura, então só vale comparar dentro da sessão):

| Ajuste | FPS |
| --- | --- |
| Como o jogo faz | 26,6 |
| Sem desenhar a pirâmide de oclusão | 30,4 |
| E sem amostras de oclusão ambiente | 35,5 |

- **Pirâmide de oclusão:** são uns 157 mil vértices por quadro para um teste que já estava desligado (`HiZCullVS`). Vale para todos os aparelhos.
- **Tela em 540p:** o jogo mantém dezenas de buffers do tamanho da tela, seja qual for o `RenderScale`; reduzir a superfície inteira reduz todos.
- **Texturas de blocos:** na 0.8 viraram camadas de uma textura só (8192x1556x4, 194 MB); vão pela metade. As de personagens ficam no tamanho original em 16 bits, porque a metade quebrava os contornos.
- **Launcher:** fecha enquanto o jogo roda, só no perfil de pouca memória.

### Estudo: para onde vai o quadro no A32

O custo não está no jogo, e sim em dar ordens à GPU: num quadro de uns 35 ms, 29 ms foram em chamadas OpenGL (`HYPRISM_GL_CALLS=1`, vista aberta, recém-entrado no mundo).

| Chamada | Vezes por quadro | Tempo |
| --- | --- | --- |
| `glBindFramebuffer` | 28 | 8,1 ms |
| `glUnmapBuffer` | 8 | 4,4 ms |
| `glDrawArrays` (tela cheia) | 30 | 4,1 ms |
| `glGenerateMipmap` | 4 | 3,8 ms |
| `glDrawElements` | 39 | 1,6 ms |

- **Buffer de 24 MB (corrigido):** a cada quadro o cliente mapeia o buffer inteiro sem sincronizar, escreve um pouco e desmapeia. O driver Mali limpa o cache dos 24 MB a cada vez (3,3 a 4,4 ms). `gl_buffers.c` o mantém mapeado com memória coerente: 0,15 ms.
- **Mipmaps:** oclusão do sol (512x256), brilho da cena (256x1), e duas imagens de 600x270. Cada nível é um passe. Falta medir sem cada uma com a câmera parada.
- **28 telas por quadro:** a ARM recomenda juntar passes e descartar o que não será lido (`glInvalidateFramebuffer`). É o maior custo que resta.

Referências: [atualização de recursos](https://developer.arm.com/community/arm-community-blogs/b/mobile-graphics-and-gaming-blog/posts/mali-performance-6-efficiently-updating-dynamic-resources) e [framebuffers](https://developer.arm.com/community/arm-community-blogs/b/mobile-graphics-and-gaming-blog/posts/mali-performance-2-how-to-correctly-handle-framebuffers) em GPUs Mali.

### O que não funcionou

- Redução das sombras, cópias de cascata, nuvens e `GL_DEPTH_CLAMP`: nenhum era a causa da sombra que andava.
- O MobileGlues continua informando um buffer apagado como ligado. Religar esse nome quebrava todas as texturas criadas depois.
- Os tempos por passe do Mali (`HYPRISM_GL_FRAME`) servem para achar suspeitos, não para somar: incluem espera. O que decide é a troca ao vivo (`HYPRISM_TUNE`).

### Falta

- 45 FPS estáveis dentro do mundo no A32 (depois 60) e mais distância de visão.
- Repetir no S25 com a versão atual, e confirmar #4, #24, #29 e #30 com quem relatou.

### Versão 1.1.0

| Problema | Causa | Correção | Conferido |
| --- | --- | --- | --- |
| Erro ao sair do mundo | A ponte não tinha `waitid`: o jogo achava que o servidor já fechado ainda rodava, escrevia para ele e caía com `Broken pipe` | `waitid` em `process.c`, com `tests/waitid_test.c` | S25 |
| Animações não abriam | A 0.8.3 trocou os botões, e o overlay tomava o cursor da roda por um menu e a fechava em 0,3 s | `SelectorWheel.java` segura o botão; o dedo aponta e solta para escolher | S25 |
| Mochila, mapa e menu com a ação errada | Os botões de gamepad mudaram na 0.8.3 | Vão pelas teclas Tab, M, Esc e P, que não mudaram | S25 (lista de controles do jogo) |
| Topo das construções cortado | O mundo da 0.8.3 é feito de cubos de 32 blocos e a distância de visão conta para cima; o perfil de pouca memória usava 64 | Passou a 96. Com 128 o mundo aparece inteiro, mas o Android fechou o jogo por memória no A32 | A32, com 96 |
| "Preparando o mundo novo" não ajudava | A região de pré-geração virou uma caixa 3D; o formato antigo gerava pedaços em alturas erradas | Formato novo, com etapa, tempo e progresso na tela | A32: 512 x 512 m em cerca de 1 min 40 s; S25: 1 km x 1 km em cerca de 1 min 20 s |
| Pausas de 8 a 10 s sem chegar terreno | Coleta serial de todo o heap a cada crescimento do cache de código | G1 também com pouca memória | A32: até 0,2 s gerando, 1,9 s com o jogo aberto |
| Launcher gastava um núcleo durante o jogo | Sem superfície, nada dá ritmo às animações | O conteúdo sai da janela em segundo plano; sem Discord no Android | S25: 0% |
| Teclado encolhia o jogo | A superfície seguia a área visível | Tamanho fixo | A32 e S25 |
| Instalação nova fechava no A32 | O jogo só cria os ajustes na primeira abertura, tarde demais para o perfil de pouca memória: entrava com distância 192 | `SetupActivity.createSettings` escreve os valores iniciais antes, e o jogo completa o arquivo | Segundo A32: abriu com 96 |
| Mundo novo fechava no A32 | Terreno sendo gerado com o jogo aberto, somado à gravação do cache AOT do servidor: cliente com cerca de 1,8 GB e servidor com cerca de 1,1 GB, contando a memória comprimida | Com 4 GB o cache não é mais feito, e um mundo ainda não preparado começa com alcance de 64 blocos (`HYPRISM_NEW_WORLD_RADIUS`, pelo `MaxViewRadius` do mundo); depois da preparação volta ao valor próprio | Segundo A32: mundo criado dentro do jogo ficou aberto 5 min 30 s sem ser fechado (antes fechava aos 37 s e aos 86 s); depois de preparado, outro mundo voltou a 32 |

No S25, com distância 192, a média foi de 58 FPS (mínima de 51,6) andando por 44 s. No A32, num mundo novo, foram 49 a 51 FPS parado e 37 a 45 andando, com distância 64. No segundo A32, com distância 96: 38 a 41 FPS parado num mundo já preparado e cerca de 35 (29 a 39) num mundo recém-criado, com o terreno ainda sendo gerado. Com o alcance inicial de 64 blocos, o mundo recém-criado deu 21 FPS no primeiro minuto (com uma pausa de 6 s) e de 44 a 54 nos minutos seguintes, parado.

### Falta

- 45 FPS estáveis dentro do mundo no A32 (depois 60).
- Névoa azul: vista no A32 e no S25 no modo Desempenho. No segundo A32 ela apareceu e sumiu sozinha com a câmera parada, então pode ser a névoa do próprio jogo, que muda com a hora. O cálculo da luz do sol em um quadro a cada três (`HYPRISM_SUN_FRAMES=3`) ficou desligado por suspeita; a comparação não foi conclusiva porque o personagem andou.
- Próxima versão, no A32: menos passes e mipmaps por quadro; fazer o cache AOT do servidor na tela de preparação, com o jogo fechado (a compilação do Java gastou em média uns 65% de um núcleo num mundo novo); reduzir a memória de vídeo (jogo e servidor somavam cerca de 1,4 GB em memória comprimida).
- Medir o ganho de invalidar os buffers e de limitar os níveis de mipmap.
- Confirmar #4, #24, #29 e #30 com quem relatou.
