# Conexão Smart Meter — plugin nativo OBS (código-fonte inicial)

Alvo: OBS Studio 33.0.3, Windows x64, JTX A9.
Este pacote contém **código-fonte C++**, não uma DLL pronta. É necessário compilar
no Windows com Visual Studio 2022 (C++), CMake e o SDK/desenvolvimento do OBS.

## O que já está implementado neste protótipo
- Fonte de vídeo nativa registrada no OBS como “Conexão Smart Meter (JTX A9)”.
- Captura serial Windows via COM, 8N1, com baud configurável.
- Parser para os prefixos observados no código extraído do VirtualMultimeter:
  `qc` (V/I), `dv` (tensão), `zd` (diodo), `db` (potência).
- Renderização sem painel de fundo: apenas texto e escala.
- Modo automático ou seleção de escala na propriedade da fonte.

## Limitações importantes desta primeira base
- Ainda não é um binário `.dll`; precisa compilar.
- A comunicação não foi validada com um JTX A9 físico. A porta e o baud precisam
  ser confirmados no equipamento. O parser usa os formatos encontrados no código
  extraído, mas alguns símbolos e a escala AC/DC podem precisar ser refinados.
- O modo de seleção do aparelho (comandos `setC`, `setD`, `setV`, `setB`) não é
  enviado automaticamente nesta primeira base para evitar mudar o estado do
  instrumento sem confirmação do usuário.
- O render atual recria a textura durante o desenho; serve como base de protótipo,
  mas deve ser otimizado e testado no OBS antes de uso em transmissão.
- Não instala nem substitui o plugin Facility Tech existente.

## Compilação (Windows)
1. Instale Visual Studio 2022 com “Desktop development with C++”.
2. Instale CMake.
3. Instale/obtenha o pacote de desenvolvimento do OBS Studio 33.0.3 (libobs e
   arquivos CMake de configuração). Use arquitetura x64.
4. Abra “x64 Native Tools Command Prompt for VS 2022”.
5. Entre na pasta deste projeto e rode:

   `cmake -S . -B build -A x64 -DCMAKE_PREFIX_PATH="CAMINHO_DO_OBS_SDK"`

   `cmake --build build --config Release`

O resultado será `conexao-smart-meter.dll`. A instalação final precisa colocar
a DLL e os arquivos auxiliares na estrutura de plugin do OBS; o caminho exato
depende do pacote/SDK e deverá ser conferido após a compilação.

## Observação de transparência
O desenho não cria retângulo de fundo. O fundo é transparente; somente textos e
símbolos são desenhados. Os valores de demonstração nunca são simulados: sem
pacotes válidos o estado mostrado é OPEN.
