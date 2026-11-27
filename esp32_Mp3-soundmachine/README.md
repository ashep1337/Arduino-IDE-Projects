# ESP32-S3 audio player and rain sound machine

This expands the working `esp32s3_sd_audio_player.ino` and uses the same installed
**ESP32-audioI2S-master 4.0.1** library. There is no bundled decoder replacement.
`player_controls.h` contains button debounce, the volume curve and rain synthesis;
`continuous_rain.h` handles the built-in I2S driver's buffered rain output.

## Arduino settings

Tested with Arduino-ESP32 **3.3.8**:

| Setting | Value |
| --- | --- |
| Board | ESP32S3 Dev Module |
| Flash Mode | QIO 80MHz |
| Flash Size | 16MB (128Mb) |
| PSRAM | OPI PSRAM |
| Partition Scheme | 16M Flash (3MB APP/9.9MB FATFS) |
| USB Mode | Hardware CDC and JTAG |
| USB CDC On Boot | Enabled |
| Erase All Flash Before Sketch Upload | Disabled |

Keep the partition scheme fixed to retain onboard files. The flash FAT partition
stores user audio and the generated rain WAV; it is separate from the SD card.
Your existing Wi-Fi credentials, hostname and fallback hotspot settings are
preserved in the sketch. Firmware identifies itself as **simple-player-v2.3**.

## Wiring

| Device connection | ESP32 connection |
| --- | --- |
| SD VCC | 3V3 |
| SD GND | GND |
| SD CS | GPIO10 |
| SD MOSI | GPIO11 |
| SD CLK / SCK | GPIO12 |
| SD MISO | GPIO13 |
| MAX98357A VIN | 5V |
| MAX98357A GND | Common GND |
| MAX98357A BCLK | GPIO4 |
| MAX98357A LRC / WS | GPIO5 |
| MAX98357A DIN | GPIO6 |
| MAX98357A SD / EN | 3V3 |
| MAX98357A GAIN | Leave unconnected |
| Volume button | GPIO1 to GND |
| Mode button | GPIO2 to GND |

Use two normally-open momentary buttons. Both GPIO inputs use internal pull-ups;
no external button resistors are required. For a four-leg tactile switch, use
contacts on opposite switched sides, rather than two permanently joined legs.
The speaker connects across the amplifier's two speaker terminals. Keep the
power distribution that fixed the breadboard rail issue; all grounds are common.
Native USB can remain connected; there are no MP3-TF or USB-host data wires.

## Controls

- **GPIO1:** adds 20 percentage points, clamps at 100%, then wraps to mute.
  Examples: 0 → 20 → 40 → 60 → 80 → 100 → 0; a web setting of 50 → 70 → 90 → 100 → 0.
  A held button does not repeat. Button sampling runs independently of HTTP.
- **Volume response:** the slider has 100 steps shared with the GPIO1 button.
  A custom curve uses equal decibel increments from -40 dB at the quiet end to
  0 dB at full volume; 0% is hard mute. This makes the lower half more audible
  than the decoder's default curve. The library retains its built-in gain ramp.
  Full-scale output is unchanged; perceived loudness still depends on the file
  and speaker.
- **GPIO2:** toggles Music and Sound Machine. Returning to Music restores the
  previous track and approximate position; a previously paused track stays paused.
- **Web timeline:** drag and release to seek backward or forward. The ±10 s
  buttons also seek. Paused seeks retain pause. Seeking becomes available after
  the decoder reports duration and is disabled for the rain loop. Accuracy and
  support depend on the codec/file; VBR positions can be approximate. The library's
  seek API is limited to 65,535 seconds.
- **Libraries:** choose SD card or ESP32 storage. Clicking a track plays it from
  that storage in Music mode. Previous/Next and natural completion traverse that
  same library in filename order, wrapping after its last track.
- **Uploads:** the library selector also chooses the drag-and-drop destination.
  Playback closes its file before writing, then resumes the previous mode/track
  and approximate position. Duplicate names get numbered suffixes; incomplete
  uploads use a temporary file and are discarded. Individual files are limited
  to 512 MiB and by available storage. Files belong at the **root** of each
  filesystem, matching the working example; `/01` is not used here.

The installed decoder supports MP3, WAV, AAC, M4A, FLAC, OGG and OPUS subject to
its codec limitations. Changing only a filename extension does not convert audio.

## Onboard rain and flash storage

