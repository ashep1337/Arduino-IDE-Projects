# ESP32-S3 sound-machine PCB firmware

**Firmware: `simple-player-v2.5-pcb`.** PCB-specific copy of the v2.5 player.
The original `../esp32_Mp3-soundmachine` firmware is unchanged.
Open **`esp32_Mp3-PCB.ino`**, keeping its headers in this folder.
Do not flash this build onto the original breadboard wiring.

## Hardware contract

GPIO numbers below are not module pad numbers. `pcb_pins.h` is authoritative.

| Function | GPIO |
|---|---|
| microSD CS / MOSI / SCK / MISO | 4 / 5 / 6 / 7 |
| MAX98357A BCLK / LRCLK / DIN | 8 / 9 / 10 |
| Amplifier enable | 11 |
| LED-ring data | 12 |
| MODE / NEXT / VOLUME / LIGHT | 13 / 14 / 15 / 16 |
| Card detection, HIGH = inserted | 17 |
| USB VBUS presence | 18 |
| Native USB D− / D+ | 19 / 20 |

- ESP32-S3-WROOM-1-N16R8: 16 MB flash and 8 MB OPI PSRAM.
- The PCB's MAX98357A is powered from 5 V and has fixed **12 dB gain**.
  Decoded stereo is downmixed to mono; generated rain already fills both slots.
- GPIO11 is held low at startup, when paused/stopped/muted, during output
  handoffs/uploads, and after initialization failure. It is enabled only after
  the audio task services a ready, playing output. Confirm pops/timing on hardware.
- MODE cycles Music / live Rain / Internet; hold MODE during reset for Wi-Fi setup.
- VOLUME adds 20%, clamps to 100%, then wraps to mute. NEXT advances local music.
- **Lighting effects are not implemented.** GPIO12 is held low and LIGHT is an
  unused input. A powered ring may retain old pixel state until it receives a
  valid black frame; leaving the ring disconnected is recommended during bring-up.
- Card presence is checked before startup mounting. **Hot insertion/removal is
  not implemented**; change cards with power off.
- GPIO18 is reserved/configured as input, but VBUS-aware native-USB attachment
  control is **not implemented**. Self-powered USB attach/detach and boot-ROM
  behavior require review/testing; passing these tests is not USB certification.

## Power and connector update

Use external regulated **5 V ±5%, 3 A** at J1, with the latching switch at J2.
**USB-C does not power this PCB.** External power must be on for programming.
Neither speaker terminal is ground. Use a 4 Ω speaker rated at least 3 W and
start at low volume.

The 2026-11-30 board update keeps the GPIOs above but changes cable access:

| Connector | Cable direction, viewed from component side |
|---|---|
| J1 power input | Top; **left GND, right +5 V** |
| J2 latching-switch wires | Right |
| J3 USB-C | Left |
| J4 right-angle UART header | Left; top-to-bottom **3V3, RX, TX, GND** |
| J5 right-angle speaker JST XH | Right; top-to-bottom SPK−, SPK+ |
| J6 right-angle LED JST XH | Right; top-to-bottom GND, DIN, +5 V |

J5/J6 use **S2B-XH-A / S3B-XH-A**, not the original vertical B2B/B3B
parts. Their housings overhang the right PCB edge approximately 3.2/3.7 mm;
allow additional mating-plug/cable clearance. Connector pin numbers/nets remain
unchanged; J1/J4 physical order changed with rotation. Check actual connectors
and assembly orientation before ordering.

## Arduino settings

Validated compile: Arduino-ESP32 **4.0.0**, ESP32-audioI2S-master **4.0.1**.

| Setting | Value |
|---|---|
| Board | ESP32S3 Dev Module |
| Flash mode / size | QIO 80 MHz / 16 MB |
| PSRAM | OPI PSRAM |
| Partition | 16M Flash (3MB APP/9.9MB FATFS) |
| USB mode / CDC on boot | Hardware CDC and JTAG / Enabled |
| Erase all flash | Disabled |

Keep the partition scheme unchanged to retain onboard audio. Rain is synthesized
live and requires neither SD nor a stored rain WAV. Wi-Fi setup, Internet stations,
uploads and Home Assistant use the same APIs as the upstream player; see
`UPSTREAM_README.md` for those non-wiring instructions.

## Checks

Install `g++`, Python 3, Node.js, `arduino-cli`, the ESP32 core and audio library.

```sh
python3 run_checks.py
```

To compare all GPIO definitions against the actual PCB netlist as well:

```sh
python3 run_checks.py --pcb-project /path/to/esp32_sound_machine
```

Tests cover actual playback command handlers, amplifier GPIO gating, mono audio
startup, continuous rain/I2S handoffs, buttons/volume, storage preservation,
Internet settings, Wi-Fi and browser behavior. They do **not** establish physical
audio quality, USB compliance, power integrity, temperature or enclosure fit.
