# KAOMBO 808

Efeito VST3 para 808 (Nizzorhouxxy Beatz): limpa, nivela, dá harmónicos e mostra com um
semáforo se o sub, o punch e o tone estão no lugar.

## Instalar (Windows)

1. Separador **Actions** > último build verde > descarregar **KAOMBO808-Windows-VST3**.
2. Extrair e copiar a pasta `KAOMBO 808.vst3` para `C:\Program Files\Common Files\VST3\`.
3. Na DAW, fazer novo scan de plugins. Pôr o KAOMBO 808 na pista do 808.

## Cadeia

Low Cut 24 dB/oct → Sub (45 Hz) + nivelador → Punch (95 Hz) → corte dinâmico de lama
(~212 Hz) → 4x oversampling [harmónicos em paralelo, 100 Hz–1,5 kHz → High Cut → soft clip] → Output.

## Semáforo

Amarelo = abaixo do alvo, verde = no ponto, vermelho = acima. RMS em dBFS, janela de 75 ms.

- Os níveis são absolutos: dependem do ganho da pista. Usa **Ajuste Alvo** para deslocar os três.
- **Match Referência** (WAV, AIFF, FLAC): analisa os 5 s com mais sub. Numa música já
  masterizada os alvos saem altos; baixa o **Ajuste Alvo**.
- O preset Trap Moderno segue a especificação; Drill e Boing são pontos de partida.

## Compilar e testar

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKAOMBO_TESTS=ON
    cmake --build build --config Release