Rain is generated continuously as smooth filtered noise with slow intensity
changes and no individual patter or splash impulses. There is no recording,
60-second boundary, file reopen, or recurring fade. Neither SD nor onboard flash
storage is needed for rain playback.

The installed music decoder keeps I2S0 initialized. `continuous_rain.h` owns
I2S1 with a small DMA queue and routes the existing GPIO4/5/6 outputs to it only
while the music decoder is stopped. On return, it fades rain to silence,
disables its channel, and restores the GPIO output matrix to I2S0 before music
resumes. The shared audio control task owns both transitions. No wiring or
shared audio library changes are needed. This routing targets ESP32-S3.

Both modes use the same -40 to 0 dB volume curve and 100% to mute button behavior.
Rain pause/resume is handled by the generator, without calling the MP3 decoder's
pause routine. Switching back to Music restores its previous source, approximate
position and pause state. Uploads briefly stop playback and restore the selected
mode afterward. First-time output initialization failures leave Music usable.

Version 2.3 removes only the old reserved `__rain.wav` and `.rain.tmp` files on
startup, reclaiming about 2.8 MiB. Uploaded audio is preserved. The old rain repair
button is removed because there is no generated recording to maintain.

An entirely erased FAT partition is initialized automatically. An unreadable
existing filesystem is preserved: use **Device & storage → Initialize ESP32
storage** only if you intend to erase onboard audio. SD files and the live rain
generator are unaffected. Keep the partition scheme fixed and erase-all disabled
to retain uploaded onboard files.

## Bluetooth

ESP32-S3 supports Bluetooth LE but **neither Classic Bluetooth/A2DP nor LE Audio**.
It cannot pair as a normal phone music speaker. This firmware therefore does not
advertise a nonfunctional Bluetooth audio mode. Phone Bluetooth audio requires
an external receiver and an appropriate audio connection, or a different ESP32
model with A2DP support. An analog receiver cannot directly feed the MAX98357A's
digital I2S input.

Reference: [Espressif Bluetooth audio hardware support](https://docs.espressif.com/projects/esp-adf/en/latest/solution-center/bluetooth-audio.html).

## Check after upload

1. Confirm `simple-player-v2.3` in Serial or Device & storage. Open the existing
   network address or fallback hotspot, then refresh the browser tab.
2. Play an SD track. Set volume to 50% in the web UI, then press GPIO1: expect
   70%, 90%, 100%, mute. Check both brief taps and a held button.
3. Seek forward/back, then pause and seek again. Play should resume near the
   chosen position. Try Previous/Next and natural end-of-track.
4. Upload a small file to ESP32 storage and play it. Upload while paused and
   while playing; verify that the previous pause state and track are restored.
5. Press GPIO2 for rain, remove the SD card only with power off, then check rain
   after reboot. Listen past two minutes and try repeated mode changes, including
   paused tracks and rain pause/resume. Switch back to Music and select ESP32 storage for uploaded files.

Host tests cover the real command handlers against a simulated audio device,
button debounce, volume steps, rain sample bounds, and the actual browser UI.
An ESP32-S3 compile checks integration with the installed library. Audio quality,
SD/flash electrical behavior and phone/browser operation still need device tests.

```sh
g++ -std=c++11 -Wall -Wextra -Werror tests/test_controls.cpp -o /tmp/simple_player_controls
/tmp/simple_player_controls
python3 tests/test_commands.py
python3 tests/test_continuous_rain.py
python3 tests/test_audio_init.py
python3 tests/test_storage.py
python3 tests/test_web_ui.py
```

## PSRAM / silent playback recovery

v2.2 checks PSRAM through Arduino's allocator, tests a 64 KiB allocation, and
checks `audio.setPinout()` before permitting playback. If initialization fails,
the web UI and uploads remain available, and playback commands report the reason.
It never calls the decoder or pause routine with uninitialized audio buffers.
Device & storage shows audio readiness and PSRAM size; Serial prints Arduino
and IDF memory counts plus audio library messages.

A captured v2.1 crash (ELF SHA starts `c29a6f3df`) resolves to
`Audio::pauseResume()` clearing a null resampling buffer. That exact binary linked
an Arduino `psramInit()` implementation that always returns false, despite the
IDE's OPI setting. A fresh OPI build links the real implementation. Use a **clean
rebuild** to remove stale core objects; do not format onboard storage. The
volume curve itself is retained. No shared library source is modified.
