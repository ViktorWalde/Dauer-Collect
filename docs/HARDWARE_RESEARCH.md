# Low-Cost Embedded Hardware Research

Initial research conducted on 2026-07-07 to evaluate a realistic, low-cost hardware stack
for DauerCollect. Pricing and availability change; validate with local distributors before
purchasing.

## Initial Recommendation

For the embedded Linux MVP:

```text
Raspberry Pi Zero 2 W
+ industrial-grade or high-endurance microSD card
+ reliable 5 V power supply
+ digital/analog sensors via simple adapters
+ sealed enclosure
+ MQTT over Wi-Fi when connectivity is available
```

Rationale: the project is C++/Linux and requires a durable queue, logging, systemd, CTest,
and standard development tools. A bare microcontroller such as an ESP32 or Pico 2 W is
great for a remote sensor node, but changes the runtime and forces a separate firmware
architecture. For this repository, the most direct path is low-cost Linux first.

## Evaluated Options

| Option | Suggested Role | Strengths | Risks |
|---|---|---|---|
| Raspberry Pi Zero 2 W | primary Linux collector | real Linux, Wi-Fi, GPIO, systemd, native C++ | higher power draw than an MCU; needs a good microSD card and power supply |
| ESP32 DevKit | remote sensor node or ultra-low-cost collector | integrated Wi-Fi/Bluetooth, low power, built-in ADC, broad ecosystem | does not run Linux; durable queuing and OTA updates are more delicate |
| Raspberry Pi Pico 2 W | simple remote sensor node | low cost, Wi-Fi, well suited for sensor reading | does not run Linux; requires separate firmware |
| LoRa + MCU | field areas without Wi-Fi | long range and low power | extra components, gateway, RF regulation, and RF testing |

## Raspberry Pi Zero 2 W

The official product page lists the Raspberry Pi Zero 2 W at US$15, featuring a quad-core
1 GHz Arm Cortex-A53 CPU, 512 MB SDRAM, 2.4 GHz 802.11 b/g/n Wi-Fi, Bluetooth 4.2 BLE,
microSD slot, and a 40-pin GPIO header footprint. The page states planned production
through at least January 2030.

Source: [Raspberry Pi Zero 2 W Product Page](https://www.raspberrypi.com/products/raspberry-pi-zero-2-w/)

Recommended use in DauerCollect:

- primary Linux daemon;
- local persistence in a journal file or SQLite;
- MQTT publishing;
- direct reading of simple sensors or bridge to a remote microcontroller;
- development and CI closely matching the target runtime environment.

## ESP32

Espressif positions the ESP32 as an MCU with integrated Wi-Fi and Bluetooth, ruggedized
for industrial environments, with low power consumption and high integration. The official
page also highlights a wide operating temperature range and use either standalone or as a
companion to a host system.

Source: [Espressif ESP32 Overview](https://www.espressif.com/en/products/socs/esp32)

Recommended use in DauerCollect:

- low-power remote sensor node;
- analog/digital sensing close to the crop or equipment;
- forwarding readings to a Linux gateway over Wi-Fi, ESP-NOW, serial, or another link;
- not the primary target of this repository while the codebase targets C++/Linux.

## Raspberry Pi Pico 2 W

Launch coverage lists the Pico 2 W as a US$7 microcontroller with 2.4 GHz Wi-Fi and
Bluetooth 5.2, based on the RP2350. It is an inexpensive option for a sensor node, but it
also does not run Linux.

Source: [The Verge -- Raspberry Pi Pico 2 W Launch](https://www.theverge.com/2024/11/25/24305455/raspberry-pi-pico-2-w-wi-fi-wireless-microcontroller)

Recommended use:

- alternative to the ESP32 when the Raspberry Pi ecosystem is preferred;
- simple sensor prototypes;
- separate firmware communicating with the Linux collector.

## Low-Cost Sensors

Viable initial set:

- capacitive soil moisture sensor, avoiding resistive models prone to rapid corrosion;
- DS18B20 for soil or water temperature;
- BME280 for ambient temperature, humidity, and pressure;
- float switch or simple pressure switch for level sensing;
- current sensor or auxiliary relay for pump state.

Recent papers reinforce that soil moisture is a key irrigation parameter and that low-cost
sensors require calibration. One study compared low-cost resistive and capacitive sensors;
another described a low-cost IoT system for soil moisture and temperature achieving high
correlation against gravimetric field measurements.

Sources:

- [Comparison of Low-Cost Soil Moisture Sensors (arXiv:2210.03019)](https://arxiv.org/abs/2210.03019)
- [Low-Cost IoT Soil Moisture and Temperature System (arXiv:2206.07488)](https://arxiv.org/abs/2206.07488)

## Recommended Hardware Architecture

```text
                 Local Wi-Fi when available
                         |
 Sensors ---- Pi Zero 2 W / Linux ---- Remote MQTT broker
    |              |
    |              +---- durable queue on microSD
    |
    +---- I2C / 1-Wire / GPIO / external ADC
```

For areas without Wi-Fi:

```text
Sensor + ESP32/Pico/LoRa  --->  Linux Gateway  --->  MQTT
       battery/solar             local queue
```

## Purchasing Criteria

1. Prioritize a Linux board to validate the daemon before deploying remote sensors.
2. Use a capacitive soil sensor and calibrate it for the local soil type.
3. Avoid requiring continuous internet connectivity at the collection point.
4. Buy the power supply, enclosure, and connectors with the same care as the board.
5. Track total system cost, not just the board price.

## Proposed Decision

Start with a Raspberry Pi Zero 2 W as the collector/gateway and a small sensor kit. Once
the durable queue, MQTT uplink, and observability are proven in operation, evaluate an
ESP32 or Pico 2 W as a low-power remote node.
