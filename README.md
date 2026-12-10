# VibeZ

VibeZ é uma aplicação nativa para comunicação em tempo real. A fundação atual entrega um servidor headless com canais, presença e relay UDP validado, um cliente com interface gráfica Qt 6 e um cliente de console, ambos transmitindo voz ponta a ponta usando WASAPI e Opus, com compartilhamento de tela e do som do computador. O acesso é por apelido, sem conta, senha ou token — uma decisão de projeto.

## Baixar os instaladores

| Produto | Arquivo | Tamanho |
|---|---|---|
| Cliente (voz + tela) | [VibeZ-Setup-0.9.1.exe](dist/VibeZ-Setup-0.9.1.exe) | 11,3 MiB |
| Servidor | [VibeZServer-Setup-0.9.1.exe](dist/VibeZServer-Setup-0.9.1.exe) | 2,8 MiB |

Windows 10/11 x64. A instalação é por usuário e não pede administrador. Os instaladores não são assinados digitalmente: se o SmartScreen aparecer, use **Mais informações → Executar assim mesmo**.

> A 0.3.0 não tem o atualizador embutido: quem já usa essa versão precisa instalar a 0.4.0 uma vez manualmente. A partir da 0.4.0, o próprio aplicativo consulta, baixa e instala as próximas versões.

