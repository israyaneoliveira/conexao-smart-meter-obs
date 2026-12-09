# Conexão Smart Meter — OBS Studio / JTX A9

Projeto de plugin nativo para Windows x64, com base no protocolo JTX A9 já estudado no código do VirtualMultimeter 4.7.2. O pacote Facility Tech Meter enviado pelo usuário foi usado como referência para a estrutura de instalação do OBS e para o fluxo de uso descrito no manual; sua DLL fechada não foi incorporada.

## Revisão 1.0.3 — correção do caminho de instalação

O instalador anterior copiava a DLL diretamente para a raiz da pasta do plugin. O OBS espera a DLL dentro de `bin/64bit`. Esta revisão corrige o destino no instalador EXE e no BAT, para que a DLL atualizada seja colocada no local padrão de descoberta de plugins.

## Alteração principal desta revisão

A fonte anterior tentava abrir `gs_effect_loop()` dentro do callback de renderização. Os logs enviados pelo usuário registraram repetidamente `gs_effect_loop: An effect is already active`. Como esta fonte usa `OBS_SOURCE_VIDEO` sem `OBS_SOURCE_CUSTOM_DRAW`, a API do OBS recomenda `obs_source_draw()` para desenhar a textura da fonte. A renderização foi alterada para atualizar uma textura dinâmica e entregá-la ao OBS por `obs_source_draw()`, sem abrir um segundo ciclo de efeito.

## Visual do visor (revisão 1.0.3)

- Fundo transparente: somente texto e símbolos, sem painel, borda ou caixa.
- Antes de receber uma medição válida: `OPEN` em verde neon.
- Após receber uma medição válida: caracteres em vermelho neon.
- Tensão: somente tensão e corrente quando o pacote `qc` traz ambos; tensão isolada no pacote `dv`.
- Diodo: somente o símbolo esquemático ▶| desenhado e a leitura em volts.
- Fonte: somente tensão, corrente e potência do pacote `db`.
- Tipografia Bahnschrift SemiBold com halo neon discreto.

## O que esta versão contém

- Fonte nativa `Conexão Smart Meter (JTX A9)`.
- Porta padrão COM23 e 115200 baud.
- Parser dos pacotes `qc`, `dv`, `zd` e `db`.
- Estado `OPEN` em verde quando ainda não há leitura válida; valores em vermelho após pacote reconhecido.
- Logs de diagnóstico para abertura da porta e falhas de leitura serial.
- Instalador Inno Setup direcionado à pasta de plugins do OBS em `%ProgramData%` e BAT de instalação manual.

## Instalação / compilação

O instalador EXE é gerado pelo workflow do GitHub Actions em Windows x64. O workflow usa o template oficial do OBS para configurar o ambiente, compilar o plugin e gerar `Output/ConexaoSmartMeter-Setup.exe`.

Para instalação manual, após compilar, execute `instalar-windows.bat` como administrador. Ele procura a DLL em `release\\conexao-smart-meter\\bin\\64bit\\` ou ao lado do BAT.

## Importante — validação pendente

Esta revisão inclui o novo desenho por modo e a regra de cores, além da alteração do caminho de renderização. Ainda **não foi compilada neste ambiente nem testada no computador do usuário com OBS 33.0.3 e JTX A9 na COM23**. A comunicação serial só poderá ser confirmada depois da instalação de um build gerado pelo workflow e da leitura do novo log do OBS. Não tratar o arquivo-fonte como instalador pronto.
