# Conexão Smart Meter — correção de renderização

Projeto-fonte para OBS Studio 33.x / Windows x64 / JTX A9.

## O que foi corrigido
- Remove o uso manual de `gs_effect_loop()` da fonte.
- Usa `obs_source_draw()` para renderizar a textura pelo caminho recomendado para fontes de vídeo OBS sem desenho customizado.
- Mantém uma textura dinâmica `GS_DYNAMIC` e atualiza seus pixels com `gs_texture_set_image()`, em vez de destruir e recriar a textura em todos os quadros.
- Mantém fundo transparente e a comunicação serial existente.

## Compilação
O workflow em `.github/workflows/compilar.yml` compila no GitHub Actions para Windows x64 e publica o artefato `Conexao-Smart-Meter-Windows-x64`.

Este pacote contém código-fonte, não um instalador já compilado. A correção ainda precisa ser compilada e testada no OBS com o JTX A9 conectado.
