# Conexão Smart FW-BE02 para OBS

Projeto independente do Conexão Smart Meter A9. Não substitui nem altera os arquivos do A9.

## Compilação automática no GitHub

1. Crie um repositório separado, por exemplo `ConexaoSmart-FWBE02`.
2. Envie todo o conteúdo deste ZIP para a branch `main` (incluindo a pasta `.github`).
3. Abra a aba **Actions** e selecione **Compilar Conexao Smart FW-BE02**.
4. Aguarde o workflow terminar com status verde.
5. Abra a execução concluída e baixe os artefatos:
   - `ConexaoSmart-FWBE02-Windows-x64-DLL`
   - `ConexaoSmart-FWBE02-Instalador-EXE`

O workflow usa a mesma estrutura oficial de compilação OBS adotada no projeto A9: checkout do `obs-plugintemplate`, CMake preset `windows-x64`, build Release e instalação em `release`. Depois gera o instalador com Inno Setup.

## Instalação

Feche o OBS antes de executar `ConexaoSmart-FWBE02-Setup.exe`. Execute como administrador. O instalador copia somente os arquivos do plugin FW-BE02 para a pasta do OBS. O identificador e os nomes de arquivos são exclusivos; o plugin A9 permanece instalado.

No OBS, adicione uma fonte do tipo **Conexão Smart - Estação FW-BE02 (teste)**. Configure a porta serial (padrão COM41) e 115200 baud.

## Limitação de protocolo

A leitura dos bytes 8–9 como temperatura ainda é provisória. O build/instalador não valida o protocolo da estação. Confirme a leitura real na FW-BE02 antes de usar como medição confiável.


Atualização visual: fonte Arial em negrito e itálico, inspirada na referência enviada. A temperatura permanece visível continuamente, sem tela de standby.


## Leitura das duas pontas (captura Tera Term)
A captura binária `novoduaspontas` contém quadros de 22 bytes iniciados por `D1 01`.
A análise dos quadros mostrou a temperatura do ferro 1 nos bytes 8-9 e a do ferro 2
nos bytes 13-14, ambas little-endian. O overlay agora apresenta as duas leituras em
linhas separadas, sem standby, usando fonte Arial em negrito e itálico.


## Overlay de uma única linha e seleção da ponta em aquecimento

O overlay exibe apenas `F. SOLDA:` e uma leitura. A seleção da ponta é estimada pela variação das temperaturas em uma janela de 1,2 s: quando somente uma sobe pelo menos 2 °C, ela é selecionada; quando as duas sobem, é priorizada a mais quente; em empate, mantém a última seleção. A faixa de exibição numérica é 371–389 °C; fora dela, mostra `-----`.

**Limitação de diagnóstico:** o protocolo capturado fornece as duas temperaturas, mas não foi confirmado um bit explícito de estado de aquecimento/uso. Portanto, a seleção é uma heurística baseada na subida da temperatura. Se ambas estiverem estabilizadas em 380 °C, não há informação suficiente apenas pelos valores de temperatura para distinguir qual ponta está sendo usada; nesse caso o plugin mantém a última ponta identificada. É necessário validar esse comportamento na estação real.
