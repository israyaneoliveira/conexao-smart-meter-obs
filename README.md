# Conexão Smart Meter — OBS Studio (Windows x64)

Plugin nativo para exibir, em fundo totalmente transparente, as leituras do multímetro JTX A9 no OBS Studio.

## Versão 1.0.8
- Detecta mudanças de escala pelo prefixo recebido do JTX A9, sem exigir recriar a fonte.
- No pacote de diodo, reconhece estados textuais `OPEN`, `OL`, `O.L.` e `OVERLOAD`, limpando a leitura anterior. Estados codificados numericamente dependem da identificação do código enviado pelo firmware.
- Mantém renderização transparente com halo neon; usa Bahnschrift SemiBold com halo neon.

## Versão 1.0.6
- Porta serial padrão: `COM23`, 115200 baud.
- Escala automática ou seleção manual: tensão, diodo, tensão + corrente e potência.
- `OPEN` em neon verde enquanto não há leitura válida; leituras em neon vermelho quando há dados.
- Símbolo esquemático do diodo desenhado; sem painel ou fundo.
- Potência exibe também capacidade/energia/tempo quando os seis campos do pacote `db` estão presentes.
- Renderização com `OBS_SOURCE_CUSTOM_DRAW` e efeito base explícito, sem chamar `obs_source_draw()` dentro do callback.

## Compilar e instalar
O GitHub Actions compila para Windows x64 e publica o instalador `ConexaoSmartMeter-Setup.exe` e os arquivos da DLL. O instalador solicita fechar o OBS, remove somente cópias antigas deste plugin em caminhos conhecidos e instala em `%ProgramData%\obs-studio\plugins`.

## Observações
- Feche o VirtualMultimeter ou qualquer outro programa que esteja usando a COM23 antes de abrir a fonte no OBS; a porta serial é exclusiva.
- Este pacote contém o código-fonte e o fluxo de compilação. A versão do instalador é lida do `buildspec.json` para evitar divergência entre DLL e EXE. O workflow valida o caminho exato da DLL antes de empacotar. A compilação precisa concluir com sucesso no GitHub Actions antes de existir um instalador novo.
