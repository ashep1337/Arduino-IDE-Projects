/*
 * ESP32-S3 SD / onboard audio player and rain sound machine.
 * Based on the user's working esp32s3_sd_audio_player sketch.
 * Keep the installed ESP32-audioI2S 4.0.1 library (no vendored replacement).
 * PCB GPIO assignments are in pcb_pins.h; not compatible with breadboard wiring.
 * SD: CS=4 MOSI=5 CLK=6 MISO=7. MAX98357A: BCLK=8 LRC=9 DIN=10 EN=11.
 * GPIO15 volume; GPIO13 Music / Rain / Internet; GPIO14 next track.
 * The PCB fixes amplifier gain at 12 dB. Software downmixes decoded stereo.
 * Internet URL and up to 10 station favorites persist in NVS settings.
 * Web UI: select Internet, enter a direct http(s) audio URL, then Save & play.
 * Favorite saves the URL plus an optional name; use the list's Play/Remove buttons.
 * Selecting Internet recalls the saved URL; boot itself stays stopped in Music.
 * Live Internet pause disconnects; Play reconnects. Internet seeking is disabled.
 * POST /api/internet/play: form url (512 chars max); omission recalls saved URL.
 * GET /api/internet: remembered URL and favorites; POST /api/internet/favorite
 * accepts form url/name, and POST /api/internet/unfavorite accepts form url.
 * NVS station settings survive normal flashes and onboard audio formatting;
 * full-chip erase clears them. No new wiring or filesystem initialization needed.
 * Wi-Fi: join ESP32-Audio (setup password 12345678), open http://192.168.4.1/wifi,
 * and save/test your network. Hold MODE while powering on to force setup.
 * Router credentials are saved only after a successful test; no hardcoded SSID/password.
 * Tools: ESP32S3 Dev Module; QIO 80MHz; 16MB flash; OPI PSRAM;
 * 16M Flash (3MB APP/9.9MB FATFS); USB CDC enabled; erase-all disabled.
 * ESP32-S3 does not support phone Bluetooth audio (A2DP or LE Audio).
 */
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <SPI.h>
#include <FS.h>
#include <SD.h>
#include <FFat.h>
#include <Audio.h>
#include <Preferences.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <esp_psram.h>
#include <esp_arduino_version.h>
#if !defined(BOARD_HAS_PSRAM) || !defined(CONFIG_SPIRAM_MODE_OCT)
#error "Select ESP32S3 Dev Module and Tools > PSRAM > OPI PSRAM, then compile again."
#endif
#include <vector>
#include <algorithm>
#include <atomic>
#include "player_controls.h"
#include "continuous_rain.h"
#include "internet_presets.h"
#include "wifi_setup.h"
#include "pcb_pins.h"

enum PlayState : uint8_t { ST_STOPPED,
                           ST_PLAYING,
                           ST_PAUSED };
enum PlayerMode : uint8_t { MODE_MUSIC,
                            MODE_RAIN,
                            MODE_INTERNET };
enum StorageSource : uint8_t { SOURCE_SD,
                               SOURCE_FLASH };
enum CmdType : uint8_t {
  C_PLAY,
  C_PAUSE,
  C_STOP,
  C_NEXT,
  C_PREV,
  C_DELETE,
  C_VOLUME,
  C_VOLUME_STEP,
  C_SEEK,
  C_MODE,
  C_MODE_TOGGLE,
  C_UPLOAD_BEGIN,
  C_FLASH_INIT,
  C_INTERNET_PLAY,
  C_FAVORITE_SAVE,
  C_FAVORITE_DELETE
};
struct Cmd {
  CmdType type;
  StorageSource source;
  int value;
  char arg[513];
  char name[65];
};
struct TrackInfo {
  String name;
  uint32_t size;
};
struct PlayerStatus {
  PlayState state = ST_STOPPED;
  PlayerMode mode = MODE_MUSIC;
  StorageSource source = SOURCE_SD;
  int volume = 40;
  uint32_t position = 0, duration = 0, revision = 0;
  uint32_t volumePresses = 0, modePresses = 0;
  bool sd = false, flash = false, rain = false, storageBusy = false;
  uint32_t flashTotal = 0, flashFree = 0, internetRevision = 0;
  bool connecting = false;
  String lastUrl, activeUrl;
  uint64_t rainFrames = 0;
  bool audioReady = false;
  uint32_t psramBytes = 0;
  String file, message, flashMessage, rainMessage, audioMessage;
};
struct SavedPlayback {
  PlayState state = ST_STOPPED;
  PlayerMode mode = MODE_MUSIC;
  StorageSource source = SOURCE_SD;
  String file, url;
  uint32_t position = 0;
};

// Network identity; router credentials are entered in the web UI and saved in NVS.
const char *AP_SSID = "ESP32-Audio";
const char *AP_PASS = "12345678";  // min. 8 characters

const char *MDNS_NAME = "esp32-audio";  // -> http://esp32-audio.local



constexpr const char *FIRMWARE = "simple-player-v2.5-pcb";
constexpr bool LOOP_PLAYLIST = true;
constexpr uint32_t SD_SPEED_HZ = 10000000;
constexpr size_t MAX_UPLOAD_BYTES = 512u * 1024u * 1024u;

Audio audio(0);             // I2S0 stays initialized for music.
ContinuousRain rainOutput;  // I2S1; only the audio-control task switches output pins.
WebServer server(80);
PlayerWiFi networkSetup;  // Access only from setup()/loop()/HTTP handlers.
SPIClass sdSPI(FSPI);
SemaphoreHandle_t stateMutex, uploadAck;
QueueHandle_t cmdQueue;
PlayerStatus player, published;  // player is owned by audioTask; HTTP reads published.
std::vector<TrackInfo> sdTracks, flashTracks;
SavedPlayback musicMemory, uploadMemory;
InternetPresets internetSettings;  // Owned by the audio task after setup.
String publishedInternetJson;      // Protected by stateMutex, like published status.
std::atomic<bool> uploadRequested{ false }, uploadOwned{ false };
std::atomic<uint32_t> volumePresses{ 0 }, modePresses{ 0 };
uint32_t playStartMs = 0, positionHoldUntil = 0;

static fs::FS &storageFS(StorageSource source) {
  return source == SOURCE_FLASH ? static_cast<fs::FS &>(FFat) : static_cast<fs::FS &>(SD);
}
static bool storageReady(StorageSource source) {
  return source == SOURCE_FLASH ? player.flash : player.sd;
}
static PlayerStatus getStatus() {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  PlayerStatus result = published;
  xSemaphoreGive(stateMutex);
  return result;
}
static void publishStatus() {
  player.storageBusy = uploadOwned.load();
  player.rainFrames = rainOutput.framesWritten();
  player.volumePresses = volumePresses.load();
  player.modePresses = modePresses.load();
  if (player.flash && !uploadOwned) {
    player.flashTotal = FFat.totalBytes();
    player.flashFree = FFat.freeBytes();
  }
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  published = player;
  xSemaphoreGive(stateMutex);
}
static bool sendCmd(CmdType type, const String &arg = "", int value = 0, StorageSource source = SOURCE_SD, const String &name = "") {
  Cmd command{};
  command.type = type;
  command.source = source;
  command.value = value;
  if (arg.length() >= sizeof(command.arg) || name.length() >= sizeof(command.name)) return false;
  strlcpy(command.arg, arg.c_str(), sizeof(command.arg));
  strlcpy(command.name, name.c_str(), sizeof(command.name));
  return xQueueSend(cmdQueue, &command, 0) == pdTRUE;
}
static bool isAudioFile(const String &name) {
  String lower = name;
  lower.toLowerCase();
  return lower.endsWith(".mp3") || lower.endsWith(".wav") || lower.endsWith(".aac") || lower.endsWith(".m4a") || lower.endsWith(".flac") || lower.endsWith(".ogg") || lower.endsWith(".opus");
}
static bool validName(const String &name) {
  return name.length() && name.length() < 150 && !name.startsWith(".") && !name.startsWith("__") && name.indexOf('/') < 0 && name.indexOf('\\') < 0 && name.indexOf("..") < 0 && isAudioFile(name);
}
static String sanitizeName(String name) {
  int slash = max(name.lastIndexOf('/'), name.lastIndexOf('\\'));
  if (slash >= 0) name = name.substring(slash + 1);
  String result;
  result.reserve(name.length());
  for (size_t i = 0; i < name.length(); ++i) {
    uint8_t c = name[i];
    result += c < 0x20 || c >= 0x7F || strchr("\\/:*?\"<>|", c) ? '_' : char(c);
  }
  result.trim();
  if (result.length() > 120) result = result.substring(result.length() - 120);
  return result;
}
static String jsonEsc(const String &text) {
  String result;
  result.reserve(text.length() + 8);
  for (size_t i = 0; i < text.length(); ++i) {
    char c = text[i];
    if (c == '"' || c == '\\') {
      result += '\\';
      result += c;
    } else result += uint8_t(c) < 0x20 ? ' ' : c;
  }
  return result;
}
// Build this snapshot only after settings change, never while HTTP reads it.
static void publishInternetSettings() {
  player.lastUrl = internetSettings.lastUrl().c_str();
  ++player.internetRevision;
  String json = "{\"lastUrl\":\"" + jsonEsc(player.lastUrl) + "\",\"revision\":" + String(player.internetRevision);
  json += ",\"maxFavorites\":" + String(unsigned(InternetPresets::maxFavorites)) + ",\"favorites\":[";
  bool first = true;
  for (const auto &station : internetSettings.favorites()) {
    if (!first) json += ',';
    first = false;
    json += "{\"name\":\"" + jsonEsc(station.name.c_str()) + "\",\"url\":\"" + jsonEsc(station.url.c_str()) + "\"}";
  }
  json += "]}";
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  publishedInternetJson = json;
  xSemaphoreGive(stateMutex);
}
static void loadInternetSettings() {
  Preferences settings;
  if (settings.begin("audio_radio", true)) {
    size_t size = settings.getBytesLength("presets");
    if (size && size <= InternetPresets::maxBytes) {
      std::vector<uint8_t> bytes(size);
      if (settings.getBytes("presets", bytes.data(), size) != size || !internetSettings.load(bytes.data(), size))
        player.message = "Saved Internet settings could not be read. Enter a URL to save new settings.";
    } else if (size) player.message = "Saved Internet settings have an unsupported size.";
    settings.end();
  }
  publishInternetSettings();
}
static bool storeInternetSettings(const InternetPresets &next) {
  const std::string bytes = next.serialize();
  if (bytes == internetSettings.serialize()) return true;  // No NVS wear from selecting the same URL.
  Preferences settings;
  bool okay = settings.begin("audio_radio", false);
  if (okay) {
    okay = settings.putBytes("presets", bytes.data(), bytes.size()) == bytes.size();
    settings.end();
  }
  if (!okay) {
    player.message = "Could not save Internet settings; previous saved settings retained.";
    return false;
  }
  internetSettings = next;
  publishInternetSettings();
  return true;
}
static bool rememberInternetUrl(const String &url) {
  InternetPresets next = internetSettings;
  if (!next.remember(url.c_str())) {
    player.message = "Enter an http:// or https:// audio URL, up to 512 characters.";
    return false;
  }
  return storeInternetSettings(next);
}
static void saveFavorite(const String &name, const String &url) {
  InternetPresets next = internetSettings;
  if (!next.favorite(name.c_str(), url.c_str())) {
    player.message = "Could not favorite this URL. Use a name up to 64 bytes and at most 10 stations.";
    return;
  }
  if (storeInternetSettings(next)) {
    if (player.mode == MODE_INTERNET && player.activeUrl == url) player.file = internetSettings.title(url.c_str()).c_str();
    player.message = "";
  }
}
static void deleteFavorite(const String &url) {
  InternetPresets next = internetSettings;
  if (!next.remove(url.c_str())) {
    player.message = "Favorite already removed.";
    return;
  }
  if (storeInternetSettings(next)) player.message = "";
}

