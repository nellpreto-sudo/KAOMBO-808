# KAOMBO 808

Efeito VST3 para 808 (Nizzorhouxxy Beatz): limpa, nivela, dá harmónicos e mostra com um
semáforo se o sub, o punch e o tone estão no lugar.

## Instalar (Windows)

1. Separador **Actions** > último build verde > descarregar **KAOMBO808-Windows-VST3**.
2. Extrair e copiar a pasta `KAOMBO 808.vst3` para `C:\Program Files\Common Files\VST3\`.
3. Na DAW, fazer novo scan de plugins. Pôr o KAOMBO 808 na pista do 808.

## Cadeia

HPF 24 dB/oct → Sub Boost estreito na fundamental → nivelador + ducking do kick (abaixo de 120 Hz)
→ Punch (100 Hz, ou 2x a nota com Key-Track) → Mud Cut dinâmico (~283 Hz) → 4x oversampling
[harmónicos em paralelo Tube / Tape / Fuzz → low-pass → soft clip] → Output Trim.

## Semáforo (4 zonas)

Os alvos são relativos, por isso não dependem do volume da pista:
SUB e PUNCH em dB abaixo do pico; BOXINESS e PRESENCE em dB abaixo da fundamental.

- **Perfis:** Modern Trap, Aggressive Trap, Clean Sub, Club. São pontos de partida.
- **Match Ref:** tira os alvos de um WAV/AIFF/FLAC (os 5 s com mais graves).
- **Auto-Match:** um clique e toca o 808. Ouve 4 s, parte de um ponto neutro, ajusta a cadeia
  toda (entrada, Sub, Punch, Mud, Harmonics, Presence, Drive, Clipper) e iguala o volume de saída.
- **Ajuste Alvo:** sobe ou desce as janelas verdes das 4 zonas. Faz o Auto-Match depois de o mexer.
- SUB e PUNCH acompanham a nota: em notas agudas a fronteira sobe (60 a 130 Hz).
- A fundamental acende com uma luz branca no gráfico.
- **Tom:** marca as notas da escala no espectro e avisa se o 808 está fora do tom.

## Sidechain do kick

Envia o kick para a entrada Sidechain do plugin (Studio One: botão Sidechain na janela do plugin;
FL Studio: rotear o canal do kick para o canal do 808 como sidechain e escolher a entrada no wrapper).

## Compilar e testar

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKAOMBO_TESTS=ON
    cmake --build build --config Release
