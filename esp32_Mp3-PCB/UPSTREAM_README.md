# Upstream breadboard firmware guide — NOT PCB wiring instructions

This is retained background documentation from `esp32_Mp3-soundmachine`.
Its GPIOs, connector wiring, sketch name, and power instructions do not apply
to the custom PCB. Use this directory's `README.md` and `pcb_pins.h` instead.

Build a standalone speaker that plays music from a microSD card or the ESP32's
onboard flash, streams audio from a URL, and generates continuous rain. Control
it from buttons, a web browser, or Home Assistant. Audio files can be uploaded
over Wi-Fi, and Internet stations can be saved as favorites.

This guide covers firmware **simple-player-v2.5**. The rain is synthesized live;
there is no 60-second recording to repeat and no rain file to install. Home
Assistant is optional: the buttons and web interface work without it.

Follow sections 1–7 for the player. Continue to section 8 for Home Assistant.

## 1. Equipment and files

| Item | Requirement |
| --- | --- |
| ESP32 development board | **ESP32-S3 N16R8**: 16 MB flash and 8 MB octal/OPI PSRAM. A board without PSRAM is not a drop-in substitute. |
| Audio amplifier | **MAX98357A I2S amplifier breakout** with VIN, GND, BCLK, LRC/WS, DIN and speaker terminals. |
| Speaker | The working build uses **4 Ω, 5 W**. The speaker's wattage is its rating, not power the amplifier is required to deliver. |
| microSD breakout | **3.3 V SPI breakout** labeled VCC, GND, CS, CLK/SCK, MOSI and MISO. This guide does not use a 5 V-only SD module. |
| microSD card and reader | A FAT32-formatted card; an ordinary 8–32 GB card is a straightforward starting point. The computer reader is for initial formatting/copying. |
| Buttons | Two normally-open momentary pushbuttons. |
| Power | Regulated **5 V** supply with enough capacity for Wi-Fi and speaker peaks; 2 A is a practical starting point for this build. |
| Assembly | Short signal wires, suitable power wires, soldered headers and a reliable distribution board or soldered connections. A multimeter helps check connections. |
| Computer | Arduino IDE 2.x, a USB **data** cable, and a browser. |
| Network | A 2.4 GHz Wi-Fi router for network/HA use and Internet streaming, or the ESP32's fallback hotspot for standalone local music/rain. |
| Optional | Home Assistant, tested in this setup with 2026.11-era configuration; a local 470 µF capacitor rated at least 10 V for amplifier supply decoupling. |

The microSD card/breakout is optional if you only want onboard music, rain, or
Internet audio. Streaming uses the same ESP32 and amplifier; no new wiring or
additional hardware is required.
The current design uses the ESP32 to decode audio and the MAX98357A to drive the
speaker. It does **not** use the earlier MP3-TF-16P/DFPlayer module, its BUSY pin,
UART connections, or USB-host wiring.

Download or clone the repository, then keep these files together:

```text
esp32s3_sd_audio_player/
├── esp32s3_sd_audio_player.ino
├── player_controls.h
├── continuous_rain.h
├── internet_presets.h
├── wifi_setup.h
├── README.md
├── home_assistant/
│   ├── esp32_audio.yaml
│   ├── dashboard-card.yaml
│   └── dashboard-card-https.yaml
└── tests/                         # Optional development checks
```

If a ZIP download adds a suffix to the outer folder, put the sketch in a folder
named `esp32s3_sd_audio_player`. Arduino expects the sketch folder and main
`.ino` filename to match. Open the `.ino`; the headers should appear as tabs.

## 2. Wire the hardware with power disconnected

**GPIO numbers below mean the board's IO/GPIO labels, not physical header pin
positions.** Cloned development boards have different header layouts.

### microSD breakout

| Breakout pin | ESP32 connection |
| --- | --- |
| VCC | **3V3** |
| GND | GND |
| CS | GPIO10 |
| MOSI | GPIO11 |
| CLK or SCK | GPIO12 |
| MISO | GPIO13 |

`CLK` and `SCK` mean the same clock signal here. Keep the SPI wires short. Do not
apply 5 V to this 3.3 V breakout or the ESP32 signal pins.

### MAX98357A amplifier and speaker

| Amplifier pin | Connection |
| --- | --- |
| VIN / VCC | 5 V supply |
| GND | Common GND |
| BCLK / BCK | ESP32 GPIO4 |
| LRC / LRCLK / WS | ESP32 GPIO5 |
| DIN | ESP32 GPIO6 |
| SD / EN | ESP32 **3V3**; this enables the amplifier |
| GAIN | Leave unconnected |
| Speaker + and − | The two speaker wires, one to each amplifier speaker terminal |

The amplifier's **SD pin means shutdown**, not SD-card data. GAIN does not need
to be connected for volume control; software controls the level.