static void scanTracks(StorageSource source, std::vector<TrackInfo> &tracks) {
  tracks.clear();
  if (!storageReady(source)) return;
  File root = storageFS(source).open("/");
  if (!root) return;
  for (File file = root.openNextFile(); file; file = root.openNextFile()) {
    String name = file.name();
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    if (!file.isDirectory() && validName(name)) tracks.push_back({ name, uint32_t(file.size()) });
    file.close();
  }
  root.close();
  std::sort(tracks.begin(), tracks.end(), [](const TrackInfo &a, const TrackInfo &b) {
    return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
  });
}
static std::vector<TrackInfo> getTracks(StorageSource source) {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  std::vector<TrackInfo> result = source == SOURCE_FLASH ? flashTracks : sdTracks;
  xSemaphoreGive(stateMutex);
  return result;
}
static void refreshLibraries() {
  std::vector<TrackInfo> card, onboard;
  scanTracks(SOURCE_SD, card);
  scanTracks(SOURCE_FLASH, onboard);
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  sdTracks.swap(card);
  flashTracks.swap(onboard);
  xSemaphoreGive(stateMutex);
  ++player.revision;
}

// Format automatically only when every byte of the onboard FAT partition is
// erased. An existing/unreadable filesystem requires the explicit UI action.
static bool flashPartitionBlank() {
  const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "ffat");
  if (!part) return false;
  uint8_t bytes[1024];
  for (size_t offset = 0; offset < part->size; offset += sizeof(bytes)) {
    size_t count = min(sizeof(bytes), size_t(part->size - offset));
    if (esp_partition_read(part, offset, bytes, count) != ESP_OK) return false;
    for (size_t i = 0; i < count; ++i)
      if (bytes[i] != 0xFF) return false;
    if (!(offset & 0xFFFF)) delay(1);
  }
  return true;
}
static bool mountFlashStorage() {
  const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "ffat");
  if (!part) {
    player.flashMessage = "No onboard FAT partition. Select 16M Flash (3MB APP/9.9MB FATFS), then upload again.";
    Serial.println(player.flashMessage);
    return false;
  }
  // Check BEFORE mounting: wear-levelling initialization can write metadata
  // even if the FAT filesystem mount subsequently fails.
  const bool blank = flashPartitionBlank();
  const bool mounted = FFat.begin(blank);
  player.flashMessage = mounted ? "Onboard filesystem mounted."
                                : "Onboard filesystem could not mount. Initialize ESP32 storage only if onboard files may be erased.";
  Serial.printf("[FLASH] Partition %u bytes; blank before mount=%s; mounted=%s\n",
                unsigned(part->size), blank ? "yes" : "no", mounted ? "yes" : "no");
  Serial.println(player.flashMessage);
  return mounted;
}
// Only generated legacy files are removed; uploaded audio is never touched.
static void removeLegacyRain() {
  if (player.flash) {
    FFat.remove("/__rain.wav");
    FFat.remove("/.rain.tmp");
  }
}