A release oficial fica em [github.com/Miguel00Roza/VibeZ/releases](https://github.com/Miguel00Roza/VibeZ/releases).

SHA256:

```text
VibeZ-Setup-0.9.1.exe        SHA-256 220ba6d0a5e9931441679611b7f863102540a2af9c4351731fcb102bfdd56f5d
VibeZServer-Setup-0.9.1.exe  SHA-256 f8bc8aaf4bbf41a51ee7866a44f692f81ec3a4c54c54f05d5a2fd989ec8d6235
```

## Novidades da 0.9.1

- Corrige a compilação do servidor em Linux/Alpine com GCC 14, separando o construtor padrão de `OutboundQueue` da sobrecarga que recebe configuração.

## Novidades da 0.9.0

- **Compartilhamento mais fluido e resiliente**: fila de envio limitada e não bloqueante, controle adaptativo de bitrate, cadência orientada pela captura e recuperação após perda de quadros.
- **Codificação H.264 acelerada pela GPU**: conversão de BGRA para NV12 na GPU reduz cópias e uso de CPU durante a captura.
- **H.264 no visualizador web**: navegadores compatíveis decodificam a transmissão com WebCodecs, mantendo JPEG como alternativa.
- **Diagnóstico de vídeo**: métricas de filas, bitrate, quadros descartados e FPS ajudam a identificar gargalos.

## Novidades da 0.8.1

- **Transmissão no visualizador web**: o JPEG de compatibilidade acompanha a taxa de captura configurada, até 60 FPS, em vez de ficar limitado a cerca de 2 FPS nos perfis comuns.

## Novidades da 0.8.0

- **Compartilhamento em H.264 com aceleração de hardware**: o cliente negocia com o servidor e usa o codificador de vídeo da GPU (NVENC, AMF ou QuickSync) quando disponível, com fallback automático para o codificador de software do Windows. O resultado é muito mais qualidade por Mbps e menos banda que o JPEG puro.
- **Compatibilidade sem quebrar ninguém**: além do H.264, o cliente envia um JPEG de baixa taxa como companheiro; clientes antigos e o visualizador no navegador continuam recebendo JPEG, e o servidor só encaminha H.264 para quem declarou suporte no Hello. Se o decoder falhar, a transmissão volta sozinha para JPEG.
- **Diálogo de compartilhamento com prévia ao vivo**: escolha monitor, janela ou região, veja o quadro antes de transmitir e ajuste perfil (Automático, Economia, Equilibrado, Alta qualidade, Fidelidade/LAN), resolução de 640p até a nativa, 15/30/60 FPS, bitrate, codec (Auto ou somente JPEG), cursor e som do computador.
- **Seleção de região em tela cheia**: um overlay translúcido sobre todos os monitores permite arrastar a área exata; a seleção é convertida de coordenadas lógicas para pixels físicos, com correção de DPI.
- **Visualizador mais completo**: controles que aparecem ao mover o mouse e somem sozinhos em tela cheia e na janela flutuante (Ajustar/Preencher/1:1, zoom, sair), além de **gravar a transmissão em MP4** com o Sink Writer do Windows, salvo na pasta Vídeos.

## Novidades da 0.7.0

- **Aparência personalizável**: temas Escuro VibeZ, OLED, Aubergine e Claro, cor de destaque configurável e escala da interface de 90% a 120%, com prévia imediata, restauração do padrão e salvamento entre sessões.
- **Tema aplicado de ponta a ponta**: paleta atualiza a janela, configurações, seleções, chat e menções; o ícone da janela e da bandeja acompanha a cor de destaque.

## Novidades da 0.6.0

- **Qualidade visível por participante**: cada pessoa na lista ganha um ponto verde, amarelo ou vermelho calculado com ping, perda e jitter reais do caminho até ela.
- **Painel de estatísticas de rede**: no menu do servidor, **Estatísticas de rede** mostra transporte (UDP/TCP), versão do protocolo, ping do servidor, perda de saída, bytes enviados/recebidos, NACKs e a qualidade individual de cada participante, atualizando a cada segundo.
- **Fallback TCP automático**: se o UDP for bloqueado por firewall ou rede corporativa, o cliente detecta a ausência do eco, muda a mídia para um túnel TCP no mesmo canal de controle e volta para UDP sozinho quando a rede melhora. Também há a opção **Forçar mídia por TCP** no painel.
- **IPv6 dual-stack**: o servidor escuta em `[::]` aceitando IPv4 e IPv6 na mesma porta, com fallback para IPv4 quando a pilha IPv6 está desligada.
- **Bitrate adaptativo**: vídeo ajusta o alvo de banda sozinho (AIMD) conforme a perda reportada pelos receptores, e o Opus baixa de 32 para 24 ou 16 kbps quando a rede aperta — voz tem piso próprio para nunca sumir.
- **NACK e keyframe inteligente**: fragmentos perdidos são pedidos de volta e reenviados; uma rajada de perdas dispara um pedido de quadro-chave para a imagem se recuperar rápido em vez de ficar quebrada.
- **Protocolo v5 com transição**: o cliente novo usa v5 (capacidades, ping, relatórios e túnel TCP); o servidor continua aceitando clientes v4 e só envia os recursos que cada um declarou suportar.

## Estado atual

- `VibeZServer.exe`: servidor TCP/UDP, com canal `Lobby`, criação/remoção de canais, entrada/saída, mute e estado de compartilhamento.
- Servidor headless também compila e roda em Linux/Alpine e em Docker, com os mesmos canais, relay UDP e visualizador web. O cliente gráfico e o áudio WASAPI continuam exclusivos do Windows.
- `VibeZ.exe`: cliente com interface gráfica Qt 6 (Widgets). Permite conectar, criar/entrar em canais, ver participantes e níveis de voz, mutar o microfone, tratar a voz com cancelamento de eco, supressão de ruído, ganho automático e portão por detecção de voz, ajustar o volume de voz e o volume do som da tela de cada participante, compartilhar a tela (monitor, janela ou região, com prévia e em H.264 acelerado por hardware ou JPEG) com o som do computador, assistir à transmissão de um participante em uma janela própria, gravar a transmissão em MP4, pedir keyframe e reiniciar o áudio sem desconectar.
- **Configurações** (`Ctrl+,`): diálogo com seções Aparência, Áudio, Identidade, Vídeo e Atualizações. Aparência oferece os temas Escuro VibeZ, OLED, Aubergine e Claro, cor de destaque personalizável e escala da interface com prévia imediata. As demais seções incluem escolha de microfone e alto-falante, testes de áudio, tratamento de voz, qualidade de vídeo (com preferência por H.264 e captura do cursor), push-to-talk e verificação de atualizações. Tudo fica salvo em `%APPDATA%\VibeZ\VibeZ.ini`.
- **Bandeja do Windows**: fechar a janela durante uma chamada só a esconde — a sessão, o áudio e o push-to-talk continuam ativos. O ícone da bandeja fica cinza e cortado quando o microfone está mudo, abre a janela com um clique e oferece **Abrir**, **Microfone**, **Ensurdecer**, **Fechar para a bandeja** (ligado por padrão) e **Sair** (a saída de verdade). Notificações nativas avisam quando alguém entra, sai ou começa a compartilhar, e quando a conexão cai, desde que a janela não esteja em foco.
- **Atalhos globais**: `Ctrl+Shift+M` alterna o microfone e `Ctrl+Shift+D` alterna o ensurdecer, mesmo com a janela escondida na bandeja. Ensurdecer silencia todo o áudio recebido no próprio cliente (sem avisar o servidor) e muta o microfone junto, como no Discord; ao desensurdecer, o microfone volta apenas se ele estava ativo antes. Se outro programa já usa a combinação, o cliente avisa no registro e segue sem aquele atalho.
- **Atualizações automáticas**: a versão instalada consulta as releases oficiais no GitHub (no máximo uma vez por dia, se a opção estiver ligada), avisa na bandeja e oferece **Baixar atualização** na tela inicial. O download é conferido com SHA-256 e uma assinatura ECDSA P-256 antes de qualquer execução; o cliente fecha, o instalador roda em silêncio com `/VERYSILENT` e o `VibeZUpdater.exe` reabre o VibeZ já atualizado. A versão atual também aparece no rodapé da tela de conexão, que traz o botão **Verificar atualizações**.
- **Reconexão com memória**: se a conexão cair, o cliente tenta voltar com backoff exponencial e jitter (0,5 s → 5 s), mostra uma faixa âmbar no topo com o número da tentativa e, ao reconectar, republica mute e compartilhamento e **reentra no canal** em que você estava. O chat continua com o histórico local, então nem a conversa some.
- **Áudio que se recupera sozinho**: um vigia de 2 em 2 segundos percebe quando o microfone ou a saída param de funcionar (headset desconectado, por exemplo), dá alguns segundos para o WASAPI se recuperar e então recria as streams — até quatro tentativas, avisando no registro e por notificação. Trocar o dispositivo padrão do Windows no meio da chamada também move o áudio para o novo endpoint sem derrubar a sessão.
- **Chat com memória**: as mensagens ficam guardadas por servidor e canal em `%APPDATA%\VibeZ\history\*.jsonl`, sobrevivem a reinícios e carregam as últimas 200 ao entrar no canal (teto de 1 MiB / 400 linhas por arquivo, com descarte das mais antigas). Mensagens seguidas da mesma pessoa em até 5 minutos são agrupadas, `@apelido` destaca a mensagem e a aba **Chat** ganha um contador quando chega algo com a janela fora de foco. Enter envia, Shift+Enter quebra a linha, e o botão direito no histórico oferece **Limpar conversa deste canal**.
- **Indicador de digitando**: enquanto alguém escreve, o rodapé do chat mostra “Fulano está digitando…”, com envio limitado a um aviso a cada 2 segundos e desaparecimento automático após 4 segundos. É opcional no protocolo: clientes antigos simplesmente ignoram.
- Áudio tolerante a falhas: reprodução e captura abrem de forma independente. Se o microfone falhar (por exemplo, o dispositivo escolhido foi desconectado), a chamada continua e a interface avisa “Ouvindo, mas o microfone falhou…”.
- `VibeZConsole.exe`: cliente de linha de comando mantido para diagnóstico e automação.
- Protocolo binário **versão 5**: TCP para controle e UDP para mídia, com túnel TCP opcional quando o UDP está bloqueado. A versão 5 negocia capacidades no Hello (incluindo suporte a H.264), adiciona ping/pong, relatórios de recepção, NACK e keyframe sob demanda; os cabeçalhos de mídia continuam no formato v4 e o servidor ainda aceita clientes v4 durante a transição, restringindo recursos pelo que cada peer declarou. O áudio da voz e o som do computador viajam como fluxos Opus independentes, identificados por flag. O servidor só encaminha mídia de usuários autenticados no mesmo canal, descarta áudio de usuários mutados e vídeo/som de tela de quem não está compartilhando. Keepalives UDP mantêm o mapeamento NAT, confirmam o caminho UDP e ensinam o endpoint real de cada cliente.
- Áudio ponta a ponta: captura WASAPI em modo compartilhado (48 kHz mono PCM16), quadros Opus de 20 ms (32 kbps para voz e 96 kbps para som da tela, com FEC e DTX na voz), jitter buffer independente por fluxo e usuário, decode, mixagem por usuário e reprodução WASAPI. As threads de áudio usam MMCSS e opt-out de throttling para continuar estáveis com a janela minimizada, e as streams WASAPI se recriam automaticamente após erros de dispositivo.
- Compartilhamento de tela: captura do monitor, de uma janela ou de uma região pelo Windows Graphics Capture, com prévia ao vivo antes de transmitir (perfis prontos, resolução de 640p à nativa, 15/30/60 FPS, bitrate, cursor e som do computador). O vídeo usa H.264 acelerado por hardware (NVENC, AMF ou QuickSync) com fallback para o codificador de software do Windows; o servidor só entrega H.264 a quem declarou suporte no Hello e mantém um JPEG de baixa taxa para clientes antigos e para o visualizador web. Se o decoder falhar, o cliente volta sozinho ao JPEG. A fragmentação em datagramas UDP, a remontagem por `(sessão, frame)` com múltiplos frames em voo, o envio ritmado e o orçamento de bytes por frame continuam valendo para os dois codecs, com o teto escolhido como ponto de partida do controle adaptativo. O visualizador remoto abre em uma janela própria por participante, com zoom pela roda do mouse, arraste para inspecionar detalhes, controles auto-ocultáveis em tela cheia/PiP e gravação local em MP4.
- Visualizador no navegador: o próprio servidor reutiliza os fragmentos de vídeo já retransmitidos e publica a tela compartilhada em uma página web, sem instalar nada no PC ou no celular. A página tem seletor de quem está compartilhando, acompanhamento automático do compartilhamento mais recente, status ao vivo, resolução, tela cheia, picture-in-picture (com alternativa para navegadores sem a API de janela flutuante), download do quadro atual, reconexão automática e **som do computador** com botão de ativar/desativar e volume próprio.
- Cliente sem bloqueio: `ClientSession` compartilha rede, áudio e vídeo entre a GUI e o console; a interface apenas consulta eventos e níveis por um timer de 20 ms.
- Reconexão automática com backoff exponencial e jitter, contador de tentativas exposto à interface e reentrada automática no canal.
- Testes de protocolo (incluindo decodificação legada v4), qualidade de rede (perda/jitter/ABR), áudio, dispositivos WASAPI reais, vídeo (round-trip H.264 por hardware/software e gravação MP4), integração do servidor, rede (negociação v5, eco UDP, ping e túnel TCP), voz, reconexão, chat (histórico e compositor), configurações (arquivo e diálogo), atualizações (versão, manifesto, assinatura e download) e visualizador web (vídeo e som) sobre o transporte via CTest.

Ainda não há autenticação por senha, TLS/DTLS nem criptografia. A ausência de autenticação é uma **decisão de projeto**: o acesso é aberto por apelido, sem conta e sem token — quem alcança a porta TCP/UDP do servidor entra. Se um dia for necessário restringir o acesso, o caminho previsto é uma senha única opcional do servidor, e não cadastro por usuário. O vídeo usa H.264 acelerado por hardware quando disponível, cai para o codificador de software do Windows e mantém um JPEG de compatibilidade para o navegador e clientes antigos; há fallback automático para TCP quando o UDP não passa. O relay de mídia é via servidor; não há conexão P2P nem STUN/TURN. Para uso fora da LAN, hospede o servidor em uma máquina acessível publicamente e libere **a mesma porta TCP e UDP**; CGNAT pode impedir conexões de entrada.

## Compilação (Windows 10/11 x64)

Requer Visual Studio 2026 com ferramentas C++ e CMake 3.25 ou superior. As dependências são declaradas em `vcpkg.json` (Opus, spdlog, stb e Qt 6 `qtbase` com Widgets e `windeployqt`). O tratamento de voz usa o SpeexDSP, que fica embutido em `third_party/speexdsp` (BSD-3-Clause) e não precisa de vcpkg. Abra um *Developer Command Prompt for VS x64* e instale as dependências uma vez:

```powershell
vcpkg install --triplet x64-windows
```

Em seguida:

```powershell
cmake --preset windows-debug
cmake --build out/build/vibez-windows-debug --config Debug
ctest --test-dir out/build/vibez-windows-debug -C Debug --output-on-failure
```

Os executáveis serão criados em `out/build/vibez-windows-debug/Debug/`. O `opus.dll` e as DLLs/plugins do Qt são copiados automaticamente para o lado de `VibeZ.exe`. Se o Qt estiver em outro prefixo, ajuste `CMAKE_PREFIX_PATH` ou a variável de ambiente `PATH`.

## Servidor no Linux

O cliente gráfico e o áudio WASAPI continuam exclusivos do Windows, mas o servidor headless roda em Linux/musl sem mudanças de protocolo. O CMake separa os dois produtos:

- `VIBEZ_BUILD_SERVER` (padrão `ON`): compila `VibeZServer` em Windows e Linux.
- `VIBEZ_BUILD_CLIENT` (padrão `ON` apenas no Windows): compila a GUI Qt, o cliente de console e o áudio WASAPI.

Em Debian/Ubuntu, as dependências do servidor são `build-essential`, `cmake`, `ninja-build`, `pkg-config` e `libopus-dev`. No Alpine, `build-base`, `cmake`, `ninja`, `pkgconf` e `opus-dev`. O Opus é encontrado via `pkg-config`; não é necessário vcpkg no Linux.

```bash
cmake --preset linux-release
cmake --build out/build/vibez-linux-release
ctest --test-dir out/build/vibez-linux-release --output-on-failure
./out/build/vibez-linux-release/VibeZServer --print-config
```

Os presets `linux-debug` e `linux-release` já passam `VIBEZ_BUILD_CLIENT=OFF`. Sem preset:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DVIBEZ_BUILD_CLIENT=OFF -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

No Linux, `vibez_server_integration_tests` e `vibez_web_tests` também rodam e cobrem `select`, relay UDP, rotas HTTP e o caminho completo cliente → servidor → página. Os testes de Qt, WASAPI e rede do cliente continuam restritos ao Windows.

O `vibez-server.ini` é procurado ao lado do executável (`/proc/self/exe`); em containers o caminho é fixado com `--config /etc/vibez/vibez-server.ini`. O `SIGINT`/`SIGTERM` encerra o servidor de forma graciosa, então `docker stop` e `Ctrl+C` fecham as conexões sem matar o processo abruptamente.

## Docker

O `Dockerfile` usa Alpine e monta a imagem em dois estágios: build/teste com `opus-dev`, runtime com apenas `opus` e `libstdc++`. O cliente não entra na imagem.

```bash
# Sobe o servidor em segundo plano (TCP/UDP 28765 e HTTP 8080)
docker compose up -d --build

# Acompanha o log e derruba de forma graciosa
docker logs -f vibez-server
docker compose down
```

O `docker-compose.yml` publica `28765/tcp` (controle, voz e vídeo), `28765/udp` (relay de mídia) e `8080/tcp` (visualizador no navegador), monta `docker/vibez-server.ini` como somente leitura e usa `restart: unless-stopped`. Para trocar as portas sem editar o arquivo:

```bash
VOICE_PORT=29000 WEB_PORT=29001 docker compose up -d --build
```

Variáveis aceitas pelo entrypoint: `VOICE_PORT`, `WEB_PORT`, `WEB_BIND`, `NO_WEB=1` e `VIBEZ_CONFIG` (caminho alternativo do `.ini`). Sem variáveis, usa o arquivo montado. Para passar argumentos próprios ao servidor:

```bash
docker run --rm vibez-server:latest /usr/local/bin/VibeZServer --help
```

Para rodar a suíte de testes dentro da imagem de build:

```bash
docker build --target test -t vibez-server:test .
```

Em servidor Linux, libere **a mesma porta TCP e UDP** da voz e a porta TCP do site no firewall (por exemplo, `ufw allow 28765/tcp`, `ufw allow 28765/udp` e `ufw allow 8080/tcp`). A página não tem autenticação; para expor só a voz, suba com `NO_WEB=1` ou restrinja o `8080` a uma rede confiável.

## Instaladores (Windows)

São dois instaladores independentes, gerados com o Inno Setup 6 (instale uma vez com `winget install JRSoftware.InnoSetup`):

```powershell
powershell -ExecutionPolicy Bypass -File installer\build-installer.ps1 -Product Client
powershell -ExecutionPolicy Bypass -File installer\build-installer.ps1 -Product Server
powershell -ExecutionPolicy Bypass -File installer\build-installer.ps1 -Product All -TestInstall
```

Cada execução compila o alvo em Release, monta um *staging* limpo (`out/deploy/client` ou `out/deploy/server`) — o diretório de build é compartilhado com o Debug, então só DLLs de Release entram —, audita o pacote e chama o Inno Setup. A auditoria recusa DLLs de Debug (detectadas pelas importações `*140d`/`ucrtbased`, não pelo nome), binários do outro produto, `vc_redist` e qualquer dependência não resolvida dentro da pasta (via `dumpbin`). Saída em `out/installer/`:

| Produto | Instalador | Conteúdo |
|---|---|---|
| Cliente | `VibeZ-Setup-<versão>.exe` | `VibeZ.exe`, `VibeZUpdater.exe`, Qt 6 + plugins, `opus.dll`, runtime C++ app-local |
| Servidor | `VibeZServer-Setup-<versão>.exe` | `VibeZServer.exe`, `opus.dll`, runtime C++ app-local, `vibez-server.ini` |

Os dois são **por usuário, sem UAC**: instalam em `%LOCALAPPDATA%\Programs\VibeZ` e `%LOCALAPPDATA%\Programs\VibeZ Server`, criam atalhos no Menu Iniciar (e opcionalmente na área de trabalho), usam ícone próprio e oferecem português do Brasil e inglês. A versão sai de `version.txt` (formato `major.minor.patch`) e pode ser sobreposta com `-AppVersion`; `-TestInstall` faz instalação silenciosa em pasta temporária, checagem dos arquivos, inicialização real do executável e desinstalação.

Além de `out/installer/`, cada build copia o resultado para `dist/` — a pasta versionada de onde saem os links de download acima — e apaga a versão anterior do mesmo produto. Use `-NoDist` para gerar só em `out/installer/`. Ao publicar uma versão nova, atualize a tabela de download no topo do README.

O instalador do servidor tem uma página extra para escolher **a porta do app** (voz, vídeo e controle — TCP e UDP) e **a porta do site** (visualizador no navegador). Os valores vão para `vibez-server.ini` na pasta de instalação e podem ser passados também em instalações silenciosas:

```powershell
.\VibeZServer-Setup-0.3.0.exe /VERYSILENT /VOICEPORT=29000 /WEBPORT=29001
```

O ícone é gerado por `installer\make-icon.ps1` (variantes `app` e `server`) e usado tanto pelos instaladores quanto pelos recursos embutidos em `VibeZ.exe` e `VibeZServer.exe`.

## Atualizações automáticas (cliente)

O cliente instalado consulta `https://github.com/Miguel00Roza/VibeZ/releases/latest/download/update-manifest.json` — sem a API do GitHub, portanto sem limite de requisições. O botão **Verificar atualizações** fica no rodapé da tela de conexão e na seção **Atualizações** das configurações; a verificação automática do início é opcional, roda no máximo uma vez a cada 24 h e nunca aparece quando o cliente está rodando direto da pasta de build.

O manifesto (JSON) descreve a versão, as notas e o instalador (nome, tamanho e SHA-256). Ele é baixado junto com `update-manifest.json.sig` e só é aceito se a assinatura **ECDSA P-256** conferir com a chave pública compilada em `client/update/UpdatePublicKey.hpp`. Depois disso o instalador é baixado para `%LOCALAPPDATA%\VibeZ\updates\<versão>`, tem o tamanho e o SHA-256 conferidos, e só então o `VibeZUpdater.exe` é iniciado. Esse helper mínimo (Win32, sem Qt) espera o VibeZ fechar, roda o instalador com `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-` preservando as preferências do usuário, e reabre o `VibeZ.exe`.

Para publicar uma versão:

```powershell
# 1. Atualize version.txt (ex.: 0.6.0) e compile/teste normalmente.
# 2. Gere o instalador, o manifesto e a assinatura.
powershell -ExecutionPolicy Bypass -File installer\publish-release.ps1 -Notes "Correções de áudio."

# 3. Publique no GitHub (gh autenticado) — a release precisa ser a "Latest".
powershell -ExecutionPolicy Bypass -File installer\publish-release.ps1 -Notes "Correções de áudio." -Publish
```

A chave privada fica **fora do repositório**, em `%USERPROFILE%\.vibez\update-signing.pem` (ou no caminho de `VIBEZ_UPDATE_SIGNING_KEY`). Faça backup offline: sem ela não é possível assinar atualizações para os clientes já instalados. Para rotacionar, rode `installer\new-signing-key.ps1 -Force -UpdateHeader`, gere e publique um instalador novo, e lembre que clientes antigos só aceitarão a nova chave depois de instalarem essa versão.

## Interface do cliente

A janela principal segue o layout do Discord no tema escuro, com quatro áreas fixas:

| Área | Conteúdo |
|---|---|
| **Trilho do servidor** (72 px) | botão do servidor, contador de participantes e botão **+** para criar canais |
| **Barra lateral** (248 px) | nome do servidor, lista de canais de voz (clique para entrar), painel de voz com nível do microfone e botão de compartilhar, e painel do usuário com microfone, configurações e desconectar |
| **Chat / Registro** | abas segmentadas; o chat tem histórico local, menções e indicador de digitando, e o registro guarda eventos técnicos |
| **Participantes** (240 px) | avatar com iniciais, anel verde enquanto a pessoa fala, ícones de mudo/compartilhando e contagem |

Não existe um painel fixo de tela: quem está transmitindo ganha um selo **AO VIVO** na lista de participantes e uma faixa **Assistir** acima do chat. Um clique no participante que compartilha (ou na faixa) abre o visualizador em uma janela separada, com ajuste **Ajustar/Preencher/1:1**, tela cheia, picture-in-picture, volume do som da tela e atalhos `F`, `M`, `P`, `R` e `Esc`. A janela pede um keyframe ao abrir e fecha sozinha quando a transmissão termina.

Os controles por participante ficam no **menu de contexto** (clique com o botão direito em um nome): assistir à transmissão, volume de voz (0–100%), volume do som da tela (0–150%, habilitado quando a pessoa compartilha), **Silenciar para mim** e **Pedir keyframe**. O estado da conexão aparece como uma pílula colorida no cabeçalho ("Conectado", "Reconectando"…), e os detalhes (ID da sessão, dispositivos, pacotes recebidos) ficam no tooltip dela. Todos os ícones e avatares são desenhados com `QPainter` em `client/ui/Icons.cpp`: nenhum arquivo de imagem é instalado.

O chat guarda o que foi dito em cada canal. As mensagens são gravadas em `%APPDATA%\VibeZ\history\` (um arquivo JSON Lines por servidor + canal), o que permite fechar e reabrir o VibeZ sem perder a conversa; ao entrar em um canal, as últimas 200 mensagens aparecem na hora. Cada arquivo tem teto de 1 MiB e 400 linhas — ao passar disso, as mais antigas são descartadas. Mensagens consecutivas da mesma pessoa em até 5 minutos ficam agrupadas, `@apelido` pinta a mensagem com o azul de menção e, com a janela fora de foco, a aba **Chat** ganha um contador de não lidas (ele zera ao voltar para a aba). **Enter** envia, **Shift+Enter** quebra a linha e o botão direito no histórico oferece **Limpar conversa deste canal**.

Fechar a janela no **X** durante uma chamada não encerra a sessão: o cliente vai para a bandeja do Windows e continua transmitindo (dá para desligar isso em **Fechar para a bandeja** no menu do ícone). O ícone da bandeja reflete o estado do microfone, abre a janela com um clique simples e tem um menu com **Abrir o VibeZ**, **Microfone**, **Ensurdecer**, **Fechar para a bandeja** e **Sair do VibeZ** — sendo "Sair" a única ação que encerra o processo. Fora de uma chamada, o X fecha normalmente. Notificações nativas avisam sobre entradas, saídas, início de compartilhamento e queda de conexão, mas só quando a janela não está em primeiro plano.

No painel do usuário, o microfone e o fone ficam lado a lado: **microfone** é o mudo definitivo que o servidor enxerga, e **ensurdecer** corta todo o áudio que chega (voz e som da tela) e muta o microfone junto. Os mesmos comandos existem em atalhos globais — `Ctrl+Shift+M` e `Ctrl+Shift+D` — que funcionam com a janela escondida.

## Configurações do cliente

Abra pelo ícone de engrenagem no painel do usuário (na sala), pelo botão **Configurações de áudio** na tela de conexão, ou com `Ctrl+,`. O diálogo tem cinco seções:

| Aba | O que ajusta |
|---|---|
| **Aparência** | temas Escuro VibeZ, OLED, Aubergine e Claro; cor de destaque; escala da interface (90–120%); prévia imediata e restauração do padrão |
| **Áudio** | microfone e alto-falante (com “padrão do Windows” automático), teste de microfone com medidor de nível, tom de teste na saída, ganho do microfone (0–200%), volume de quem fala (0–100%), “compartilhar o som do computador” e o tratamento de voz: cancelamento de eco, supressão de ruído (com intensidade), ganho automático e portão por detecção de voz |
| **Identidade** | apelido (1–32 bytes), servidor e porta padrão usados na tela de conexão |
| **Vídeo** | FPS (1–30), qualidade do JPEG (10–95%), largura máxima e bitrate do compartilhamento, aceleração de hardware na captura (Windows Graphics Capture × GDI) e push-to-talk |
| **Atualizações** | versão instalada, “verificar ao iniciar” e **Verificar agora**; quando há uma versão nova, oferece **Baixar e instalar** |

- **Teste de microfone**: abre o dispositivo escolhido por até 12 segundos e mostra o nível no medidor. Se o dispositivo não abrir, o diálogo explica o erro em vez de falhar em silêncio.
- **Teste de alto-falante**: toca um tom curto de 440 Hz na saída escolhida.
- **Push-to-talk**: com a opção ligada, o microfone só transmite enquanto a tecla é mantida (padrão `Ctrl+Space`). O botão do microfone continua sendo um mudo definitivo: com ele desligado, o atalho não transmite. O atalho é global (`RegisterHotKey`); se outro programa já o usa, o VibeZ avisa no registro e desliga a opção.
- **Tratamento de voz**: a cadeia roda antes do Opus e pode ser ligada ou desligada em tempo real — filtro passa-alta, cancelamento de eco (usa o áudio que está saindo dos alto-falantes como referência), supressão de ruído, ganho automático e portão por detecção de voz. A intensidade da supressão de ruído vai de −6 dB (suave) a −60 dB (agressiva); o padrão é −25 dB.
- **Aceleração de hardware na captura**: ligada por padrão, lê os quadros pelo Windows Graphics Capture direto da GPU. Desligue para forçar GDI ao compartilhar um monitor; como o GDI não captura uma janela isolada, compartilhar uma janela específica sempre usa Windows Graphics Capture.
- Aplicar um novo dispositivo em uma chamada em andamento recria só as streams WASAPI, sem derrubar a sessão. O painel de voz mostra sempre `Mic: … • Saída: …` e o tooltip da pílula de estado repete o resumo.
- Alterar o **apelido** exige reconectar: use **Salvar e reconectar** na aba Identidade.

As preferências ficam em `%APPDATA%\VibeZ\VibeZ.ini` (formato INI, editável à mão):

```ini
[audio]
captureDeviceId=      ; vazio = padrão do Windows
playbackDeviceId=
microphoneGain=1.0    ; 0.0 a 2.0
masterVolume=100      ; 0 a 100
shareSystemAudio=true
echoCancellation=true  ; remove o eco dos alto-falantes
noiseSuppression=true  ; reduz ruído de fundo
noiseSuppressionLevel=-25 ; -60 (forte) a -6 (suave)
automaticGain=true     ; mantém o volume da voz constante
voiceActivity=true     ; portão que silencia os intervalos
[identity]
nickname=Convidado
host=127.0.0.1
port=28765
[video]
fps=10
jpegQuality=55
maxWidth=960
bitrateMbps=8
captureGpu=true        ; false força a captura GDI (monitor)
[pushToTalk]
enabled=false
shortcut=Ctrl+Space
[stage]
mode=fit              ; fit, fill ou actual
[tray]
closeToTray=true      ; fechar na chamada esconde a janela
[update]
checkOnStartup=true   ; consulta o GitHub no maximo uma vez por dia
lastCheckUtc=0        ; preenchido pelo cliente
[userAudio]
profiles=...          ; volumes/mudo por apelido, em base64 de um JSON
```

Valores fora da faixa são corrigidos ao carregar (ganho limitado a 2.0, volumes e FPS nos limites), e um apelido maior que o protocolo permite volta para `Convidado`. Os argumentos `--host`, `--port` e `--nickname` continuam funcionando e só sobrescrevem o arquivo quando são passados explicitamente.

O cliente lembra o que você ajustou, sem precisar reconfigurar a cada chamada:

- **Modo do palco**: Ajustar, Preencher ou 1:1 continua valendo nas próximas transmissões. O zoom (roda do mouse) é por transmissão e volta a 100% quando ela termina.
- **Áudio por participante**: volume de voz, volume da tela e "Silenciar para mim" são guardados por *apelido*, não por id de sessão (o servidor distribui ids novos a cada conexão). Quem entra com o mesmo apelido volta com os mesmos ajustes.
- **Bandeja**: o menu do ícone tem **Fechar para a bandeja**; desmarcado, o X encerra o cliente mesmo durante uma chamada. A escolha é salva na hora.
- **Chat**: o histórico fica em `%APPDATA%\VibeZ\history\`, separado do `VibeZ.ini`. Apagar um arquivo remove só a conversa daquele canal; o menu de contexto do chat faz o mesmo pela interface.
- **Atualizações**: **verificar ao iniciar** pode ser desligado na seção Atualizações; o botão manual continua funcionando. `lastCheckUtc` é só o carimbo da última consulta bem-sucedida (para o limite de 24 h).

O arquivo é reescrito inteiro a cada gravação, então apelidos esquecidos não se acumulam. Como ele é recriado a partir das configurações conhecidas, edições manuais de chaves que o cliente não usa desaparecem na próxima gravação. O histórico de chat é local e nunca é enviado ao servidor: cada participante guarda apenas o que viu.

## Portas do servidor

O servidor lê `vibez-server.ini`, procurado ao lado do executável:

```ini
[server]
voice_port=28765
web_port=8080
web_bind=0.0.0.0
web_enabled=1
```

A precedência é **linha de comando > arquivo > padrões**. Sem o arquivo, valem `28765` (voz/tela) e `8080` (site). Para trocar depois de instalado, edite o arquivo e reinicie — ou rode o instalador de novo, que reaproveita as portas atuais.

```powershell
.\VibeZServer.exe --voice-port 29000 --web-port 29001
.\VibeZServer.exe --config D:\vibez\servidor.ini
.\VibeZServer.exe --print-config      # mostra as portas efetivas e sai
```

O `[porta]` posicional continua valendo para a porta do app, e `--web-port 0` (ou `web_enabled=0`) desliga o site. Portas fora de 1–65535, chaves desconhecidas ou linhas malformadas nunca impedem o servidor de subir: o valor inválido é ignorado com aviso e o padrão é mantido.

## Execução local

Inicie o servidor em um terminal:

```powershell
.\VibeZServer.exe 28765
```

Abra dois clientes gráficos (um por participante) e informe servidor, porta e apelido:

```powershell
.\VibeZ.exe
```

Para automatizar a conexão:

```powershell
.\VibeZ.exe --host 127.0.0.1 --port 28765 --nickname Alice
```

Na janela, crie um canal (por exemplo, `Amigos`) e clique em **Entrar no canal** nos dois clientes. O áudio flui automaticamente; use **Microfone ativo/mudo**, os botões **Silenciar**, o controle **Volume** (voz) e o controle **Tela** (som do computador compartilhado) de cada participante. **Compartilhar tela** abre as opções de FPS, qualidade, resolução (640 px, 960 px, 1280 px, 1920 px ou a resolução nativa do monitor), bitrate (4, 8, 12 ou 20 Mbps, padrão 8 Mbps) e som do computador; **Pedir keyframe** força um quadro completo ao participante selecionado e **Reiniciar áudio** recria as streams WASAPI sem derrubar a sessão.

Quem assiste controla a apresentação na barra do palco, logo abaixo da transmissão: **Ajustar** mostra a tela inteira dentro da janela, **Preencher** ocupa a janela cortando as bordas, **1:1** usa o tamanho real sem escala, e a roda do mouse dá zoom (0,5× a 4×) sem perder nitidez — o quadro é guardado na resolução original e escalado na hora de desenhar, não a cada frame recebido. O botão de **janela flutuante** abre um PiP sempre no topo, de 480×270, que pode ser arrastado e voltar com duplo clique; o botão de **tela cheia** (ou **F11**) abre a transmissão sem molduras, fecha com **Esc** ou **F11** e mantém o modo de exibição escolhido.

## Visualizador no navegador

Ao iniciar, o servidor sobe também uma página que mostra a tela compartilhada para qualquer navegador na rede. Ele imprime os endereços prontos:

```text
Web viewer for the shared screen:
  http://192.168.15.11:8080
Open it on a PC or phone; allow TCP 8080 through the firewall.
```

Abra o endereço no PC ou no celular (o telefone precisa estar na mesma rede ou ter acesso à porta). A página funciona sem instalar aplicativo e se adapta a telas pequenas. A tela compartilhada ocupa toda a área disponível mantendo a proporção (sem ficar reduzida no canto em monitores grandes) e o rodapé mostra apenas nome, canal e resolução. Enquanto ninguém compartilha, ela mostra o aviso de espera; quando alguém compartilha, a tela aparece automaticamente. Com mais de uma pessoa compartilhando, use o seletor no topo: **Automático (mais recente)** segue quem começou a compartilhar por último, e escolher um nome fixa aquele participante.

O botão **Picture-in-picture** abre a tela em uma janela flutuante sobre os outros programas. Em navegadores Chromium ele usa a API de Document Picture-in-Picture (a própria transmissão é movida para a janela); nos demais, a página cai automaticamente para uma alternativa via canvas + vídeo. O som continua no botão **Ativar som**, com o volume independente.

O som do computador de quem compartilha também chega ao navegador. Como os navegadores só liberam áudio depois de um gesto do usuário, clique em **Ativar som** (o botão passa a **Som ligado**); o volume tem um controle próprio, independente da voz e dos outros participantes, e a preferência fica salva no navegador. O servidor decodifica o Opus uma única vez e entrega PCM16 a 48 kHz para todos os ouvintes, então o custo de CPU não cresce com o número de espectadores. O botão volta a **Ativar som** quando o compartilhamento termina e o áudio reconecta sozinho ao trocar de participante ou ao retornar para a aba.

Opções do servidor:

```powershell
.\VibeZServer.exe 28765                       # voz na 28765, página na 8080
.\VibeZServer.exe 28765 --web-port 9000       # muda a porta da página
.\VibeZServer.exe 28765 --web-bind 127.0.0.1  # só aceita conexões da própria máquina
.\VibeZServer.exe 28765 --no-web              # desliga a página
```

A página usa o mesmo relay de vídeo e de som do servidor: não há configuração adicional no cliente e o compartilhamento continua funcionando na GUI normalmente. Para acesso de outra rede, libere a porta TCP da página (padrão 8080) além da porta TCP/UDP da voz. A página não tem senha e mostra a tela para quem alcançar a porta; use `--web-bind` ou uma rede confiável quando isso importar.

Rotas expostas:

- `/`: página do visualizador.
- `/api/streams`: JSON com quem está compartilhando, nome, canal, resolução, FPS, se há som disponível, espectadores e ouvintes.
- `/stream.mjpeg`: transmissão contínua de vídeo (`multipart/x-mixed-replace`).
- `/snapshot.jpg`: quadro atual em JPEG, usado como alternativa quando o navegador recusa MJPEG e também para baixar a imagem.
- `/audio.pcm`: som do computador em PCM16, 48 kHz, mono (`audio/L16`), com `?session=<id>` (use `0` para seguir o compartilhamento mais recente).

O cliente de console continua disponível:

```powershell
.\VibeZConsole.exe 127.0.0.1 28765 Alice
```

Comandos do cliente de console:

- `/create <nome>`: cria um canal.
- `/join <id>`: entra em um canal.
- `/leave`: volta para o `Lobby`.
- `/mute <0|1>`: muta/desmuta o microfone local (o servidor também descarta áudio de usuários mutados).
- `/share <0|1> <largura> <altura>`: anuncia/remove o estado de compartilhamento de tela.
- `/keyframe <id>`: solicita um keyframe ao participante que está compartilhando.
- `/level`: mostra nível local, pacotes de voz recebidos e nível por usuário.
- `/quit`: encerra o cliente.

## Testes

`ctest` cobre:

- `vibez_protocol_tests`: framing, validação, limites, keepalive, flags de áudio/vídeo, negociação v5 e decodificação legada v4.
- `vibez_quality_stats_tests`: perda/jitter/bitrate por receptor e o controlador AIMD de bitrate.
- `vibez_audio_tests`: Opus, resampler, framer, jitter buffer, filas, mixer (canais de voz e tela independentes) e o tratamento de voz (cadeia completa sem falhas e portão de ruído silenciando o intervalo).
- `vibez_audio_device_tests`: captura e reprodução WASAPI reais (requer dispositivos ativos).
- `vibez_server_integration_tests`: canais, presença e relay UDP.
- `vibez_server_config_tests`: leitura do `vibez-server.ini`, chaves globais/desconhecidas, portas inválidas (0, 70000, texto), `web_port=0`, valores parciais e round-trip de gravação.
- `vibez_settings_tests`: `VibeZ.ini` (padrões sem arquivo, round-trip, valores inválidos corrigidos, modo do palco válido, perfis de áudio por apelido — inclusive com `/` no nome — e remoção de perfis esquecidos).
- `vibez_settings_dialog_tests`: o diálogo real em modo `offscreen` — seções laterais Aparência/Áudio/Identidade/Vídeo/Atualizações, ganho/volume, aceitar/cancelar, dispositivo de microfone ausente (erro no teste, sem trocar para o padrão) e push-to-talk.
- `vibez_reconnect_policy_tests`: curva de backoff (dobra, satura no teto, jitter dentro da faixa), configuração degenerada, `Reset()` e orçamento de tentativas.
- `vibez_chat_tests`: histórico local — round-trip JSONL, limite das mensagens mais novas, isolamento por servidor/canal, linhas corrompidas ignoradas, nomes de arquivo seguros, limpeza por canal, teto de 400 linhas/1 MiB, menção sem diferenciar maiúsculas e HTML com escape/agrupamento.
- `vibez_chat_input_tests`: o compositor — Enter envia sem inserir linha, Shift+Enter quebra a linha e a altura para de crescer em três linhas.
- `vibez_member_list_tests`: lista de participantes — linhas, seleção preservada entre atualizações, marcação de “você” e níveis de fala.
- `vibez_screen_stage_tests`: palco — placeholder até o primeiro quadro, modos Ajustar/Preencher/1:1, limites de zoom (0,5×–4×), pintura centralizada em cada modo, ciclo de vida das janelas de tela cheia/PiP e duplo clique só com transmissão ativa.
- `vibez_video_codec_tests`: H.264 — codificação e decodificação reais por Media Foundation (caminho de hardware NVENC assíncrono e fallback de software), segundo stream em 640×360 e gravação MP4 curta pelo Sink Writer.
- `vibez_network_tests`: reconexão, presença, erros, keyframe, relay de voz, som de tela, fragmentos de vídeo, chat, indicador de digitando, negociação v5, eco UDP, ping do servidor e túnel TCP de mídia.
- `vibez_voice_network_tests`: encode Opus → UDP → decode → mixagem, fluxos de voz/tela e isolamento por canal.
- `vibez_web_tests`: remontagem de frames no servidor, seleção/auto-follow de quem compartilha, rotas HTTP, streaming MJPEG ao vivo, limite de espectadores, hub de som (decode Opus, PLC em perdas, filtro de voz, início/fim de compartilhamento), rota `/audio.pcm` e caminho completo cliente → servidor → página para vídeo e som.

No Linux/Alpine, `ctest` roda `vibez_protocol_tests`, `vibez_server_config_tests`, `vibez_server_integration_tests` e `vibez_web_tests`; os demais alvos são exclusivos do Windows.

O teste manual com dois clientes na mesma máquina confirmou conexão, presença, entrada no mesmo canal e tráfego de voz bidirecional (contador de pacotes recebidos e níveis por usuário não nulos). Um teste de fumaça com duas instâncias da GUI Qt (`QT_QPA_PLATFORM=offscreen --auto-connect --quit-after`) confirma conexão e presença dos dois participantes. Os fluxos da 0.3 também foram exercitados na GUI real por UI Automation: o indicador “Beta está digitando…” aparece e expira sozinho, a mensagem enviada por outro cliente chega com a menção destacada, a aba Chat mostra o contador de não lidas e o histórico completo volta depois de fechar e reabrir o cliente. A reconexão foi simulada derrubando o TCP no meio da chamada: a faixa de tentativa aparece, o cliente volta sozinho e reentra no canal. O mesmo teste foi repetido com a tela sendo compartilhada: depois da queda, o próprio cliente republica o compartilhamento (\"Compartilhamento retomado após reconectar\"), o servidor volta a receber quadros a ~10 fps e o outro participante continua assistindo ao vivo, sem precisar clicar em nada. O caminho degradado também foi verificado na GUI real: com um `captureDeviceId` inexistente no `VibeZ.ini`, o cliente conecta, mostra “Ouvindo, mas o microfone falhou: Open capture device failed (HRESULT 0x80070490)”, continua recebendo áudio e exibe `Mic: … • Saída: …` no tooltip da pílula de estado; o diálogo de configurações abre com o dispositivo ausente marcado como indisponível. O teste auditivo (falar e ouvir de verdade) ainda depende de execução interativa em duas máquinas.

## Limitações conhecidas e próximas fases

- O H.264 usa o encoder de hardware quando a GPU e o Media Foundation oferecem um (NVENC, AMF ou QuickSync) e cai para o codificador de software do Windows quando não há; nesse caso o consumo de CPU sobe. O visualizador web continua recebendo JPEG, então gasta mais banda que o cliente moderno, e não há AV1/VVC. No navegador, cada espectador consome o bitrate de vídeo escolhido no cliente (8 Mbps por padrão) mais cerca de 0,77 Mbps de som quando o áudio está ligado, sem autenticação e sem criptografia.
- O push-to-talk depende de um atalho global do Windows; softwares que já usam a mesma combinação impedem o registro (o cliente avisa e desliga a opção).
- O fallback de formato do WASAPI (resampler manual) existe, mas a negociação de formato alternativa ainda não está implementada.
- O renderizador D3D11 existente em `client/render` não está integrado; quem recebe a tela usa o visualizador em Qt (`ScreenViewer`/`ScreenStage`), que guarda o quadro original e escala na pintura.
- O histórico de chat é local e não é criptografado: fica em texto JSONL dentro do perfil do Windows, como o `VibeZ.ini`. Não há histórico no servidor nem sincronização entre máquinas.
- A captura de tela usa Windows Graphics Capture (monitor, janela ou região) ou GDI (somente monitor, quando a aceleração de hardware é desligada). O H.264 passa pelo Media Foundation e a gravação local gera MP4 vídeo-only pelo Sink Writer; ainda não há gravação do áudio junto ao vídeo.
- Autenticação não existe por decisão de projeto (acesso por apelido, sem conta); TLS/DTLS e endurecimento completo do servidor (limites, filas e rate limiting) ainda não estão implementados.