**Neither speaker terminal goes to GND.** Both are driven amplifier outputs.
Do not put a flyback diode across the speaker or join an output to ground.
See the [MAX98357A manufacturer documentation](https://www.analog.com/en/products/MAX98357A.html)
for the amplifier's electrical specifications.

### Buttons

| Function | Wiring |
| --- | --- |
| Volume | GPIO1 → normally-open button → GND |
| Music / Rain / Internet | GPIO2 → normally-open button → GND |

The firmware enables internal pull-ups, so no external button resistors are
required. A four-leg tactile switch normally has two permanently connected pairs;
use contacts that connect **only when pressed**, checking with a meter if needed.
RESET/EN and BOOT on the development board are not the volume/mode buttons.

### Power distribution

For standalone operation, connect supply +5 V to the ESP32 **5V** pin and the
amplifier VIN. Connect supply ground, ESP32 GND, amplifier GND and SD GND
together. The SD breakout takes 3.3 V from the ESP32's 3V3 pin.

Use short, reliable power connections. Prefer separate branches from the supply
to the amplifier and ESP32 rather than passing amplifier current through a long
chain of breadboard jumpers. Some breadboard power rails are split in the middle;
check continuity instead of assuming the entire strip is connected. A supply
rated for many amps cannot compensate for resistance in bad contacts or wires.

If needed, add a **470 µF, 10 V or higher** electrolytic capacitor close to the
amplifier, between VIN (+) and GND (−). Observe polarity. It helps with short
current peaks but does not repair a poor ground or power connection.

For the first flash, use USB power with the external supply disconnected. After
flashing, unplug USB before testing external 5 V power. Simultaneous USB and
external 5 V feeding depends on the exact board's power circuitry; do not assume
a clone isolates the two supplies. See the [Espressif development-board power guide](https://documentation.espressif.com/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitc-1/user_guide_v1.1.html).
Unlike the old MP3-module USB setup, this firmware has no USB-host data wires
that need to be removed for normal USB flashing.

## 3. Install Arduino support and the audio library

1. Install [Arduino IDE](https://www.arduino.cc/en/software/).
2. In Arduino IDE Preferences, add this to **Additional Boards Manager URLs**:

   ```text
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```

3. Open **Boards Manager**, find **esp32 by Espressif Systems**, select version
   **3.3.8**, and install it. This was the original hardware-tested baseline.
   Firmware v2.5 is also compile-checked with the currently installed **4.0.0**
   core; keep your working core version when upgrading an existing player.
   The official [Arduino-ESP32 installation guide](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html)
   covers board-package installation.
4. Install **ESP32-audioI2S by schreibfaul1, version 4.0.1**. If the matching
   version is not offered in Library Manager, download the source ZIP from its
   [4.0.1 release](https://github.com/schreibfaul1/ESP32-audioI2S/releases/tag/4.0.1)
   and use **Sketch → Include Library → Add .ZIP Library**. The installed library
   in the working setup reports its name as `ESP32-audioI2S-master`.
5. Open `esp32s3_sd_audio_player.ino`. WiFi, WebServer, SD, FFat, Preferences
   and the I2S/DNS drivers come with the ESP32 board package; do not install unrelated libraries
   with similar names. All four project headers stay beside the sketch.

Use the matching versions first. The sketch relies on this audio library's
volume-curve and playback APIs; a different `Audio.h` is not interchangeable.
If Arduino reports multiple libraries for `Audio.h`, check its compilation output
to confirm it selected ESP32-audioI2S. There is no bundled decoder replacement.

## 4. Configure Wi-Fi and Arduino board settings

**Router credentials are entered in the web UI, not in the sketch.** There are
no `WIFI_SSID` or `WIFI_PASS` constants to fill in. On the first upload of v2.5,
configure Wi-Fi once using the hotspot below; credentials from older hardcoded
firmware are not automatically imported.

### First-time Wi-Fi setup

1. Flash the sketch with the settings below, then power or reset the ESP32.
2. Join its **`ESP32-Audio`** Wi-Fi hotspot using password **`12345678`**. Stay
   connected if your phone warns that this network has no Internet.
3. A setup page may open automatically. Otherwise browse to
   **`http://192.168.4.1/wifi`**; use HTTP, not HTTPS.
4. Choose **Scan networks**, select your **2.4 GHz** network, or type its SSID
   manually for a hidden network. Enter the password and choose **Test & save
   Wi-Fi**. Select **Open network** only for a network that has no password.
5. Wait for the connection result. Successful settings are saved to ESP32
   nonvolatile storage (NVS). The page shows the player's new network address.
   Rejoin your usual Wi-Fi network and open that address, or try
   `http://esp32-audio.local`.
6. After a successful save, the setup hotspot closes after approximately
   **30 seconds**. It may also be closed manually once a router connection works.

Network names and passwords are case- and space-sensitive; the firmware preserves
leading/trailing spaces. SSIDs are limited to 32 UTF-8 bytes. Protected-network
passwords must be 8–63 bytes, or a 64-digit hexadecimal key. The password field is
masked and cleared after submission; the saved password is never returned by the
status API. Changing networks can briefly disconnect your browser as the radio
changes channel. Rejoin the setup hotspot if necessary, or use the new router IP.

### Change Wi-Fi or recover access

- Open **Wi-Fi settings** at the top of the player page, or browse to `/wifi` at
  its current address. Test and save a replacement network there.
- New credentials are held in RAM until the connection test succeeds. If a test
  fails, the previous saved credentials remain intact and the ESP32 attempts to
  restore that connection. The setup hotspot stays available for another try.
- At boot the player tries its saved network in the background. If it cannot
  connect after about 15 seconds, it opens the setup hotspot and continues trying
  the saved network. Runtime connection loss also triggers reconnection and
  hotspot recovery if needed. Local music, rain and buttons do not wait for the
  connection attempt to finish.
- To force setup, **hold the external GPIO2 mode button while powering on or
  pressing RESET/EN**, and release it after the hotspot appears. This opens setup
  while retaining the saved profile, music and station favorites. When the saved
  router is reachable, it can remain connected alongside the setup hotspot.
- A forced setup hotspot stays open until you close it or successfully save a
  network. Normal recovery hotspots close after the restored connection has had
  a 30-second grace period.
- If the page says it connected but could not save, the previous saved profile
  is still retained. Re-enter the password and test/save again; do not format the
  music filesystem to fix a settings-write problem.

Wi-Fi credentials survive power loss and normal firmware uploads with erase-all
disabled. **Initialize ESP32 storage** only formats the separate onboard audio
filesystem, so it does not erase Wi-Fi or station favorites. Full-chip/NVS erasure
removes the saved settings and returns the player to first-time setup. Internet
streams are interrupted by a network change; press Play after reconnecting.

The following constants configure device identity and the setup hotspot only;
they are optional build-time customizations, not router credentials:

| Setting | Default |
| --- | --- |
| `AP_SSID` — setup hotspot | `ESP32-Audio` |
| `AP_PASS` — setup hotspot password | `12345678` |
| `MDNS_NAME` — local hostname | `esp32-audio` (`http://esp32-audio.local`) |

Use a unique hostname when building multiple players. The setup hotspot password
can be changed through `AP_PASS` before publishing/flashing your own build.

Select **Tools → Board → esp32 → ESP32S3 Dev Module**, then set:

| Arduino Tools setting | Value |
| --- | --- |
| Flash Mode | **QIO 80MHz** |
| Flash Size | **16MB (128Mb)** |
| PSRAM | **OPI PSRAM** |
| Partition Scheme | **16M Flash (3MB APP/9.9MB FATFS)** |
| USB Mode | **Hardware CDC and JTAG** |
| USB CDC On Boot | **Enabled** |
| Erase All Flash Before Sketch Upload | **Disabled** |
| Port | Your ESP32's USB serial port |

QIO is the **flash** setting; OPI is the **PSRAM** setting. Do not switch flash
to OPI merely because the PSRAM uses OPI. Keep other options at their board
defaults unless your particular development board requires otherwise.

The larger partition is important: the default approximately 1.3 MB app partition
is too small. This setting provides a 3 MB application slot and approximately
9.9 MB FATFS onboard storage. PSRAM is working memory, not storage for songs.

## 5. Prepare music and flash the ESP32

### Prepare the SD card

1. Back up existing card contents. Formatting erases the card.
2. Format it as **FAT32**, then put a small, known-good MP3 directly in its root.
3. Safely eject it and insert it into the breakout with the player powered off.

For example:

```text
SD card/
├── 001.mp3
├── 002.mp3
└── bedtime.mp3
```

This sketch scans **only the root directory**. Do not put the songs inside `/01`
or `/mp3`; those were conventions for the old MP3 module. Numbered filenames
are optional. Simple ASCII names are easiest; hidden names, names beginning
with `__`, and names containing `..` are rejected.

The file picker accepts MP3, WAV, AAC, M4A, FLAC, OGG and OPUS. Actual decoding
depends on the file's codec/container and the installed audio library. Start with
a known-good MP3 if troubleshooting. Renaming `.opus` to `.mp3` does not convert
the contents; DRM-protected downloads are not ordinary playable audio files.

### Upload the firmware

1. Connect a USB data cable. Boards with two USB connectors may label native USB
   and USB-to-UART separately; select the port corresponding to the cable you use.
2. Click **Verify** to compile. If the sketch is too large, recheck the partition
   scheme before trying to remove features.
3. Click **Upload**. If it stays at “Connecting,” hold **BOOT**, briefly press
   **RESET/EN**, then release BOOT once the upload connects. Retry the upload if
   necessary; many boards enter download mode automatically.
4. Open **Serial Monitor at 115200 baud** and press RESET/EN if you missed boot.
5. Confirm the firmware says `simple-player-v2.5` and reports audio ready. The
   N16R8 should make approximately **8 MB PSRAM** available; a zero reported before
   the explicit startup check must be followed by a successful `[MEMORY]`/audio
   readiness result. If the final result is unavailable, use troubleshooting below.
6. Wait for the network message. Open the printed `http://` IP address in a
   browser on the same network. The hostname may also work:
   `http://esp32-audio.local`.

With no saved credentials, the setup hotspot opens immediately once startup
initialization completes. With saved credentials, a failed connection opens it
after about 15 seconds. Join `ESP32-Audio`, stay connected if your phone warns
“no internet,” and open `http://192.168.4.1/wifi`. Follow section 4 to save a
network. With a successful normal connection, use the printed router IP.

The addresses in the Home Assistant examples use **10.0.88.67** from the original
build. Your device will usually have a different address. Use the address printed
by your board, and create a DHCP reservation in your router if integrating HA.

## 6. Use the player

The player boots in **Music mode, stopped, at 40% volume**. It does not resume
the last song or mode automatically after power loss. The last Internet URL and
favorite stations are retained, ready to play when you select Internet. Start at
a low level while testing the speaker.

### Web controls

| Control | Behavior |
| --- | --- |
| Music / Sound Machine · Rain / Internet | Selects stored audio, continuous rain, or the remembered Internet URL. |
| Library selector | Chooses **SD card** or **ESP32 storage** for browsing and uploads. Select a file to play from that library. |
| Play / Pause / Stop | Controls the current source. Internet Pause disconnects; Play reconnects. |
| Previous / Next | Changes stored music tracks in the current library, sorted by filename. Natural end-of-track also advances, wrapping after the last song. Disabled for rain and Internet. |
| Timeline and ±10 s | Seeks within stored music once the decoder knows its duration. Disabled for rain and Internet, including streamed podcast episodes. |
| Volume slider | 0–100%; 0 is mute. It shares the same volume with the physical button. |
| Delete beside a file | Removes that file from the selected storage after confirmation. |
| Device & storage | Shows firmware, audio/PSRAM readiness, storage status and button counts. |

Changing libraries in the dropdown does not itself replace the playing track;
click a file from the chosen library. Previous/Next continue within the source
of the playing track. Seek accuracy depends on codec and bitrate; some files
seek approximately. The seek API is limited to 65,535 seconds.

### Physical buttons

- **GPIO1:** one press adds 20 percentage points. It clamps to 100%, and the next
  press mutes: `0 → 20 → 40 → 60 → 80 → 100 → 0`. Starting at 50% from the web UI
  gives `50 → 70 → 90 → 100 → 0`. Holding the button does not repeat.
- **GPIO2:** hold during power-on/RESET to force Wi-Fi setup; during normal
  operation it cycles **Music → Rain → Internet → Music**. Internet is skipped
  until a URL has been saved using Save & play or Favorite. Returning to Music
  restores the remembered track, storage, approximate position and paused state
  during that session. Selecting Internet plays the last saved URL.

Volume uses a shared decibel curve from approximately −40 dB to 0 dB, with hard
mute at zero. Equal percentage changes will not sound like equal electrical
power changes, and the source recording's loudness affects the result.

### Continuous rain

Rain is smooth filtered noise with slow intensity changes and no individual
patter/splash impulses. It runs continuously without a repeating WAV boundary.
No SD card, onboard music file, or onboard filesystem formatting is needed for
rain; successful audio initialization is still required. Play/Pause and volume
work in all three modes. Uploading files briefly interrupts playback.

The firmware removes only the old reserved `/__rain.wav` and `/.rain.tmp` files
when upgrading from the recorded-rain version. Other uploaded files are retained.

### Internet radio, podcasts and audio URLs

1. Flash **simple-player-v2.5** with the existing board settings, keep erase-all
   disabled, and refresh the browser. Include `internet_presets.h` beside the
   sketch when copying the project. No filesystem initialization is needed.
2. Connect the ESP32 to your Wi-Fi router. The source requires access to the URL's
   host: Internet access for public stations, or LAN access for a locally hosted
   stream. The fallback hotspot alone does not provide Internet playback.
3. Open the ESP32 web UI and select **Internet**. This opens the URL form even
   before the first station is saved; GPIO2 skips the source until a URL exists.
4. Paste a **direct audio URL** into **Stream URL**, then choose **Save & play
   URL**. This saves the URL before attempting playback. A failed station can
   therefore still be recalled, edited, or retried later.
5. To keep a quick-select entry, optionally enter a **Station name** and choose
   **★ Favorite**. Favorite saves the URL and name without starting playback.
   Choose **Play** beside a favorite to listen; use **✕** to remove it.

Use the audio stream or episode address rather than a station's website, a
podcast's RSS feed, or a music app's share page. A podcast episode's audio URL is
usually the enclosure URL in its RSS feed. Public MP3/AAC streams and supported
remote audio files are starting points; the installed decoder also recognizes
common radio playlists, subject to its format limitations. A web page or a
DRM-protected service link does not become playable just because it starts with
`https://`. This firmware does not browse podcast subscriptions or log into
commercial streaming services.

For illustration, `https://radio.example/live.mp3` represents a direct stream
address. It is a placeholder, not a working station; replace it with a real URL.

#### Remembered URL and favorites

- The last URL and up to **10 favorites** are saved in ESP32 nonvolatile settings
  (NVS), independently of the SD card and onboard music filesystem.
- **Save & play**, **Favorite**, and playing a favorite each make that URL the
  remembered URL. Typing alone does not save it. Leaving and reselecting Internet
  plays the remembered URL; the main Play button can retry a stopped source.
- The URL field is prefilled with the remembered address after a browser refresh
  or device restart. Boot itself remains Music/stopped; streaming does not start
  automatically on power-up.
- Saving the same URL as a favorite updates its name instead of adding a duplicate.
  If no name is supplied, its host name is used. Removing a favorite leaves the
  last URL remembered, so removing it does not necessarily remove Internet from
  the GPIO2 cycle.
- URLs are limited to **512 characters**, using `http://` or `https://` and a DNS
  name or IPv4 address. Percent-encode spaces/non-ASCII characters. URL fragments
  (`#...`), IPv6 literals, and embedded `user:password@host` credentials are rejected.
  Station names are limited to **64 UTF-8 bytes**; short names are simplest.
- Normal firmware updates with erase-all disabled, power cycles, SD removal and
  **Initialize ESP32 storage** retain these settings. Full-chip/NVS erasure clears
  them. No settings are written merely because the status page is polling.

#### Playback behavior and connection failures

Volume works as it does for stored music and rain. **Internet Pause disconnects
from the server; Play reconnects.** Live radio resumes at the current broadcast;
a streamed podcast or remote file can restart from its beginning. Internet
seeking, Previous and Next are disabled in this version. Use the favorites list
to switch stations.

Uploading a file briefly stops a playing stream and reconnects afterward; an
already paused Internet source stays paused without making a new connection.
Returning to stored music restores its remembered position/pause state.

If the stream finishes, loses its connection, or produces no audio during the
startup timeout, the source stops and displays a message. It does not advance
into the SD playlist or repeatedly reconnect on its own. Check the URL/network
and press Play to retry. Some providers change stream URLs, require authentication,
or supply unsupported formats; successfully saving a URL does not confirm that
it will decode or remain available.

## 7. Upload files and manage onboard storage

1. In the web UI, select **SD card** or **ESP32 storage** as the upload destination.
2. Drag files onto the upload area, or click it and select one or more files.
3. Wait for **Upload complete** and the refreshed library before disconnecting.
4. Click a filename to play it.

Uploads go to the selected filesystem's root. Duplicate names get a numbered
suffix instead of replacing an existing file. Each file is limited to **512 MiB**
and the free space on its destination; onboard flash holds far less than 512 MiB.
Playback releases its file during an upload, then resumes the previous mode,
track, approximate position and paused state. Playing Internet audio reconnects
instead of restoring an exact stream position. Interrupted uploads use a temporary
file and are discarded rather than listed as finished tracks.

An entirely blank onboard FAT partition is initialized automatically. If
**ESP32 storage unavailable** appears, inspect **Device & storage**. If the
partition setting is correct and existing onboard files may be erased, choose
**Initialize ESP32 storage** and confirm. This erases onboard music, not SD files.
It is a **one-time setup/recovery action**, not something to repeat at each boot.
Rain and Internet station settings do not require this action.

Keep the same partition scheme and keep **Erase All Flash Before Sketch Upload
disabled** for later firmware uploads. Ordinary uploads with the same layout
retain the separate onboard audio filesystem. Formatting, full-chip erasure or
partition changes can lose those files. Keep originals on your computer.

## 8. Integrate with Home Assistant

Wi-Fi setup in v2.5 does not require a different HA package. Keep the existing
configuration if the device IP is unchanged; update its address if your new
network assigns a different IP.

First get the standalone web UI and audio working. The HA package uses the
existing local HTTP API; no MQTT broker, ESPHome installation or reflashing is
required. HA and the ESP32 must be able to reach one another on the network.

### Install the configuration package

1. Reserve the ESP32's IP address in your router so it stays stable.
2. Open HA's existing **configuration directory**, the directory containing
   `configuration.yaml`. On HA OS it is normally `/config`; for a container it
   is the directory mounted there. Use File editor, Studio Code Server, Samba,
   or your usual configuration editor. Do not create a second `config` directory
   inside the existing one.
3. Create a folder called `packages` inside that directory, if it does not exist.
4. Copy [home_assistant/esp32_audio.yaml](home_assistant/esp32_audio.yaml) to
   **`/config/packages/esp32_audio.yaml`**. Replace **both** occurrences of
   `10.0.88.67` with your ESP32's actual reserved IP address.
5. Add this to `configuration.yaml`:

   ```yaml
   homeassistant:
     packages: !include_dir_named packages
   ```

   If `homeassistant:` already exists, add only the indented `packages:` line
   inside it. Do not create duplicate top-level keys. If you already have package
   loading configured another way, use that existing configuration instead.
6. Save and run **Check configuration** in HA's YAML tools. Depending on HA's
   version, this is under **Settings → Tools → YAML** or **Developer Tools →
   YAML**; enable Advanced mode in your user profile if needed. Fix errors before
   continuing.
7. Perform a **full Home Assistant restart** after installing the package the
   first time. Reloading scripts/YAML alone did not create the Universal Media
   Player in this setup. You do not need to reboot the ESP32.
8. Look in HA's States tool for these entities:

   | Entity | Purpose |
   | --- | --- |
   | `media_player.esp32_audio` | Playback, volume and Music/Rain/Internet source control |
   | `sensor.esp32_audio_status` | API status and attributes |
   | `sensor.esp32_audio_controls` | State/volume/source mapping for the player |
   | `sensor.esp32_audio_track` | Current filename, continuous rain, or Internet station label |
   | `number.esp32_audio_seek` | Stored-music position in seconds; unavailable for rain, Internet or unknown duration |

The scripts `script.esp32_audio_request`, `script.esp32_audio_seek` and
`script.esp32_audio_play_file` also appear. If HA assigned an entity a suffix
because of an existing entity, update dashboard references to the actual ID.

This package uses **`media_player: - platform: universal`**, with template
sensors and a number. Do not replace it with the earlier unsupported
`template: - media_player:` configuration. Status is polled every two seconds;
an accepted control command can take a short time to appear in HA.

See the official [package configuration](https://www.home-assistant.io/docs/configuration/packages/),
[configuration validation](https://www.home-assistant.io/docs/configuration/), and
[Universal Media Player](https://www.home-assistant.io/integrations/universal/)
documentation for installation-specific details.

### Upgrade an existing HA setup for Internet

Updating dashboard cards alone does **not** update the player's source list.
Replace `/config/packages/esp32_audio.yaml` with the current v2.4 file linked
above, preserving your ESP32's IP address. Check configuration, then perform a
**full Home Assistant restart** and refresh the dashboard. Keep the ESP32 on
firmware v2.4 as well.

In HA's States tool, `media_player.esp32_audio` should advertise:

```yaml
source_list:
  - Music
  - Rain
  - Internet
```

If Internet is absent there, check the loaded package and restart; changing the
card cannot add it to the entity. If it is present there but absent in the card,
remove an old `sources:` filter that lists only Music/Rain, or add Internet to
that filter. The separate Tile card below automatically uses the entity's list.

HA's **Internet** source recalls the URL saved on the ESP32. Enter URLs and
manage favorites in the ESP32 web UI; individual station names are not added to
HA's source dropdown. The updated package also accepts a direct audio URL through
`media_player.play_media`, as shown below.

### Add dashboard controls

Dashboard YAML belongs in a **card editor**, not `configuration.yaml`, the
package file, or a view/section's configuration. The most direct setup is to add
the following as separate cards. For each block, choose **Dashboard → Edit →
Add card → Manual**, replace the editor's contents with that block, and save.

Playback card:

```yaml
type: media-control
entity: media_player.esp32_audio
```

Volume slider and Music/Rain/Internet selector:

```yaml
type: tile
entity: media_player.esp32_audio
name: Volume and mode
features:
  - type: media-player-volume-slider
    show_mute_button: false
  - type: media-player-source
```

Set the volume slider to zero to mute. The current package does not provide a
separate mute/unmute action. The physical button and HA slider control the same
volume.

Filename and seek control:

```yaml
type: entities
entities:
  - entity: sensor.esp32_audio_track
    name: Current track
  - entity: number.esp32_audio_seek
    name: Position (seconds)
```

The Universal Media Player does not supply this project's native song timeline
or full metadata inside the media card. Use the separate seek entity above for
stored music, or the ESP32 web UI for its timeline, file library and Internet
favorites. Internet playback does not expose a seekable timeline.

Alternatively, paste the entire
[dashboard-card.yaml](home_assistant/dashboard-card.yaml) or
[dashboard-card-https.yaml](home_assistant/dashboard-card-https.yaml) into a
**single Manual card** for a grouped layout. These start with `type:
vertical-stack`, which is a card type, not a view type. If “unknown type:
vertical-stack” appears, check the editor context or use the individual cards
above. Dashboard-only changes need no HA restart.

### Add music uploads to the dashboard

**If you open HA over local HTTP**, add this as another Manual card, replacing
the address with your ESP32's IP:

```yaml
type: iframe
title: Upload music
url: http://10.0.88.67/#storage
aspect_ratio: "140%"
```

It embeds the existing uploader. Choose SD card or ESP32 storage, then drag/drop
or select files. This uploads to the ESP32's storage, not HA's media directory.

**If you open HA over HTTPS or Home Assistant Cloud**, use a button instead:

```yaml
type: button
name: Upload music
icon: mdi:upload
tap_action:
  action: url
  url_path: http://10.0.88.67/#storage
```

An HTTPS dashboard cannot embed the ESP32's HTTP page because of browser mixed
content restrictions. The button opens the uploader separately. For either form
of uploader, your phone/computer must be on the ESP32's network or a suitable
VPN; opening HA Cloud remotely does not make the private ESP32 address reachable.
HA's normal playback controls work through HA's own connection to the device.
See [Webpage card restrictions](https://www.home-assistant.io/dashboards/iframe/).

### Use HA actions or automations

For example, set 30% volume and switch to rain using an automation's action
sequence:

```yaml
- action: media_player.volume_set
  target:
    entity_id: media_player.esp32_audio
  data:
    volume_level: 0.30
- action: media_player.select_source
  target:
    entity_id: media_player.esp32_audio
  data:
    source: Rain
```

HA volume is **0.0–1.0**, whereas the ESP32 HTTP API uses **0–100**. Switching
from Music to Rain starts the generator; use Play if rain is already selected
but stopped. To play a particular uploaded file, use the following in HA's
Actions YAML editor:

```yaml
action: script.esp32_audio_play_file
data:
  media_content_id: "sd:002.mp3"
```

Use `flash:bedtime.mp3` for onboard audio. Local files must already exist. For a
stream, the updated package accepts a direct URL using the standard media action:

```yaml
action: media_player.play_media
target:
  entity_id: media_player.esp32_audio
data:
  media_content_id: "https://radio.example/live.mp3"
  media_content_type: music
```

Replace that placeholder with a real supported audio URL. This action saves it
as the last URL and starts Internet playback. To recall the already saved URL:

```yaml
action: media_player.select_source
target:
  entity_id: media_player.esp32_audio
data:
  source: Internet
```

The script `script.esp32_audio_play_file` also accepts a direct HTTP(S) audio URL
in `media_content_id`, despite its older name. This is URL playback, not a
text-to-speech service. The upload dashboard uses the ESP32's uploader rather
than a Home Assistant file-upload service.

## 9. HTTP API and scripted uploads

All examples below assume the example address; change it for your device.

| Method | Path | Purpose |
| --- | --- | --- |
| GET | `/api/status` | Current state, volume, track, position, readiness and diagnostics |
| GET | `/api/files?source=sd` | Root-level library; use `source=flash` for onboard music |
| POST | `/api/play` | Resume or start the selected source; Internet reconnects |
| POST | `/api/play?source=sd&file=002.mp3` | Play a named stored file |
| POST | `/api/pause`, `/api/stop` | Pause or stop |
| POST | `/api/next`, `/api/prev` | Next/previous music track |
| POST | `/api/volume?v=50` | Set 0–100% volume |
| POST | `/api/seek?seconds=90` | Seek music, within its duration and the 65,535 s limit |
| POST | `/api/mode?mode=rain` | Select rain; `mode=music` returns to stored music; `mode=internet` recalls the saved URL |
| GET | `/api/internet` | Remembered URL, favorites, revision and favorite limit |
| POST | `/api/internet/play` | Save and play form field `url`; omit it to recall the saved URL |
| POST | `/api/internet/favorite` | Save/update form fields `url` and optional `name`; also remembers the URL, without starting playback |
| POST | `/api/internet/unfavorite` | Remove favorite matching form field `url`; the last URL remains saved |
| POST | `/api/upload?source=sd` | Multipart file upload; use `source=flash` for onboard storage |
| POST | `/api/delete?source=sd&file=002.mp3` | Delete a stored file |
| GET | `/api/wifi` | Connection/SSID/IP/signal, setup hotspot and scan status; never includes passwords |
| POST | `/api/wifi/scan` | Start an asynchronous 2.4 GHz network scan; poll `/api/wifi` for results |
| POST | `/api/wifi/save` | Queue a connection test using form fields `ssid`, `password`, and `open=0` (protected) or `open=1` (no password) |
| POST | `/api/wifi/close` | Queue closing the setup hotspot, only when connected to a router |

Wi-Fi save requests must send credentials in the **POST body**, not the URL.
A 202 response means a test was queued; `/api/wifi` reports the result and whether
a profile has been saved. The saved password is never sent back to the client.
Scans and overlapping connection tests are excluded while busy, and Wi-Fi changes
are rejected during file uploads. Captive-portal DNS is active only while the setup
hotspot is enabled; `/wifi` always provides a manual setup address.

Example status and volume requests:

```sh
curl 'http://10.0.88.67/api/status'
curl -X POST 'http://10.0.88.67/api/volume?v=30'
```

Play a URL and save a favorite with URL-encoded form fields. Replace the example
station URL with a real direct stream; `--data-urlencode` preserves query strings
containing `&` and other special characters:

```sh
curl --fail-with-body 'http://10.0.88.67/api/internet/play' \
  --data-urlencode 'url=https://radio.example/live.mp3'
curl --fail-with-body 'http://10.0.88.67/api/internet/favorite' \
  --data-urlencode 'name=My radio station' \
  --data-urlencode 'url=https://radio.example/live.mp3'
curl 'http://10.0.88.67/api/internet'
curl -X POST 'http://10.0.88.67/api/mode?mode=internet'
```

Favorite changes and play commands return 202 when **queued**, not when confirmed
saved/connected. Read `/api/status` for a playback or save error and
`/api/internet` for the resulting saved settings.

Upload one or more files with multipart field **`files`**:

```sh
curl --fail-with-body 'http://10.0.88.67/api/upload?source=sd' \
  -F 'files=@/path/to/first.mp3' \
  -F 'files=@/path/to/second.mp3'
```

Quote filenames/URLs in your shell; URL-encode query values containing spaces or
special characters. Let curl generate the multipart Content-Type boundary.
Control commands normally return **202 Accepted**, meaning queued; inspect status
to confirm the resulting state. Successful uploads return **200** and `Upload
complete`. An upload, unavailable audio, bad filename or busy controls can cause
an error response; read its body for the reason.

The device serves local HTTP without user authentication or TLS. Use it on your
trusted network; do not port-forward it to the public internet. This is also why
the HTTPS HA dashboard uses an external upload link rather than an HTTP iframe.

## 10. Troubleshooting

| Symptom | What to check |
| --- | --- |
| Sketch too big / approximately 160% of storage | Select **16M Flash (3MB APP/9.9MB FATFS)**, not the default 1.3 MB app partition; then compile again. |
| Compile asks for OPI PSRAM | Select ESP32S3 Dev Module and **OPI PSRAM**; this is independent of QIO flash mode. |
| Missing Audio.h or volume API | Confirm the selected library is ESP32-audioI2S **4.0.1**, with no competing Audio library. |
| No music listed | FAT32, correct SPI wiring, files directly at the root, supported filename/format. Refresh the browser; for files copied directly onto a removed card, reboot to rescan the library. |
| Web UI works but no audio | Device & storage must show audio ready. Check volume/mute, amplifier 5 V and GND, SD/EN to 3V3, BCLK4/LRC5/DIN6, and speaker across the two output terminals. GAIN can float. Test one known-good MP3. |
| ESP32 storage unavailable | Check FATFS partition selection. Initialize storage only if existing onboard files may be erased. It is not needed for rain or normal repeated boot. |
| Internet button absent in ESP32 UI | Confirm firmware **simple-player-v2.5**, all four project headers, and refresh the browser after flashing. |
| Internet source skipped by GPIO2 | Save a URL using Save & play or Favorite first. The web Internet button is available before a URL is saved. |
| Internet URL saved but silent | Confirm router connection and access to the host, a direct supported audio URL, volume/audio readiness, and the displayed error. A station website, podcast RSS feed or subscription-service share page is not the audio URL. Press Play to retry after correcting the problem. |
| Favorite not added | Check the 10-station limit, 512-character URL and 64-byte name limits. Watch the UI message for NVS save failures; previous saved settings are retained if a write fails. |
| Internet missing from HA | Install the current **package and cards**, check configuration, fully restart HA, and inspect the entity's `source_list`; remove a card filter that excludes Internet. |
| No setup hotspot | With a working saved network, use its router IP and Wi-Fi settings. For forced setup, hold GPIO2 while powering on or pressing RESET/EN. If a saved network is unavailable, allow about 15 seconds for fallback. |
| First v2.5 flash does not join the previous network | Configure once through `ESP32-Audio` → `http://192.168.4.1/wifi`; old hardcoded credentials are not imported. |
| Wi-Fi test fails | Check the 2.4 GHz SSID, password and significant spaces; the old saved profile remains intact. Rejoin the setup hotspot and try again. |
| Wi-Fi test succeeds but page goes offline | Use the new network IP shown by the page/Serial, and reconnect your phone to the router or setup hotspot. The hotspot normally closes 30 seconds after a successful save. Update HA's reserved device IP if it changed. |
| Wi-Fi connected but settings did not save | Re-enter the password and retry Test & save. The previous saved profile is retained; formatting onboard audio does not fix NVS. |
| Hostname does not resolve | Use the printed IP address. mDNS depends on your network/client; a DHCP reservation avoids changing HA addresses. |
| Works on USB but not on external power; needs RESET at boot | Measure power at the ESP32 and amplifier, check split breadboard rails/common ground, and check for a slowly rising supply. A reset after power settles is diagnostic, not the intended operating procedure. |
| Speaker connected or loud changes cause resets, Wi-Fi loss or frozen controls | Check actual voltage at the board under load, amplifier current path and contacts. Lower volume, improve power wiring and add local decoupling if needed. A high current-limit setting does not rule out voltage drops. |
| Button misses presses | Verify a normally-open switch between the correct GPIO and GND, with the correct contact pair and no remaining potentiometer connections. Watch the UI's button count; a held press counts once. |
| HA shows scripts but no media player | Check configuration/logs, then do a **full HA restart**. Reloading YAML alone is insufficient for the first Universal Media Player setup. |
| HA says entity not found | Verify the actual IDs in States, package path/loading, ESP32 IP, and logs under Settings → System → Logs. |
| HA reports media_player invalid under template | Use the supplied Universal package; remove the earlier template-media-player configuration. |
| Unknown type vertical-stack | Add it as a **Manual dashboard card**, not a view/section; or add the separate cards in section 8. |
| HA upload panel is blank/blocked | HTTPS cannot embed HTTP. Use the upload button; check that the browser can reach the ESP32 on the LAN/VPN. |

### PSRAM reports zero or playback fails at initialization

On N16R8, the final memory diagnostics should show usable 8 MB PSRAM and audio
readiness. This firmware tests a 64 KiB allocation before initializing music.
If that fails, playback is disabled while web diagnostics/uploads remain usable.

1. Confirm the physical module is an N16R8, the board/core settings match this
   guide, and PSRAM is set to **OPI**.
2. Check the final `[MEMORY]` and `[AUDIO]` output, not just the first startup line.
   A raw IDF heap count alone is insufficient; the audio library must be able to
   use Arduino's PSRAM allocator.
3. Perform a **clean rebuild**. In the original failure, Arduino reused a cached
   core compiled without working PSRAM even though OPI was selected. Enable
   verbose compilation output, find that sketch's temporary build/cache folder,
   close the IDE, remove only that generated cache, then reopen, reselect the
   settings, compile and upload. With Arduino CLI, `compile --clean` is the clean
   build option; it still needs the same board options as the IDE.
4. Do not delete sketch/source files, format onboard audio, or erase all flash
   as a remedy for a compiler-cache problem. If it still fails, collect the full
   boot log, board markings, core/library versions and Tools settings.

### Bluetooth and phone music

ESP32-S3 supports BLE, but neither Classic Bluetooth/A2DP nor LE Audio. BLE alone
does not make it a phone music speaker, and this firmware has no Bluetooth audio
mode. Use the web uploader to put audio on the device. Bluetooth audio would
require different hardware or an external receiver with a compatible audio path;
an analog receiver cannot plug directly into the MAX98357A's digital I2S input.
See [Espressif's Bluetooth audio hardware comparison](https://docs.espressif.com/projects/esp-adf/en/latest/solution-center/bluetooth-audio.html).

## 11. Final checks and future updates

Before moving the build into an enclosure:

1. Play a known-good SD track, pause/resume, seek, and try Next/Previous. Let it
   finish to confirm automatic next-track playback.
2. Set 50% in the web UI and press the volume button: expect 70%, 90%, 100%, mute.
   Check short taps, held presses and repeated changes with the speaker connected.
3. Upload a small file to ESP32 storage and play it. Check that an upload restores
   an already playing or paused track afterward.
4. Switch repeatedly between Music and Rain, including from a paused track.
   Listen to rain beyond two minutes to confirm no former 60-second skip.
5. Power off before removing the SD card. Reboot and verify onboard music and rain
   still work without it. Reinsert the card only with power off.
6. Test Wi-Fi setup, a failed replacement password, reboot with saved credentials,
   and holding GPIO2 during power-on for recovery. Confirm music/favorites survive.
   Test a fresh start on the final power supply, without pressing RESET. Confirm
   Wi-Fi, volume and audio remain responsive at the loudest level you intend to use.
7. Save a real Internet stream, add/rename a favorite, and use its quick Play
   button. Check Pause/Play and GPIO2's Music → Rain → Internet cycle. Confirm
   stored music restores after leaving Internet.
8. Power-cycle the player, select Internet, and verify the remembered URL and
   favorites remain. It should boot in Music/stopped, rather than start the stream
   automatically. Remove a favorite and verify the last URL remains available.
9. If using HA, test all three sources, volume, stored-music seek, URL playback,
   and the appropriate uploader from the actual phone/browser you plan to use.

For firmware updates, retain the same board/partition settings and keep copies
of your music. Playback position, chosen mode and volume are session state, not
saved preferences. The last Internet URL and favorites are saved separately in
NVS and survive normal updates; full-chip erasure clears them. Wi-Fi credentials
are also stored in NVS after a successful setup test and are no longer compiled
into the firmware.

When publishing a copy, include the `.ino`, all four project headers, this README,
and the `home_assistant` YAML files. Tests are useful to retain. Exclude generated
build outputs and local backups, and remove real credentials from tracked source
before committing. Old local `.bak` sketch copies may still contain credentials
from the earlier hardcoded version; keep those backups out of the repository.
The README contains placeholders, not your network password.

### Optional development checks

These host checks require Python 3, a C++ compiler, and Chromium/Chrome for the
browser test; run them from the sketch directory if the `tests` folder is present:

```sh
g++ -std=c++11 -Wall -Wextra -Werror tests/test_controls.cpp -o /tmp/simple_player_controls
/tmp/simple_player_controls
python3 tests/test_commands.py
python3 tests/test_continuous_rain.py
python3 tests/test_audio_init.py
python3 tests/test_storage.py
python3 tests/test_internet_settings.py
python3 tests/test_wifi_setup.py
python3 tests/test_wifi_api.py
python3 tests/test_web_ui.py
```

The checks simulate controls, storage, Internet settings and browser behavior,
including persistence, failed connections, favorite limits, source switching,
Wi-Fi credential rollback, asynchronous scanning, and password-free status data. They do not replace
listening tests or measurements of the real power, SD and speaker wiring. The
music library retains I2S0; `continuous_rain.h` uses I2S1 and switches the existing
GPIO4/5/6 output routing while music is stopped. These hardware-specific details
are why the documented target and library versions matter.