struct LoopCaller {
  template<typename T> static auto call(T &a, int) -> decltype(a.loop(), void()) {
    a.loop();
  }
  template<typename T> static void call(T &, long) {}
};
static void setAmplifierEnabled(bool enabled) {
  // Called only by setup/the audio-control task, never from the HTTP task.
  digitalWrite(AMP_ENABLE, enabled ? HIGH : LOW);
}
static void updateAmplifier() {
  // Run AFTER servicing I2S. Rain's first block must reach DMA before enabling.
  const bool outputReady = player.mode == MODE_RAIN
      ? rainOutput.active() && rainOutput.framesWritten() > 0
      : player.audioReady && audio.isRunning();
  setAmplifierEnabled(player.audioReady && player.state == ST_PLAYING &&
      player.volume > 0 && !uploadOwned && !player.connecting && outputReady);
}
static void audioLoop() {
  if (rainOutput.active()) {
    if (!rainOutput.render()) {
      int error = rainOutput.lastError();
      setAmplifierEnabled(false);
      rainOutput.stop();
      player.state = ST_STOPPED;
      player.message = "Rain audio output failed. Switch to Music and retry Rain; see Serial.";
      Serial.printf("[RAIN] I2S write failed: %d\n", error);
    }
  }
  // The stopped music library only drains its diagnostic event queue here.
  if (player.audioReady) LoopCaller::call(audio, 0);
}
static bool initializeAudio() {
  // setPinout() needs Arduino's PSRAM allocator, not merely IDF's raw heap.
  bool initialized = psramInit();
  player.psramBytes = ESP.getPsramSize();
  Serial.printf("[MEMORY] Core=%s; Arduino PSRAM=%s; total=%u; IDF initialized=%s; physical=%u; raw free=%u\n",
                ESP_ARDUINO_VERSION_STR, psramFound() ? "yes" : "no", unsigned(player.psramBytes),
                esp_psram_is_initialized() ? "yes" : "no", unsigned(esp_psram_get_size()),
                unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
  if (!initialized || !psramFound() || player.psramBytes < 2 * 1024 * 1024) {
    player.audioMessage = "PSRAM unavailable to the audio library. Use OPI PSRAM and a clean rebuild; see Serial MEMORY output.";
  } else {
    constexpr size_t probeWords = 16384;  // 64 KiB write/read test using the decoder's allocator.
    volatile uint32_t *probe = static_cast<uint32_t *>(ps_malloc(probeWords * sizeof(uint32_t)));
    bool okay = probe != nullptr;
    if (probe) {
      for (size_t i = 0; i < probeWords; ++i) probe[i] = uint32_t(i) ^ 0xA5C31F79u;
      for (size_t i = 0; i < probeWords; ++i)
        if (probe[i] != (uint32_t(i) ^ 0xA5C31F79u)) {
          okay = false;
          break;
        }
      free(const_cast<uint32_t *>(probe));
    }
    if (!okay) player.audioMessage = "PSRAM allocation/write/read test failed; playback is disabled.";
    else if (!audio.setPinout(I2S_BCLK, I2S_LRC, I2S_DOUT))
      player.audioMessage = "Audio/I2S initialization failed; playback is disabled. See Serial AUDIO output.";
    else {
      audio.forceMono(true);  // GPIO11 high selects MAX98357A's left channel.
      audio.setVolumeSteps(100);
      audio.setVolumeCurve(playerVolumeDb);
      audio.setVolume(player.volume);
      player.audioReady = true;
      player.audioMessage = "Audio ready; PSRAM allocation/write/read passed.";
    }
  }
  if (!player.audioReady) player.message = player.audioMessage;
  Serial.println("[AUDIO] " + player.audioMessage);
  return player.audioReady;
}
static SavedPlayback rememberPlayback() {
  SavedPlayback saved;
  saved.state = player.state;
  saved.mode = player.mode;
  saved.source = player.source;
  saved.file = player.file;
  saved.url = player.activeUrl;
  saved.position = player.position;
  return saved;
}
static bool startInternet(const String &url);
static void pausePlayback(bool paused) {
  if (paused) setAmplifierEnabled(false);
  if (player.mode == MODE_INTERNET) {
    if (paused) {
      audio.stopSong();
      player.connecting = false;
      player.state = ST_PAUSED;
    } else startInternet(player.activeUrl);
    return;  // Live radio resumes by reconnecting, never by pausing a closed decoder file.
  }
  if (player.mode == MODE_RAIN) rainOutput.setPaused(paused);
  else if (player.audioReady) audio.pauseResume();
  player.state = paused ? ST_PAUSED : ST_PLAYING;
}
static void closePlayback() {
  setAmplifierEnabled(false);  // Mute before stopping clocks or changing routing.
  rainOutput.stop();  // Restores output routing to the initialized music/Internet channel.
  if (player.mode != MODE_RAIN && player.audioReady) {
    if (player.mode == MODE_MUSIC && player.state == ST_PAUSED) audio.pauseResume();
    audio.stopSong();
  }
  player.connecting = false;
  player.state = ST_STOPPED;
  player.position = player.duration = 0;
}
static bool startInternet(const String &url) {
  // Own the URL before closing playback: the caller can pass player.activeUrl.
  String target = url;
  if (!player.audioReady) {
    player.message = player.audioMessage;
    return false;
  }
  if (!InternetPresets::validUrl(target.c_str())) {
    player.message = "No saved Internet URL. Enter an audio stream URL below.";
    return false;
  }
  closePlayback();
  player.mode = MODE_INTERNET;
  player.activeUrl = target;
  player.file = internetSettings.title(target.c_str()).c_str();
  if (WiFi.status() != WL_CONNECTED) {
    player.message = "Internet playback needs a connection to your Wi-Fi router. Saved stations are retained.";
    return false;
  }
  player.connecting = true;
  player.message = "";
  publishStatus();
  bool opened = audio.connecttohost(target.c_str());
  if (!opened) {
    audio.stopSong();
    player.connecting = false;
    player.message = "Could not connect to this audio URL. Check the address/network and press Play to retry.";
    return false;
  }
  player.state = ST_PLAYING;
  playStartMs = millis();
  positionHoldUntil = millis() + 800;
  return true;
}

static bool startTrack(const String &name, StorageSource source, uint32_t seconds = 0) {
  if (!player.audioReady) {
    player.message = player.audioMessage;
    return false;
  }
  closePlayback();
  player.mode = MODE_MUSIC;
  player.source = source;
  player.file = name;
  player.activeUrl = "";
  if (!validName(name) || !storageReady(source)) {
    player.message = "Selected music storage is unavailable.";
    return false;
  }
  if (!audio.connecttoFS(storageFS(source), ("/" + name).c_str(), int32_t(seconds))) {
    player.message = "Could not open " + name;
    return false;
  }
  player.state = ST_PLAYING;
  player.position = seconds;
  playStartMs = millis();
  positionHoldUntil = millis() + 800;
  player.message = "";
  Serial.printf("Playing %s: %s\n", source == SOURCE_FLASH ? "ESP32" : "SD", name.c_str());
  return true;
}
static bool startRain() {
  if (!player.audioReady) {
    player.message = player.audioMessage;
    return false;
  }
  if (!player.rain) {
    player.message = player.rainMessage;
    return false;
  }
  closePlayback();
  if (!rainOutput.start(player.volume)) {
    player.message = "Could not start continuous rain output.";
    return false;
  }
  player.mode = MODE_RAIN;
  player.file = "Continuous rain";
  player.state = ST_PLAYING;
  playStartMs = millis();
  player.message = "";
  Serial.printf("[RAIN] Continuous generation started at %u Hz\n", unsigned(ContinuousRain::sampleRate));
  return true;
}
static void playRelative(int direction, bool natural) {
  if (player.mode != MODE_MUSIC) return;  // No playlist boundaries for rain or Internet audio.
  std::vector<TrackInfo> tracks = getTracks(player.source);
  if (tracks.empty()) {
    closePlayback();
    player.message = "No audio files in the selected library.";
    return;
  }
  int index = -1, count = tracks.size();
  for (int i = 0; i < count; ++i)
    if (tracks[i].name == player.file) {
      index = i;
      break;
    }
  int next = index < 0 ? (direction > 0 ? 0 : count - 1) : index + direction;
  if (natural && !LOOP_PLAYLIST && (next < 0 || next >= count)) {
    closePlayback();
    return;
  }
  for (int attempt = 0; attempt < count; ++attempt) {
    next = (next + count) % count;
    if (startTrack(tracks[next].name, player.source)) return;
    next += direction;
  }
  player.message = "Could not start any track in this library.";
}
static void restorePlayback(const SavedPlayback &saved) {
  if (saved.state == ST_STOPPED) {
    player.mode = saved.mode;
    player.source = saved.source;
    player.file = saved.file;
    player.activeUrl = saved.url;
    return;
  }
  if (saved.mode == MODE_INTERNET && saved.state == ST_PAUSED) {
    // Restoring a paused stream must not make a network request during upload recovery.
    player.mode = MODE_INTERNET;
    player.file = saved.file;
    player.activeUrl = saved.url;
    player.state = ST_PAUSED;
    player.connecting = false;
    return;
  }
  bool started = saved.mode == MODE_RAIN ? startRain() : saved.mode == MODE_INTERNET ? startInternet(saved.url)
                                                                                     : startTrack(saved.file, saved.source, saved.position);
  if (started && saved.state == ST_PAUSED) pausePlayback(true);
}
static void changeMode(PlayerMode mode) {
  if (mode == player.mode) {
    if (mode == MODE_INTERNET && player.state == ST_STOPPED && !internetSettings.lastUrl().empty())
      startInternet(internetSettings.lastUrl().c_str());
    return;
  }
  if (player.mode == MODE_MUSIC) musicMemory = rememberPlayback();
  if (mode == MODE_RAIN) startRain();
  else if (mode == MODE_INTERNET) {
    if (internetSettings.lastUrl().empty()) {
      closePlayback();
      player.mode = MODE_INTERNET;
      player.file = "";
      player.activeUrl = "";
      player.message = "Enter an audio stream URL below, then Save & play or Favorite.";
    } else startInternet(internetSettings.lastUrl().c_str());
  } else {
    closePlayback();
    player.mode = MODE_MUSIC;
    player.source = musicMemory.source;
    player.file = musicMemory.file;
    player.activeUrl = "";
    if (musicMemory.state != ST_STOPPED) restorePlayback(musicMemory);
    else if (musicMemory.file.length()) startTrack(musicMemory.file, musicMemory.source);
    else playRelative(+1, false);
  }
}
static void setVolumePercent(int value) {
  player.volume = constrain(value, 0, 100);
  if (player.volume == 0) setAmplifierEnabled(false);
  rainOutput.setVolume(player.volume);
  if (player.audioReady) audio.setVolume(player.volume);
}
static void handleCommand(const Cmd &command) {
  if (command.type == C_VOLUME) {
    setVolumePercent(command.value);
    return;
  }
  if (command.type == C_VOLUME_STEP) {
    setVolumePercent(nextVolumePercent(player.volume));
    return;
  }
  if (command.type == C_UPLOAD_BEGIN) {
    if (!uploadRequested || uploadOwned) return;
    uploadMemory = rememberPlayback();
    closePlayback();
    uploadOwned = true;
    publishStatus();
    xSemaphoreGive(uploadAck);
    return;
  }
  if (uploadRequested || uploadOwned) {
    player.message = "Finish the upload before changing playback.";
    return;
  }
  if (command.type == C_FAVORITE_SAVE) {
    saveFavorite(command.name, command.arg);
    return;
  }
  if (command.type == C_FAVORITE_DELETE) {
    deleteFavorite(command.arg);
    return;
  }
  if (!player.audioReady && command.type != C_DELETE && command.type != C_FLASH_INIT && command.type != C_STOP) {
    player.message = player.audioMessage;
    return;
  }
  switch (command.type) {
    case C_PLAY:
      if (command.arg[0]) startTrack(command.arg, command.source);
      else if (player.state == ST_PAUSED) pausePlayback(false);
      else if (player.state == ST_STOPPED) {
        if (player.mode == MODE_INTERNET) startInternet(internetSettings.lastUrl().c_str());
        else if (player.mode == MODE_RAIN) startRain();
        else if (player.file.length()) startTrack(player.file, player.source);
        else playRelative(+1, false);
      }
      break;
    case C_PAUSE:
      if (player.state == ST_PLAYING) pausePlayback(true);
      break;
    case C_STOP: closePlayback(); break;
    case C_NEXT: playRelative(+1, false); break;
    case C_PREV: playRelative(-1, false); break;
    case C_INTERNET_PLAY:
      {
        String url = command.arg[0] ? String(command.arg) : String(internetSettings.lastUrl().c_str());
        if (!rememberInternetUrl(url)) break;
        if (player.mode == MODE_MUSIC) musicMemory = rememberPlayback();
        startInternet(url);
        break;
      }
    case C_MODE: changeMode(static_cast<PlayerMode>(command.value)); break;
    case C_MODE_TOGGLE:
      changeMode(player.mode == MODE_MUSIC ? MODE_RAIN : player.mode == MODE_RAIN && !internetSettings.lastUrl().empty() ? MODE_INTERNET
                                                                                                                         : MODE_MUSIC);
      break;
    case C_SEEK:
      {
        if (player.mode != MODE_MUSIC || player.state == ST_STOPPED || !player.duration) {
          player.message = "Seeking is unavailable for this sound.";
          break;
        }
        uint32_t goal = constrain(command.value, 0, int(min(player.duration - 1, uint32_t(65535))));
        bool paused = player.state == ST_PAUSED;
        if (paused) audio.pauseResume();
        bool okay = audio.setAudioPlayTime(uint16_t(goal));
        if (okay) audioLoop();  // Apply the pending file position before pausing again.
        if (paused) audio.pauseResume();
        if (okay) {
          player.position = goal;
          positionHoldUntil = millis() + 800;
          player.message = "";
        } else player.message = "This file cannot seek yet, or its codec does not support seeking.";
        break;
      }
    case C_DELETE:
      if (validName(command.arg) && storageReady(command.source)) {
        if (player.mode == MODE_MUSIC && player.source == command.source && player.file == command.arg) {
          closePlayback();
          player.file = "";
        }
        if (!storageFS(command.source).remove(("/" + String(command.arg)).c_str())) player.message = "Could not delete the file.";
        refreshLibraries();
      }
      break;
    case C_FLASH_INIT:
      {
        SavedPlayback saved = rememberPlayback();
        closePlayback();
        player.message = "Initializing ESP32 storage...";
        publishStatus();
        FFat.end();
        player.flash = false;
        bool formatted = FFat.format();
        player.flash = FFat.begin(false);
        player.flashMessage = player.flash ? "Onboard filesystem mounted after initialization." : "Initialization failed; onboard filesystem did not mount. Check the partition scheme.";
        refreshLibraries();
        if (saved.mode != MODE_MUSIC || saved.source == SOURCE_SD) restorePlayback(saved);
        else {
          player.file = "";
          player.mode = MODE_MUSIC;
        }
        player.message = player.flash ? (formatted ? "ESP32 storage is ready." : "Storage mounted; formatting reported a warning.") : player.flashMessage;
        break;
      }
    default: break;
  }
}
static void updateInternetPlayback(uint32_t now) {
  if (uploadOwned || player.mode != MODE_INTERNET || player.state != ST_PLAYING) return;
  player.position = audio.getAudioCurrentTime();
  if (player.position) player.connecting = false;
  if ((!audio.isRunning() && now - playStartMs > 1500) || (player.connecting && now - playStartMs > 20000) || WiFi.status() != WL_CONNECTED) {
    closePlayback();
    player.message = "Internet playback ended or the connection failed. Press Play to reconnect to the saved URL.";
  }
}

static void audioTask(void *) {
  uint32_t lastInfo = 0, lastPosition = 0;
  for (;;) {
    if (uploadOwned && !uploadRequested) {
      uploadOwned = false;
      refreshLibraries();
      restorePlayback(uploadMemory);
      publishStatus();
    }
    Cmd command;
    for (unsigned count = 0; count < 16 && xQueueReceive(cmdQueue, &command, 0) == pdTRUE; ++count) handleCommand(command);
    if (!uploadOwned) audioLoop();
    uint32_t now = millis();
    if (!uploadOwned && player.mode == MODE_MUSIC && player.state == ST_PLAYING) {
      if (now - lastPosition > 250 && int32_t(now - positionHoldUntil) >= 0) {
        lastPosition = now;
        player.position = audio.getAudioCurrentTime();
        player.duration = audio.getAudioFileDuration();
      }
      if (!audio.isRunning() && now - playStartMs > 1500) playRelative(+1, true);
    }
    updateInternetPlayback(now);
    updateAmplifier();
    if (now - lastInfo > 150) {
      lastInfo = now;
      publishStatus();
    }
    vTaskDelay(1);
  }
}
static void buttonTask(void *) {
  ButtonDebounce volume, mode, next;
  volume.begin(digitalRead(BTN_VOLUME) == LOW, millis());
  mode.begin(digitalRead(BTN_MODE) == LOW, millis());
  next.begin(digitalRead(BTN_NEXT) == LOW, millis());
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    uint32_t now = millis();
    if (volume.update(digitalRead(BTN_VOLUME) == LOW, now) && sendCmd(C_VOLUME_STEP)) ++volumePresses;
    if (mode.update(digitalRead(BTN_MODE) == LOW, now) && sendCmd(C_MODE_TOGGLE)) ++modePresses;
    if (next.update(digitalRead(BTN_NEXT) == LOW, now)) sendCmd(C_NEXT);
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(2) ? pdMS_TO_TICKS(2) : 1);
  }
}

