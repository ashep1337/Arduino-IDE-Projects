# Validation — 2026-11-30

Firmware: **simple-player-v2.5-pcb**.

Command:

```sh
python3 run_checks.py --pcb-project \
  /home/ashep/dev/ai/KiCAD-MCP-Server/projects/esp32_sound_machine
```

**PASS:** all ten host test suites (nine Python-driven suites and the C++
controls suite), including:

- All 15 GPIO assignments compared with the actual KiCad netlist.
- Real amplifier-enable GPIO gating: no output when stopped, paused, muted,
  uploading, connecting, not yet fed by rain DMA, or after audio failure.
- Muting before playback teardown/output handoffs; mono configuration at startup.
- Music/rain/Internet playback commands, failure paths and session restoration.
- Continuous rain through 120 simulated seconds, 200 I2S handoffs and partial writes.
- Button debounce/volume, storage preservation, Internet/NVS settings, Wi-Fi
  connection/recovery/credential privacy, HTTP handlers and browser controls.

**PASS:** Arduino-ESP32 **4.0.0**, ESP32-audioI2S-master **4.0.1** compile for
ESP32S3 Dev Module, QIO, 16 MB flash, OPI PSRAM, 3 MB app / FATFS partition,
Hardware CDC/JTAG with CDC on boot:

- Application: **2,214,248 / 3,145,728 bytes (70%)**.
- Static RAM: **68,492 / 327,680 bytes (20%)**.

The accompanying PCB passes fresh ERC and saved/refilled DRC with zero errors,
warnings, unconnected items or schematic-parity findings. Connector orientation,
pad order, library pad geometry, placement export and BOM/netlist checks pass.

No device was flashed or physically tested. Lighting effects, SD hot-plug and
VBUS-aware USB attachment are not implemented. Audio quality, supply/thermal
behavior, physical assembly rotations, USB compliance and enclosure/cable fit
still require prototype validation.
