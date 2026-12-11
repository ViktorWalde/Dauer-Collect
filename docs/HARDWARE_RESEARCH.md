# Pesquisa de Hardware Embarcado Barato

Pesquisa inicial em 2026-07-07 para avaliar um conjunto realista de baixo custo para
o DauerCollect. Preco e disponibilidade mudam; antes de comprar, validar em
distribuidores locais.

## Recomendacao Inicial

Para o MVP em Linux embarcado:

```text
Raspberry Pi Zero 2 W
+ microSD industrial ou de boa qualidade
+ fonte 5 V confiavel
+ sensores digitais/analogicos via adaptadores simples
+ caixa vedada
+ MQTT por Wi-Fi quando houver rede
```

Motivo: o projeto e C++/Linux, precisa de fila duravel, logs, systemd, CTest e
ferramentas normais de desenvolvimento. Um microcontrolador puro como ESP32 ou Pico
2 W e excelente para no sensor remoto, mas muda o runtime e forca outra arquitetura
de firmware. Para este repositorio, o caminho mais direto e Linux barato primeiro.

## Opcoes Avaliadas

| Opcao | Papel sugerido | Pontos fortes | Riscos |
|-------|----------------|---------------|--------|
| Raspberry Pi Zero 2 W | coletor Linux principal | Linux real, Wi-Fi, GPIO, systemd, C++ nativo | consumo maior que MCU, precisa microSD e fonte boa |
| ESP32 DevKit | no sensor remoto ou coletor ultra barato | Wi-Fi/Bluetooth integrados, baixo consumo, ADC, amplo ecossistema | nao roda Linux; fila duravel e atualizacao ficam mais delicadas |
| Raspberry Pi Pico 2 W | no sensor remoto simples | baixo custo, Wi-Fi, bom para leitura de sensor | nao roda Linux; firmware separado |
| LoRa + MCU | campo sem Wi-Fi | longo alcance e baixo consumo | mais componentes, gateway, regulacao e teste de RF |

## Raspberry Pi Zero 2 W

A pagina oficial lista Raspberry Pi Zero 2 W como computador de US$15, com CPU Arm
Cortex-A53 quad-core 1 GHz, 512 MB SDRAM, Wi-Fi 2.4 GHz 802.11 b/g/n, Bluetooth 4.2
BLE, microSD e footprint de header GPIO de 40 pinos. A propria pagina informa
producao prevista pelo menos ate janeiro de 2030.

Fonte: <https://www.raspberrypi.com/products/raspberry-pi-zero-2-w/>

Uso recomendado no DauerCollect:

- daemon Linux principal;
- persistencia local em arquivo ou SQLite;
- publicacao MQTT;
- leitura direta de sensores simples ou bridge com microcontrolador remoto;
- desenvolvimento e CI proximos do ambiente final.

## ESP32

A Espressif posiciona o ESP32 como MCU com Wi-Fi e Bluetooth integrados, projeto
robusto para ambiente industrial, baixo consumo e alto nivel de integracao. A pagina
oficial tambem destaca operacao em faixa ampla de temperatura e uso como sistema
standalone ou como dispositivo auxiliar de um host.

Fonte: <https://www.espressif.com/en/products/socs/esp32>

Uso recomendado no DauerCollect:

- no sensor remoto de baixo consumo;
- leitura analogica/digital perto da planta;
- envio para um gateway Linux por Wi-Fi, ESP-NOW, serial ou outro enlace;
- nao como alvo principal deste repositorio enquanto a base for C++/Linux.

## Raspberry Pi Pico 2 W

Reportagens de lancamento registram Pico 2 W como microcontrolador de US$7 com Wi-Fi
2.4 GHz e Bluetooth 5.2, baseado no RP2350. E uma opcao barata para no sensor, mas
tambem nao roda Linux.

Fonte: <https://www.theverge.com/2024/11/25/24305455/raspberry-pi-pico-2-w-wi-fi-wireless-microcontroller>

Uso recomendado:

- alternativa ao ESP32 quando o ecossistema Raspberry Pi for preferivel;
- prototipos de sensor simples;
- firmware separado comunicando com o coletor Linux.

## Sensores de Baixo Custo

Conjunto inicial viavel:

- umidade do solo capacitiva, evitando modelos resistivos expostos a corrosao rapida;
- DS18B20 para temperatura de solo ou agua;
- BME280 para temperatura, umidade e pressao ambiente;
- sensor de nivel por boia ou pressostato simples;
- sensor de corrente ou rele auxiliar para estado de bomba.

Papers recentes reforcam que umidade do solo e parametro relevante para irrigacao e
que sensores baratos exigem calibracao. Um estudo comparou sensores resistivos e
capacitivos de baixo custo; outro descreveu um sistema IoT de baixo custo para umidade
e temperatura do solo com correlacao alta contra observacoes gravimetricas em campo.

Fontes:

- <https://arxiv.org/abs/2210.03019>
- <https://arxiv.org/abs/2206.07488>

## Arquitetura de Hardware Recomendada

```text
                 Wi-Fi local quando existir
                         |
 Sensores ---- Pi Zero 2 W / Linux ---- MQTT broker remoto
    |              |
    |              +---- fila duravel em microSD
    |
    +---- I2C / 1-Wire / GPIO / ADC externo
```

Para area sem Wi-Fi:

```text
Sensor + ESP32/Pico/LoRa  --->  Gateway Linux  --->  MQTT
        bateria/solar              fila local
```

## Criterios Para Comprar

1. Priorizar uma placa Linux para validar o daemon antes de espalhar sensores remotos.
2. Usar sensor capacitivo de solo e calibrar por tipo de solo.
3. Evitar depender de internet no ponto de coleta.
4. Comprar fonte, caixa e conectores com a mesma seriedade que a placa.
5. Registrar custo total, nao apenas custo da placa.

## Decisao Proposta

Comecar com Raspberry Pi Zero 2 W como gateway/coletor e um kit pequeno de sensores.
Depois que fila duravel, MQTT e observabilidade estiverem funcionando, avaliar ESP32
ou Pico 2 W como no remoto de baixo consumo.