static const char INDEX_HTML[] PROGMEM = R"rawliteral(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32 Audio & Rain</title><style>

:root{--bg:#0f1115;--card:#181b22;--line:#262a33;--fg:#e8eaf0;--mut:#8b92a3;--acc:#4f9dff;--bad:#ff6b6b}
*{box-sizing:border-box}[hidden]{display:none!important}
body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.4 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{max-width:640px;margin:0 auto;padding:16px}
h1{font-size:18px;margin:8px 0 16px;font-weight:600}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;margin-bottom:14px}
.warn{border-color:var(--bad);color:var(--bad)}
#title{font-size:17px;font-weight:600;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
#state{color:var(--mut);font-size:12px;text-transform:uppercase;letter-spacing:.08em}
.bar{height:6px;background:var(--line);border-radius:3px;margin:14px 0 6px;overflow:hidden}
.bar>div{height:100%;width:0;background:var(--acc);transition:width .3s linear}
#time{color:var(--mut);font-size:12px;font-variant-numeric:tabular-nums}
.ctrl{display:flex;justify-content:center;align-items:center;gap:14px;margin:12px 0}
.ctrl button{background:var(--line);color:var(--fg);border:0;border-radius:50%;width:48px;height:48px;font-size:18px;cursor:pointer}
.ctrl button:hover{filter:brightness(1.25)}
.ctrl button.big{width:64px;height:64px;font-size:26px;background:var(--acc);color:#fff}
.vol{display:flex;align-items:center;gap:12px}
.vol input{flex:1;accent-color:var(--acc)}
#volv{width:44px;text-align:right;font-variant-numeric:tabular-nums;color:var(--mut)}
#drop{border:2px dashed var(--line);border-radius:12px;padding:22px;text-align:center;color:var(--mut);cursor:pointer;transition:.15s}
#drop.over{border-color:var(--acc);color:var(--fg);background:#4f9dff14}
#up{display:none;margin-top:12px}#up .bar{margin:6px 0}
ul{list-style:none;margin:0;padding:0}
li{display:flex;align-items:center;gap:10px;padding:10px 6px;border-bottom:1px solid var(--line)}
li:last-child{border:0}
li .name{flex:1;cursor:pointer;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
li .name:hover{color:var(--acc)}
li .size{color:var(--mut);font-size:12px}
li.on .name{color:var(--acc);font-weight:600}
li.on .name::before{content:"\25B6  "}
.del{background:none;border:0;color:var(--mut);cursor:pointer;font-size:15px}
.del:hover{color:var(--bad)}
.empty{color:var(--mut);justify-content:center}
h2{font-size:13px;color:var(--mut);text-transform:uppercase;letter-spacing:.08em;margin:0 0 8px;font-weight:600}

.row{display:flex;align-items:center;gap:10px;flex-wrap:wrap}.row>*{flex:1}
.mode button,.small,select{background:var(--line);color:var(--fg);border:1px solid var(--line);border-radius:9px;padding:10px;cursor:pointer;font:inherit}
.mode button.active{background:var(--acc);border-color:var(--acc);color:#fff}
button:disabled,input:disabled{opacity:.4;cursor:default}
#seek{width:100%;margin:18px 0 5px;accent-color:var(--acc);cursor:pointer}
.muted{color:var(--mut);font-size:12px}.between{display:flex;justify-content:space-between;gap:12px}
#notice{min-height:20px;color:var(--mut);font-size:13px;margin-top:12px}
#notice.error{color:var(--bad)}#source-label{color:var(--mut);font-size:12px;margin-top:4px}
.jump button{font-size:13px;width:56px;height:36px;border-radius:10px}
#storage{margin-bottom:10px}#refresh{flex:0 0 auto}
details{font-size:12px;color:var(--mut)}summary{cursor:pointer;margin-bottom:10px}
.danger{color:var(--bad)}.mode{margin-bottom:14px}
#internet-panel label{display:block;margin:10px 0 5px;color:var(--mut);font-size:13px}
#internet-panel input{width:100%;background:var(--bg);color:var(--fg);border:1px solid var(--line);border-radius:8px;padding:10px;font:inherit}
#internet-actions{margin:12px 0}#stations .station-name{flex:1;min-width:0;overflow-wrap:anywhere}
#stations .station-name small{display:block;color:var(--mut);font-size:11px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
#station-count{margin-top:14px}.mode button{min-width:100px}
#network input:not([type=checkbox]),#network select{width:100%;background:var(--bg);color:var(--fg);border:1px solid var(--line);border-radius:8px;padding:10px;font:inherit}
#network label{display:block;margin:10px 0 5px}#network a{color:var(--acc)}#wifi-message{white-space:pre-line;margin:12px 0}
#network .row{margin:10px 0}#wifi-toggle{font-size:12px}#network summary{font-size:15px;color:var(--fg)}
</style></head><body><main>
<div class="between"><h1>ESP32 Audio &amp; Rain</h1><button id="wifi-toggle" class="small" type="button">Wi-Fi settings</button></div>
<details id="network" class="card" open>
  <summary>Wi-Fi settings</summary>
  <div id="wifi-status">Loading network status…</div><div id="wifi-message" role="status" aria-live="polite"></div>
  <a id="wifi-link" target="_blank" rel="noopener noreferrer" hidden>Open player on your network</a>
  <p id="wifi-ap" class="muted"></p>
  <form id="wifi-form">
    <div class="row"><button id="wifi-scan" type="button" class="small">Scan networks</button><select id="wifi-networks" aria-label="Scanned networks"><option value="">Select a scanned network…</option></select></div>
    <label for="wifi-ssid">Wi-Fi network name (SSID)</label><input id="wifi-ssid" maxlength="32" autocomplete="off" spellcheck="false" required>
    <label for="wifi-password">Wi-Fi password</label><input id="wifi-password" type="password" minlength="8" maxlength="64" autocomplete="new-password" required>
    <label><input id="wifi-open" type="checkbox"> Open network (no password)</label>
    <div class="row"><button id="wifi-save" class="small" type="submit">Test &amp; save Wi-Fi</button><button id="wifi-close" class="small" type="button" disabled>Close setup hotspot</button></div>
  </form>
   <p class="muted">Use a 2.4 GHz network. Credentials are saved only after a successful connection. The setup hotspot stays available while testing. Hold MODE while powering on to force setup without erasing music or favorites.</p>
</details>
<div class="row mode" aria-label="Playback mode">
  <button id="music-mode" class="active" type="button">Music</button>
  <button id="rain-mode" type="button">Sound Machine · Rain</button>
  <button id="internet-mode" type="button">Internet</button>
</div>
<div id="sdwarn" class="card warn" hidden>SD card unavailable. ESP32 storage and onboard rain can still work.</div>
<div class="card">
  <div id="state">Connecting…</div><div id="title">Nothing selected</div><div id="source-label"></div>
  <input id="seek" type="range" min="0" max="1" step="1" value="0" disabled aria-label="Playback position">
  <div class="between muted"><span id="elapsed">0:00</span><span id="duration">0:00</span></div>
  <div class="ctrl">
    <button id="prev" title="Previous track" aria-label="Previous track">&#9198;</button>
    <button id="pp" class="big" title="Play / Pause" aria-label="Play or pause">&#9654;</button>
    <button id="stop" title="Stop" aria-label="Stop">&#9209;</button>
    <button id="next" title="Next track" aria-label="Next track">&#9197;</button>
  </div>
  <div class="ctrl jump"><button id="back" aria-label="Back 10 seconds">−10 s</button><button id="forward" aria-label="Forward 10 seconds">+10 s</button></div>
  <div class="vol"><span aria-hidden="true">&#128266;</span><input id="vol" type="range" min="0" max="100" value="40" aria-label="Volume"><span id="volv">40%</span></div>
  <div id="notice" role="status" aria-live="polite"></div>
</div>
<div id="internet-panel" class="card" hidden>
  <h2>Internet audio</h2>
  <p class="muted">Enter a direct audio stream or episode URL. Your last URL and favorites survive power-off. Website/share links may not be playable.</p>
  <form id="stream-form">
    <label for="stream-url">Stream URL</label>
    <input id="stream-url" type="url" maxlength="512" placeholder="https://example.com/live.mp3" autocomplete="off" spellcheck="false" required>
    <label for="station-name">Station name (optional)</label>
    <input id="station-name" type="text" maxlength="64" placeholder="My favorite station" autocomplete="off">
    <div id="internet-actions" class="row"><button id="stream-play" class="small" type="submit">Save &amp; play URL</button><button id="favorite-save" class="small" type="button">★ Favorite</button></div>
  </form>
  <p class="muted">Requires router/internet access. Pause disconnects; Play reconnects. Internet seeking is unavailable.</p>
  <h2 id="station-count">Favorite stations</h2><ul id="stations"></ul>
</div>
<div class="card">
  <h2>Music library &amp; upload destination</h2>
  <div class="row" id="storage"><select id="library-source" aria-label="Library storage"><option value="sd">SD card</option><option value="flash">ESP32 storage</option></select><button id="refresh" class="small">Refresh</button></div>
  <p id="space" class="muted"></p>
  <div id="drop" role="button" tabindex="0">Drag &amp; drop audio files here, or click to choose<input id="pick" type="file" multiple accept="audio/*,.mp3,.wav,.aac,.m4a,.flac,.ogg,.opus" hidden></div>
  <div id="up"><div id="upmsg" class="muted"></div><div class="bar"><div id="upfill"></div></div></div>
  <ul id="list"></ul>
</div>
<div class="card muted">
   <strong>PCB buttons</strong><br>VOLUME: +20%; 100% → mute. MODE: Music → Rain → Internet (skipped until a URL is saved). NEXT: next music track. LIGHT: reserved; ring output is held low.
  <p>Rain is generated continuously on the ESP32, with no recording or loop boundary. Other onboard audio appears in the ESP32 library above.</p>
  <details><summary>Device &amp; storage</summary><div id="device" style="white-space:pre-line"></div><p>ESP32-S3 supports Bluetooth LE, but cannot receive standard phone Bluetooth music.</p>
  <button id="init-flash" class="small danger">Initialize ESP32 storage…</button><p>This erases onboard audio files. SD files and the rain generator are unaffected.</p></details>
</div>
</main><script>
const $=selector=>document.querySelector(selector);
let st={state:'stopped',vol:40,pos:0,dur:0,file:'',mode:'music',source:'sd',sd:true,flash:false,rain:false,busy:false,revision:0};
let uploading=false,volDrag=false,seekDrag=false,volTimer=null,polling=false,libraryRevision=-1,libraryRequest=0;
let internetRevision=-1,urlDirty=false,stations=[],stationLimit=10;
let wifiInfo=null,wifiLoading=false,wifiSubmitting=false,wifiFormInitialized=false,wifiFirstRender=true;
let wifiRequestError="",wifiReadError="";
let wifiOpenedByUser=location.pathname==='/wifi'||location.hash==='#network';
const fmt=seconds=>{seconds=Math.max(0,Math.floor(Number(seconds)||0));return Math.floor(seconds/60)+':'+String(seconds%60).padStart(2,'0')};
const fmtSize=bytes=>bytes>=1048576?(bytes/1048576).toFixed(1)+' MB':Math.max(0,Math.round(bytes/1024))+' KB';
function notice(text,error=false){$('#notice').textContent=text||'';$('#notice').classList.toggle('error',error)}
async function request(path,options={}){
  const abort=new AbortController(),timer=setTimeout(()=>abort.abort(),8000);
  try{const response=await fetch(path,{...options,signal:abort.signal});if(!response.ok)throw Error(await response.text()||'Request failed');return await response.text()}
  finally{clearTimeout(timer)}
}
const api=async(path,data)=>{try{await request(path,{method:'POST',...(data?{body:new URLSearchParams(data)}:{})});notice('');setTimeout(poll,150);return true}catch(error){notice(error.name==='AbortError'?'Device did not respond. Try again.':error.message,true);return false}}
async function poll(){
  if(polling||uploading)return;polling=true;
  try{
    st=JSON.parse(await request('/api/status'));render();
    if(st.revision!==libraryRevision){libraryRevision=st.revision;loadFiles()}
    if(st.internetRevision!==internetRevision)await loadStations();
  }catch(error){$('#state').textContent='Offline';notice('Cannot reach the player. Check the Wi-Fi connection.',true)}finally{polling=false}
}
function render(){
  const rain=st.mode==='rain',internet=st.mode==='internet',busy=uploading||st.busy,audioReady=st.audioReady!==false;
  $('#title').textContent=rain?'Continuous rain':st.file||'Nothing selected';
  $('#state').textContent=(rain?'Sound Machine':internet?'Internet':'Music')+' · '+(st.connecting?'connecting…':st.state);
  $('#source-label').textContent=rain?'Live rain generator · no file or repeating loop':internet?'Online audio · '+(st.activeUrl||st.lastUrl||'Enter a URL below'):st.source==='flash'?'ESP32 storage':'SD card';
  $('#music-mode').classList.toggle('active',!rain&&!internet);$('#rain-mode').classList.toggle('active',rain);$('#internet-mode').classList.toggle('active',internet);
  $('#internet-panel').hidden=!internet;
  $('#music-mode').disabled=busy||!audioReady;$('#rain-mode').disabled=busy||!audioReady||!st.rain;$('#internet-mode').disabled=busy||!audioReady;
  $('#stream-play').disabled=busy||!audioReady;$('#favorite-save').disabled=busy;
  for(const button of document.querySelectorAll('#stations button'))button.disabled=busy||(button.dataset.play==='true'&&!audioReady);
  $('#pp').innerHTML=st.state==='playing'?'&#9208;':'&#9654;';
  for(const id of ['pp','prev','next','stop'])$('#'+id).disabled=busy||!audioReady;
  $('#prev').disabled=busy||!audioReady||rain||internet;$('#next').disabled=busy||!audioReady||rain||internet;
  const seekable=audioReady&&!busy&&!rain&&!internet&&st.dur>0&&st.state!=='stopped';
  $('#seek').disabled=!seekable;$('#back').disabled=!seekable;$('#forward').disabled=!seekable;
  if(!seekDrag){$('#seek').max=Math.max(1,Math.min(st.dur-1,65535));$('#seek').value=st.pos;$('#elapsed').textContent=fmt(st.pos)}
  $('#duration').textContent=rain?'Continuous rain':internet?'Internet audio':fmt(st.dur);
  if(!volDrag){$('#vol').value=st.vol;$('#volv').textContent=st.vol===0?'Mute':st.vol+'%'}
  $('#sdwarn').hidden=st.sd!==false;
  $('#library-source').disabled=uploading;$('#refresh').disabled=busy;$('#init-flash').disabled=busy;
  const source=$('#library-source').value,ready=source==='flash'?st.flash:st.sd;
  $('#drop').style.opacity=ready&&!busy?'1':'.45';$('#pick').disabled=!ready||busy;
  $('#space').textContent=source==='flash'?(st.flash?fmtSize(st.flashFree)+' free of '+fmtSize(st.flashTotal):'ESP32 storage unavailable. See Device & storage.'):'Files are stored at the root of the SD card.';
  $('#device').textContent=(st.firmware||'')+' · Volume presses: '+(st.volumePresses||0)+' · Mode presses: '+(st.modePresses||0);
  $('#device').textContent+='\nESP32 storage: '+(st.flash?'mounted':'unavailable')+'\n'+(st.flashMessage||'')+'\nOnboard rain: '+(st.rain?'ready':'unavailable')+'\n'+(st.rainMessage||'');
  $('#device').textContent+='\nAudio: '+(st.audioReady?'ready':'unavailable')+'\n'+(st.audioMessage||'')+'\nPSRAM: '+fmtSize(st.psramBytes||0);
  $('#device').textContent+='\nRain PCM frames: '+(st.rainFrames||0);
  if(st.message)notice(st.message,true);
  for(const item of document.querySelectorAll('#stations li[data-url]'))item.classList.toggle('on',internet&&item.dataset.url===st.activeUrl&&st.state!=='stopped');
  renderWiFi();
  mark();
}
function mark(){document.querySelectorAll('#list li[data-name]').forEach(li=>li.classList.toggle('on',st.mode==='music'&&li.dataset.source===st.source&&li.dataset.name===st.file&&st.state!=='stopped'))}
async function loadFiles(){
  const source=$('#library-source').value,id=++libraryRequest;
  try{
    const files=JSON.parse(await request('/api/files?source='+source));if(id!==libraryRequest||source!==$('#library-source').value)return;
    const list=$('#list');list.replaceChildren();
    if(!files.length){const item=document.createElement('li');item.className='empty';item.textContent='No audio files in this library yet.';list.append(item)}
    for(const file of files){
      const item=document.createElement('li');item.dataset.name=file.name;item.dataset.source=source;
      const name=document.createElement('button');name.className='name';name.style.cssText='background:none;border:0;color:inherit;text-align:left;font:inherit';name.textContent=file.name;
      name.onclick=()=>api('/api/play?source='+source+'&file='+encodeURIComponent(file.name));
      const size=document.createElement('span');size.className='size';size.textContent=fmtSize(file.size);
      const remove=document.createElement('button');remove.className='del';remove.textContent='✕';remove.title='Delete '+file.name;
      remove.onclick=async()=>{if(confirm('Delete '+file.name+' from '+(source==='flash'?'ESP32 storage':'the SD card')+'?'))await api('/api/delete?source='+source+'&file='+encodeURIComponent(file.name))};
      item.append(name,size,remove);list.append(item);
    }
    mark();
  }catch(error){notice('Could not load the library: '+error.message,true)}
}
async function loadStations(){
  const data=JSON.parse(await request('/api/internet'));
  stations=data.favorites;stationLimit=data.maxFavorites;internetRevision=data.revision;
  if(!urlDirty){$('#stream-url').value=data.lastUrl||'';const saved=stations.find(station=>station.url===data.lastUrl);$('#station-name').value=saved?saved.name:''}
  const list=$('#stations');list.replaceChildren();
  $('#station-count').textContent='Favorite stations · '+stations.length+'/'+stationLimit;
  if(!stations.length){const item=document.createElement('li');item.className='empty';item.textContent='No favorites yet. Enter a URL and choose Favorite.';list.append(item)}
  for(const station of stations){
    const item=document.createElement('li');item.dataset.url=station.url;
    const label=document.createElement('div');label.className='station-name';label.textContent=station.name;
    const url=document.createElement('small');url.textContent=station.url;label.append(url);
    const play=document.createElement('button');play.className='small';play.textContent='Play';play.dataset.play='true';
    play.onclick=async()=>{if(await api('/api/internet/play',{url:station.url})){urlDirty=false;$('#stream-url').value=station.url;$('#station-name').value=station.name}};
    const remove=document.createElement('button');remove.className='del';remove.textContent='✕';remove.title='Remove '+station.name;
    remove.onclick=()=>{if(confirm('Remove '+station.name+' from favorites?'))return api('/api/internet/unfavorite',{url:station.url})};
    item.append(label,play,remove);list.append(item);
  }
  render();
}
$('#stream-url').oninput=()=>urlDirty=true;$('#station-name').oninput=()=>urlDirty=true;
async function submitInternet(favorite){
  if(!$('#stream-form').reportValidity())return false;
  const url=$('#stream-url').value.trim(),name=$('#station-name').value.trim();
  const okay=await api(favorite?'/api/internet/favorite':'/api/internet/play',favorite?{url,name}:{url});
  if(okay){urlDirty=false;setTimeout(poll,200)}
  return okay;
}
$('#stream-form').onsubmit=event=>{event.preventDefault();return submitInternet(false)};
$('#favorite-save').onclick=()=>submitInternet(true);

function renderWiFi(){
  const info=wifiInfo;
  if(!info)return;
  const busy=wifiSubmitting||info.connecting||info.scanState==='running'||uploading||st.busy;
  if(wifiFirstRender){$('#network').open=wifiOpenedByUser||info.ap&&!info.connected;wifiFirstRender=false}
  if(info.ap&&!info.connected)$('#network').open=true;
  $('#wifi-status').textContent=info.connecting?'Connecting to '+info.targetSSID+'…':info.connected?'Connected to '+info.ssid+' · '+info.ip+' · '+info.rssi+' dBm':'Not connected to a router';
  $('#wifi-message').textContent=wifiRequestError||wifiReadError||info.message||'';
   $('#wifi-ap').textContent=info.ap?'Setup hotspot: '+info.apSSID+' · http://'+info.apIP+'/wifi':'Setup hotspot is off. Hold MODE at power-on to reopen it.';
  $('#wifi-link').hidden=!info.connected;
  if(info.connected)$('#wifi-link').href='http://'+info.ip+'/';
  for(const id of ['wifi-save','wifi-scan','wifi-ssid','wifi-open','wifi-networks'])$('#'+id).disabled=!!busy;
  $('#wifi-password').disabled=!!busy||$('#wifi-open').checked;
  $('#wifi-password').required=!$('#wifi-open').checked;
  $('#wifi-close').disabled=!!busy||!info.ap||!info.connected;
  $('#wifi-scan').textContent=info.scanState==='running'?'Scanning…':'Scan networks';
}
async function loadWiFi(){
  if(wifiLoading||uploading)return;wifiLoading=true;
  try{
    wifiInfo=JSON.parse(await request('/api/wifi'));wifiReadError='';
    if(!wifiFormInitialized){$('#wifi-ssid').value=wifiInfo.savedSSID||wifiInfo.ssid||'';wifiFormInitialized=true}
    const select=$('#wifi-networks'),selected=select.value;select.replaceChildren();
    const empty=document.createElement('option');empty.value='';empty.textContent='Select a scanned network…';select.append(empty);
    for(const network of wifiInfo.networks){const option=document.createElement('option');option.value=network.ssid;option.textContent=network.ssid+' · '+network.rssi+' dBm'+(network.secure?'':' · open');option.dataset.open=network.secure?'0':'1';select.append(option)}
    select.value=selected;renderWiFi();
  }catch(error){wifiReadError='Cannot read network status. Reconnect to the setup hotspot or use the player’s new network address.';$('#wifi-message').textContent=wifiReadError}
  finally{wifiLoading=false}
}
const wifiPost=async(path,data)=>{
  wifiSubmitting=true;wifiRequestError="";renderWiFi();
  try{
    await request(path,{method:'POST',...(data?{body:new URLSearchParams(data)}:{})});
    if(path==='/api/wifi/save')$('#wifi-password').value='';
    await loadWiFi();return true;
  }catch(error){wifiRequestError=error.name==='AbortError'?'Network address may have changed. Reconnect to the setup hotspot or your router.':error.message;return false}
  finally{wifiSubmitting=false;renderWiFi()}
};
$('#wifi-toggle').onclick=()=>{wifiOpenedByUser=true;$('#network').open=true;$('#network').scrollIntoView({behavior:'smooth'});loadWiFi()};
$('#wifi-ssid').oninput=()=>wifiFormInitialized=true;
$('#wifi-open').onchange=()=>renderWiFi();
$('#wifi-networks').onchange=()=>{
  const option=$('#wifi-networks').selectedOptions[0];if(!option||!option.value)return;
  $('#wifi-ssid').value=option.value;wifiFormInitialized=true;$('#wifi-open').checked=option.dataset.open==='1';renderWiFi();
};
$('#wifi-scan').onclick=()=>wifiPost('/api/wifi/scan');
$('#wifi-close').onclick=()=>wifiPost('/api/wifi/close');
$('#wifi-form').onsubmit=event=>{
  event.preventDefault();if(!$('#wifi-form').reportValidity())return;
  return wifiPost('/api/wifi/save',{ssid:$('#wifi-ssid').value,password:$('#wifi-open').checked?'':$('#wifi-password').value,open:$('#wifi-open').checked?'1':'0'});
};

$('#library-source').onchange=()=>{render();loadFiles()};$('#refresh').onclick=()=>{loadFiles();poll()};
$('#music-mode').onclick=()=>api('/api/mode?mode=music');$('#rain-mode').onclick=()=>api('/api/mode?mode=rain');
$('#internet-mode').onclick=()=>api('/api/mode?mode=internet');
$('#pp').onclick=()=>api(st.state==='playing'?'/api/pause':'/api/play');
$('#stop').onclick=()=>api('/api/stop');$('#next').onclick=()=>api('/api/next');$('#prev').onclick=()=>api('/api/prev');
$('#back').onclick=()=>api('/api/seek?seconds='+Math.max(0,st.pos-10));
$('#forward').onclick=()=>api('/api/seek?seconds='+Math.min(65535,Math.max(0,st.dur-1),st.pos+10));
const seek=$('#seek');
seek.onpointerdown=()=>seekDrag=true;
seek.oninput=()=>{seekDrag=true;$('#elapsed').textContent=fmt(seek.value)};
seek.onchange=async()=>{const target=Number(seek.value);try{await api('/api/seek?seconds='+target)}finally{seekDrag=false;setTimeout(poll,250)}};
seek.onpointercancel=()=>{seekDrag=false;render()};
const volume=$('#vol');
volume.onpointerdown=()=>volDrag=true;
volume.oninput=()=>{volDrag=true;$('#volv').textContent=volume.value==='0'?'Mute':volume.value+'%';clearTimeout(volTimer);const target=volume.value;volTimer=setTimeout(()=>{volTimer=null;api('/api/volume?v='+target)},100)};
volume.onchange=async()=>{clearTimeout(volTimer);volTimer=null;const target=volume.value;try{await api('/api/volume?v='+target)}finally{volDrag=false}};
volume.onpointercancel=()=>{clearTimeout(volTimer);volTimer=null;volDrag=false;render()};
$('#init-flash').onclick=()=>{if(confirm('Erase ALL audio stored on the ESP32? SD files and the continuous rain generator will remain.'))api('/api/flash/init?confirm=erase')};

const drop=$('#drop'),pick=$('#pick');
drop.onclick=()=>{if(!pick.disabled)pick.click()};drop.onkeydown=event=>{if(event.key==='Enter'||event.key===' '){event.preventDefault();drop.click()}};
pick.onchange=()=>{upload([...pick.files]);pick.value=''};
['dragenter','dragover'].forEach(event=>addEventListener(event,e=>{e.preventDefault();drop.classList.add('over')}));
['dragleave','drop'].forEach(event=>addEventListener(event,e=>{e.preventDefault();if(event==='drop'||e.target===document.documentElement)drop.classList.remove('over')}));
addEventListener('drop',event=>upload([...event.dataTransfer.files]));
function upload(files){
  files=files.filter(file=>file.size>0&&/\.(mp3|wav|aac|m4a|flac|ogg|opus)$/i.test(file.name));
  if(!files.length||uploading)return;
  const source=$('#library-source').value;
  if(!(source==='flash'?st.flash:st.sd)){notice('Selected storage is unavailable.',true);return}
  uploading=true;render();
  const body=new FormData();files.forEach(file=>body.append('files',file,file.name));
  const box=$('#up'),message=$('#upmsg'),fill=$('#upfill');box.style.display='block';fill.style.width='0';
  message.textContent='Uploading to '+(source==='flash'?'ESP32 storage':'SD card')+'…';
  const xhr=new XMLHttpRequest();xhr.open('POST','/api/upload?source='+source);xhr.timeout=600000;
  xhr.upload.onprogress=event=>{if(event.lengthComputable){const percent=event.loaded/event.total*100;fill.style.width=percent+'%';message.textContent='Uploading '+files.length+' file(s)… '+percent.toFixed(0)+'%'}};
  const done=okay=>{uploading=false;message.textContent=okay?'Upload complete':'Upload failed: '+(xhr.responseText||'connection error');render();setTimeout(()=>{libraryRevision=-1;poll();loadFiles()},300)};
  xhr.onload=()=>done(xhr.status===200);xhr.onerror=xhr.onabort=xhr.ontimeout=()=>done(false);xhr.send(body);
}
poll();setInterval(poll,1000);loadWiFi();setInterval(loadWiFi,2000);
</script></body></html>)rawliteral";


static void sendJson(const String &body, int code = 200) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", body);
}
static bool requestSource(StorageSource &source) {
  String text = server.arg("source");
  if (!text.length() || text == "sd") {
    source = SOURCE_SD;
    return true;
  }
  if (text == "flash") {
    source = SOURCE_FLASH;
    return true;
  }
  server.send(400, "text/plain", "Invalid storage source");
  return false;
}
static void handleStatus() {
  PlayerStatus s = getStatus();
  String json;
  json.reserve(640);
  json = "{\"firmware\":\"" + String(FIRMWARE) + "\",\"state\":\"" + (s.state == ST_PLAYING ? "playing" : s.state == ST_PAUSED ? "paused"
                                                                                                                               : "stopped");
  json += "\",\"mode\":\"" + String(s.mode == MODE_RAIN ? "rain" : s.mode == MODE_INTERNET ? "internet"
                                                                                           : "music")
          + "\",\"source\":\"" + (s.mode == MODE_INTERNET ? "internet" : s.source == SOURCE_FLASH ? "flash"
                                                                                                  : "sd");
  json += "\",\"file\":\"" + jsonEsc(s.file) + "\",\"message\":\"" + jsonEsc(s.message) + "\",\"vol\":" + String(s.volume);
  json += ",\"pos\":" + String(s.position) + ",\"dur\":" + String(s.duration) + ",\"revision\":" + String(s.revision);
  json += ",\"sd\":" + String(s.sd ? "true" : "false") + ",\"flash\":" + (s.flash ? "true" : "false") + ",\"rain\":" + (s.rain ? "true" : "false");
  json += ",\"busy\":" + String(s.storageBusy ? "true" : "false") + ",\"flashTotal\":" + String(s.flashTotal) + ",\"flashFree\":" + String(s.flashFree);
  json += ",\"volumePresses\":" + String(s.volumePresses) + ",\"modePresses\":" + String(s.modePresses) + "}";
  json.remove(json.length() - 1);
  json += ",\"internetRevision\":" + String(s.internetRevision) + ",\"lastUrl\":\"" + jsonEsc(s.lastUrl) + "\",\"activeUrl\":\"" + jsonEsc(s.activeUrl) + "\"";
  json += ",\"connecting\":" + String(s.connecting ? "true" : "false");
  json += ",\"rainFrames\":" + String(static_cast<unsigned long long>(s.rainFrames));
  json += ",\"audioReady\":" + String(s.audioReady ? "true" : "false") + ",\"psramBytes\":" + String(s.psramBytes) + ",\"audioMessage\":\"" + jsonEsc(s.audioMessage) + "\"";
  json += ",\"flashMessage\":\"" + jsonEsc(s.flashMessage) + "\",\"rainMessage\":\"" + jsonEsc(s.rainMessage) + "\"}";
  sendJson(json);
}
static void handleFiles() {
  StorageSource source;
  if (!requestSource(source)) return;
  auto tracks = getTracks(source);
  String json = "[";
  for (size_t i = 0; i < tracks.size(); ++i) {
    if (i) json += ',';
    json += "{\"name\":\"" + jsonEsc(tracks[i].name) + "\",\"size\":" + String(tracks[i].size) + "}";
  }
  sendJson(json + "]");
}
static void commandResponse(CmdType type, const String &arg = "", int value = 0, StorageSource source = SOURCE_SD, const String &name = "") {
  if (uploadRequested && type != C_VOLUME) {
    server.send(409, "text/plain", "Upload in progress");
    return;
  }
  PlayerStatus status = getStatus();
  if (!status.audioReady && type != C_VOLUME && type != C_DELETE && type != C_FLASH_INIT && type != C_STOP && type != C_FAVORITE_SAVE && type != C_FAVORITE_DELETE) {
    server.send(503, "text/plain", status.audioMessage);
    return;
  }
  if (!sendCmd(type, arg, value, source, name)) {
    server.send(503, "text/plain", "Controls busy; try again");
    return;
  }
  server.send(202, "text/plain", "Accepted");
}
static bool integerArg(const char *name, long &value) {
  String text = server.arg(name);
  char *end = nullptr;
  value = strtol(text.c_str(), &end, 10);
  if (!text.length() || end == text.c_str() || *end) {
    server.send(400, "text/plain", "Invalid numeric value");
    return false;
  }
  return true;
}
static void handlePlay() {
  StorageSource source;
  if (!requestSource(source)) return;
  String file = server.arg("file");
  if (file.length() && !validName(file)) {
    server.send(400, "text/plain", "Invalid audio filename");
    return;
  }
  commandResponse(C_PLAY, file, 0, source);
}
static void handleVolume() {
  long volume;
  if (!integerArg("v", volume)) return;
  if (volume < 0 || volume > 100) {
    server.send(400, "text/plain", "Volume must be 0 to 100");
    return;
  }
  commandResponse(C_VOLUME, "", volume);
}
static void handleSeek() {
  long seconds;
  if (!integerArg("seconds", seconds)) return;
  if (seconds < 0 || seconds > 65535) {
    server.send(400, "text/plain", "Seek range is 0 to 65535 seconds");
    return;
  }
  PlayerStatus status = getStatus();
  if (status.mode != MODE_MUSIC || status.state == ST_STOPPED || !status.duration) {
    server.send(409, "text/plain", "This sound cannot seek");
    return;
  }
  commandResponse(C_SEEK, "", seconds);
}
static void handleMode() {
  String mode = server.arg("mode");
  if (mode != "rain" && mode != "music" && mode != "internet") {
    server.send(400, "text/plain", "Invalid mode");
    return;
  }
  if (mode == "rain" && !getStatus().rain) {
    server.send(409, "text/plain", getStatus().rainMessage);
    return;
  }
  commandResponse(C_MODE, "", mode == "rain" ? MODE_RAIN : mode == "internet" ? MODE_INTERNET
                                                                              : MODE_MUSIC);
}
static void handleInternet() {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  String json = publishedInternetJson;
  xSemaphoreGive(stateMutex);
  sendJson(json);
}
static bool requestInternetUrl(String &url, bool allowSaved = false) {
  url = server.arg("url");
  url.trim();
  if (allowSaved && !url.length()) url = getStatus().lastUrl;
  if (!InternetPresets::validUrl(url.c_str())) {
    server.send(400, "text/plain", "Use a direct http:// or https:// audio URL, at most 512 characters; encode spaces and omit fragments/login credentials.");
    return false;
  }
  return true;
}
static void handleInternetPlay() {
  String url;
  if (!requestInternetUrl(url, true)) return;
  commandResponse(C_INTERNET_PLAY, url);
}
static void handleFavoriteSave() {
  String url;
  if (!requestInternetUrl(url)) return;
  String name = server.arg("name");
  name.trim();
  if (name.length() > InternetPresets::maxName) {
    server.send(400, "text/plain", "Station name must be at most 64 bytes");
    return;
  }
  for (size_t i = 0; i < name.length(); ++i)
    if (uint8_t(name[i]) < 32 || uint8_t(name[i]) == 127) {
      server.send(400, "text/plain", "Invalid station name");
      return;
    }
  commandResponse(C_FAVORITE_SAVE, url, 0, SOURCE_SD, name);
}
static void handleFavoriteDelete() {
  String url;
  if (!requestInternetUrl(url)) return;
  commandResponse(C_FAVORITE_DELETE, url);
}

static void handleDelete() {
  StorageSource source;
  if (!requestSource(source)) return;
  String file = server.arg("file");
  if (!validName(file)) {
    server.send(400, "text/plain", "Invalid audio filename");
    return;
  }
  commandResponse(C_DELETE, file, 0, source);
}

// Buffered uploads. Ownership is acknowledged after audio closes its file.
constexpr size_t UP_BUF_SZ = 32 * 1024;
File upFile;
uint8_t *upBuf = nullptr;
size_t upLen = 0, upReceived = 0;
bool uploadActive = false;
StorageSource uploadSource = SOURCE_SD;
String upError, upPath;
uint32_t uploadLastMs = 0;
static bool beginUpload() {
  if (uploadRequested.exchange(true)) return false;
  while (xSemaphoreTake(uploadAck, 0) == pdTRUE) {}
  if (!sendCmd(C_UPLOAD_BEGIN) || xSemaphoreTake(uploadAck, pdMS_TO_TICKS(3000)) != pdTRUE) {
    uploadRequested = false;
    return false;
  }
  return uploadOwned.load();
}
static void upFlush() {
  if (upFile && upLen && !upError.length() && upFile.write(upBuf, upLen) != upLen) upError = "Storage write failed (full?)";
  upLen = 0;
}
static void abortUpload() {
  upLen = 0;
  if (upFile) upFile.close();
  if (uploadActive && uploadOwned) storageFS(uploadSource).remove("/.upload.tmp");
  uploadActive = false;
  uploadRequested = false;
}
static String uniqueName(fs::FS &fs, const String &name) {
  if (!fs.exists(("/" + name).c_str())) return name;
  int dot = name.lastIndexOf('.');
  for (unsigned i = 2; i <= 999; ++i) {
    String result = name.substring(0, dot) + " (" + String(i) + ")" + name.substring(dot);
    if (!fs.exists(("/" + result).c_str())) return result;
  }
  return "";
}
static void handleUploadData() {
  HTTPUpload &part = server.upload();
  uploadLastMs = millis();
  if (part.status == UPLOAD_FILE_START) {
    if (!uploadActive) {
      upError = "";
      if (networkSetup.busy()) {
        upError = "Wait for Wi-Fi setup to finish before uploading";
        return;
      }
      if (!requestSource(uploadSource)) {
        upError = "Invalid storage source";
        return;
      }
      PlayerStatus status = getStatus();
      if (!(uploadSource == SOURCE_FLASH ? status.flash : status.sd)) {
        upError = "Selected storage unavailable";
        return;
      }
      if (!beginUpload()) {
        upError = "Player could not release storage; try again";
        return;
      }
      uploadActive = true;
      if (!upBuf) {
        upBuf = static_cast<uint8_t *>(ps_malloc(UP_BUF_SZ));
        if (!upBuf) upBuf = static_cast<uint8_t *>(malloc(UP_BUF_SZ));
      }
      if (!upBuf) {
        upError = "Not enough upload memory";
        return;
      }
    }
    upLen = upReceived = 0;
    if (upError.length()) return;
    String name = sanitizeName(part.filename);
    if (!validName(name)) {
      upError = "Unsupported or invalid audio filename";
      return;
    }
    fs::FS &fs = storageFS(uploadSource);
    name = uniqueName(fs, name);
    if (!name.length()) {
      upError = "Too many duplicate filenames";
      return;
    }
    upPath = "/" + name;
    fs.remove("/.upload.tmp");
    upFile = fs.open("/.upload.tmp", FILE_WRITE);
    if (!upFile) upError = "Could not create upload file";
  } else if (part.status == UPLOAD_FILE_WRITE) {
    if (!upFile || upError.length()) return;
    if (part.currentSize > MAX_UPLOAD_BYTES - upReceived) {
      upError = "File exceeds 512 MiB limit";
      return;
    }
    upReceived += part.currentSize;
    size_t offset = 0;
    while (offset < part.currentSize && !upError.length()) {
      size_t count = min(UP_BUF_SZ - upLen, size_t(part.currentSize - offset));
      memcpy(upBuf + upLen, part.buf + offset, count);
      upLen += count;
      offset += count;
      if (upLen == UP_BUF_SZ) upFlush();
    }
  } else if (part.status == UPLOAD_FILE_END) {
    upFlush();
    if (upFile) {
      upFile.flush();
      upFile.close();
    }
    if (!uploadActive) return;
    fs::FS &fs = storageFS(uploadSource);
    if (!upReceived || upReceived != part.totalSize) upError = "Empty or incomplete upload";
    if (!upError.length() && !fs.rename("/.upload.tmp", upPath.c_str())) upError = "Could not finalize upload";
    if (upError.length()) fs.remove("/.upload.tmp");
  } else if (part.status == UPLOAD_FILE_ABORTED) {
    upError = "Upload cancelled";
    abortUpload();
  }
}
static void handleUploadDone() {
  if (!uploadActive && !upError.length()) upError = "No audio file received";
  if (upFile) {
    upError = "Incomplete upload";
    abortUpload();
  }
  uploadActive = false;
  uploadRequested = false;
  server.send(upError.length() ? 400 : 200, "text/plain", upError.length() ? upError : "Upload complete");
}

// ---------------------- Setup / loop ----------------------
static void startWiFi(bool forceSetup) {
  networkSetup.begin(MDNS_NAME, AP_SSID, AP_PASS, forceSetup, millis());
}
static void serviceNetwork() {
  networkSetup.tick(millis());
  static bool mdns = false, reportedAP = false;
  static uint32_t lastMdnsTry = 0;
  static String reportedIP;
  if (!mdns && (networkSetup.apActive() || networkSetup.connected()) && millis() - lastMdnsTry > 1000) {
    lastMdnsTry = millis();
    mdns = MDNS.begin(MDNS_NAME);
  }
  if (networkSetup.apActive() && !reportedAP)
    Serial.printf("[WIFI] Setup hotspot: %s | open http://%s/wifi\n", AP_SSID, WiFi.softAPIP().toString().c_str());
  reportedAP = networkSetup.apActive();
  String ip = networkSetup.connected() ? WiFi.localIP().toString() : String("");
  if (ip.length() && ip != reportedIP) Serial.printf("[WIFI] Connected | open http://%s or http://%s.local\n", ip.c_str(), MDNS_NAME);
  reportedIP = ip;
}
static void handleWiFiStatus() {
  bool connected = networkSetup.connected();
  String state = networkSetup.busy() ? "connecting" : connected ? "connected"
                                                                : "setup";
  String json = "{\"state\":\"" + state + "\",\"connecting\":" + (networkSetup.busy() ? "true" : "false");
  json += ",\"connected\":" + String(connected ? "true" : "false") + ",\"saved\":" + (networkSetup.hasSaved() ? "true" : "false");
  json += ",\"ssid\":\"" + jsonEsc(connected ? WiFi.SSID() : String("")) + "\",\"savedSSID\":\"" + jsonEsc(networkSetup.savedSSID()) + "\"";
  json += ",\"targetSSID\":\"" + jsonEsc(networkSetup.targetSSID()) + "\",\"ip\":\"" + (connected ? WiFi.localIP().toString() : String("")) + "\"";
  json += ",\"rssi\":" + String(connected ? WiFi.RSSI() : 0) + ",\"ap\":" + (networkSetup.apActive() ? "true" : "false");
  json += ",\"apSSID\":\"" + jsonEsc(AP_SSID) + "\",\"apIP\":\"" + WiFi.softAPIP().toString() + "\"";
  json += ",\"message\":\"" + jsonEsc(networkSetup.message()) + "\"";
  int count = WiFi.scanComplete();
  String scanState = networkSetup.scanning() ? "running" : networkSetup.hasScan() && count == WIFI_SCAN_FAILED ? "failed"
                                                                                                               : "idle";
  json += ",\"scanState\":\"" + scanState + "\",\"networks\":[";
  bool first = true;
  for (int i = 0; i < count && i < 20; ++i) {
    String ssid = WiFi.SSID(i);
    if (!ssid.length()) continue;
    if (!first) json += ',';
    first = false;
    json += "{\"ssid\":\"" + jsonEsc(ssid) + "\",\"rssi\":" + String(WiFi.RSSI(i));
    json += ",\"secure\":" + String(WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "false" : "true") + "}";
  }
  sendJson(json + "]}");  // Never return the router password or setup password.
}
static void handleWiFiSave() {
  if (uploadRequested) {
    server.send(409, "text/plain", "Finish the upload before changing Wi-Fi");
    return;
  }
  if (networkSetup.busy() || networkSetup.scanning()) {
    server.send(409, "text/plain", "Wait for the connection test or scan to finish");
    return;
  }
  String ssid = server.arg("ssid"), password = server.arg("password");  // Preserve significant spaces.
  bool open = server.arg("open") == "1";
  if (open) password = "";
  const std::string ssidText(ssid.c_str(), ssid.length()), passwordText(password.c_str(), password.length());
  if ((!open && password.length() < 8) || !PlayerWiFi::Profile::valid(ssidText, passwordText)) {
    server.send(400, "text/plain", "SSID must be 1-32 bytes. Password must be 8-63 bytes or 64 hex digits; select Open network for no password.");
    return;
  }
  if (!networkSetup.request(ssidText, passwordText)) {
    server.send(503, "text/plain", networkSetup.message());
    return;
  }
  server.send(202, "text/plain", "Connection test queued. Keep the setup hotspot available while testing.");
}
static void handleWiFiScan() {
  if (uploadRequested || !networkSetup.startScan()) {
    server.send(409, "text/plain", "Finish the upload, scan or connection test first");
    return;
  }
  server.send(202, "text/plain", "Scanning for networks");
}
static void handleWiFiClose() {
  if (uploadRequested || !networkSetup.requestClose()) {
    server.send(409, "text/plain", "Connect to your router before closing setup");
    return;
  }
  server.send(202, "text/plain", "Setup hotspot will close. Open the router network address.");
}
static void servePlayer() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html", INDEX_HTML);
}
static void redirectWiFiSetup() {
  server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/wifi");
  server.send(302, "text/plain", "Open the Wi-Fi setup page");
}


void setup() {
  digitalWrite(AMP_ENABLE, LOW);
  pinMode(AMP_ENABLE, OUTPUT);  // Fail muted, including initialization failures.
  digitalWrite(LED_DATA, LOW);
  pinMode(LED_DATA, OUTPUT);  // Lighting effects are not implemented in v2.5.
  pinMode(BTN_NEXT, INPUT_PULLUP);
  pinMode(BTN_LIGHT, INPUT_PULLUP);
  pinMode(SD_DETECT, INPUT);  // PCB pull-up; HIGH means inserted.
  pinMode(USB_PRESENT, INPUT);
  Serial.begin(115200);
  delay(300);
  pinMode(BTN_VOLUME, INPUT_PULLUP);
  pinMode(BTN_MODE, INPUT_PULLUP);
  const bool forceWiFiSetup = digitalRead(BTN_MODE) == LOW;
#ifdef RGB_BUILTIN
  rgbLedWrite(RGB_BUILTIN, 0, 0, 0);
#endif
  stateMutex = xSemaphoreCreateMutex();
  uploadAck = xSemaphoreCreateBinary();
  cmdQueue = xQueueCreate(32, sizeof(Cmd));
  if (!stateMutex || !uploadAck || !cmdQueue) {
    Serial.println("Not enough memory for controls");
    for (;;) delay(1000);
  }
  Serial.printf("Firmware: %s; PSRAM %u bytes\n", FIRMWARE, unsigned(ESP.getPsramSize()));
  sdSPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  for (unsigned attempt = 0; attempt < 3 && !player.sd && digitalRead(SD_DETECT) == HIGH; ++attempt) {
    player.sd = SD.begin(SD_CS, sdSPI, SD_SPEED_HZ);
    if (!player.sd) delay(500);
  }
  player.flash = mountFlashStorage();
  removeLegacyRain();
  if (!player.flash) player.message = "ESP32 storage is unavailable. Use Initialize ESP32 storage if needed.";
  loadInternetSettings();
  refreshLibraries();
  publishStatus();
  Audio::audio_info_callback = [](Audio::msg_t info) {
    if ((info.e == Audio::evt_info || info.e == Audio::evt_log) && info.msg) Serial.printf("[AUDIO] %s\n", info.msg);
  };
  initializeAudio();
  audio.setConnectionTimeout(1500, 3000);
  player.rain = player.audioReady && rainOutput.begin(I2S_BCLK, I2S_LRC, I2S_DOUT);
  player.rainMessage = player.rain ? "Continuous rain ready; no SD card or onboard files required."
                                   : "Continuous rain output unavailable; check audio initialization and Serial.";
  if (!player.rain) Serial.printf("[RAIN] Output initialization failed: %d\n", int(rainOutput.lastError()));
  publishStatus();
  if (xTaskCreatePinnedToCore(audioTask, "audio control", 12288, nullptr, 3, nullptr, 1) != pdPASS || xTaskCreatePinnedToCore(buttonTask, "buttons", 3072, nullptr, 2, nullptr, 1) != pdPASS) {
    Serial.println("Could not start control tasks");
    for (;;) delay(1000);
  }
  startWiFi(forceWiFiSetup);
  server.on("/", HTTP_GET, servePlayer);
  server.on("/wifi", HTTP_GET, servePlayer);
  server.on("/api/wifi", HTTP_GET, handleWiFiStatus);
  server.on("/api/wifi/save", HTTP_POST, handleWiFiSave);
  server.on("/api/wifi/scan", HTTP_POST, handleWiFiScan);
  server.on("/api/wifi/close", HTTP_POST, handleWiFiClose);
  server.on("/generate_204", HTTP_GET, redirectWiFiSetup);
  server.on("/hotspot-detect.html", HTTP_GET, redirectWiFiSetup);
  server.on("/ncsi.txt", HTTP_GET, redirectWiFiSetup);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/files", HTTP_GET, handleFiles);
  server.on("/api/play", HTTP_POST, handlePlay);
  server.on("/api/pause", HTTP_POST, []() {
    commandResponse(C_PAUSE);
  });
  server.on("/api/stop", HTTP_POST, []() {
    commandResponse(C_STOP);
  });
  server.on("/api/next", HTTP_POST, []() {
    commandResponse(C_NEXT);
  });
  server.on("/api/prev", HTTP_POST, []() {
    commandResponse(C_PREV);
  });
  server.on("/api/volume", HTTP_POST, handleVolume);
  server.on("/api/seek", HTTP_POST, handleSeek);
  server.on("/api/mode", HTTP_POST, handleMode);
  server.on("/api/delete", HTTP_POST, handleDelete);
  server.on("/api/internet", HTTP_GET, handleInternet);
  server.on("/api/internet/play", HTTP_POST, handleInternetPlay);
  server.on("/api/internet/favorite", HTTP_POST, handleFavoriteSave);
  server.on("/api/internet/unfavorite", HTTP_POST, handleFavoriteDelete);
  server.on("/api/flash/init", HTTP_POST, []() {
    if (server.arg("confirm") != "erase") {
      server.send(400, "text/plain", "Explicit erase confirmation required");
      return;
    }
    commandResponse(C_FLASH_INIT);
  });
  server.on("/api/upload", HTTP_POST, handleUploadDone, handleUploadData);
  server.onNotFound([]() {
    if (networkSetup.apActive() && server.method() == HTTP_GET && !server.uri().startsWith("/api/")) redirectWiFiSetup();
    else server.send(404, "text/plain", "Not found");
  });
  server.begin();
}
void loop() {
  serviceNetwork();
  server.handleClient();
  if (uploadActive && millis() - uploadLastMs > 15000) abortUpload();
  delay(1);
}
