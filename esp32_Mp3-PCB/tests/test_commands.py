"""Compile the sketch's real command handlers against a fake audio device.

This checks control ordering and source/mode/pause restoration, not decoding.
"""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parent.parent
sketch=(root/'esp32_Mp3-PCB.ino').read_text()
types=sketch[sketch.index('enum PlayState'):sketch.index('// Network identity')]
names=['updateAmplifier','rememberPlayback','pausePlayback','closePlayback','startInternet','startTrack','startRain','playRelative','restorePlayback','changeMode','setVolumePercent','updateInternetPlayback','handleCommand']
functions=[]
for name in names:
 import re
 start=re.search(r'^static [^\n]+\b'+name+r'\([^;\n]*\)\s*\{',sketch,re.M).start()
 end=sketch.index('\n}\n',start)+3
 functions.append(sketch[start:end])
prefix=r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>
#include <iostream>
using String=std::string;
using std::min;
template<class T> T constrain(T value,T low,T high){return std::max(low,std::min(value,high));}
'''
fake=r'''
constexpr bool LOOP_PLAYLIST=true;
bool amplifierEnabled=false;
void setAmplifierEnabled(bool enabled){amplifierEnabled=enabled;}
const char *RAIN_FILE="/__rain.wav";
namespace fs {struct FS{int id;bool remove(const char*){return true;}void end(){}bool format(){return true;}bool begin(bool){return true;}};}
fs::FS SD{0},FFat{1};
struct FakeAudio {
 bool running=false,closed=true,seekWorks=true,networkOkay=true;
 unsigned netStarts=0;uint32_t currentTime=0;
 uint32_t getAudioCurrentTime(){return currentTime;}bool isRunning(){return running;}
 bool connecttohost(const char *url){++netStarts;path=url;running=networkOkay;closed=!networkOkay;return networkOkay;}
 unsigned starts=0,stops=0,pauses=0,loops=0; int volume=-1,source=-1;
 uint32_t startTime=0,seekTime=0;std::string path;
 bool connecttoFS(fs::FS &fs,const char *name,int32_t seconds=0){running=true;closed=false;++starts;source=fs.id;path=name;startTime=seconds;return true;}
  void stopSong(){assert(!amplifierEnabled);++stops;running=false;closed=true;}
 bool pauseResume(){++pauses;running=!running;return true;}
 void setVolume(int value){volume=value;}
 bool setAudioPlayTime(uint16_t value){assert(running);seekTime=value;return seekWorks;}
}audio;
struct ContinuousRain {
 static constexpr unsigned sampleRate=24000;
 bool enabled=false,paused=false,startOkay=true;int volume=-1;unsigned starts=0,stops=0;
  bool active()const{return enabled;}
  uint64_t framesWritten()const{return enabled?256:0;}
 bool start(int percent){assert(audio.closed&&!audio.running);if(!startOkay)return false;enabled=true;paused=false;volume=percent;++starts;return true;}
  void stop(){assert(!amplifierEnabled);if(enabled)++stops;enabled=false;}
 void setVolume(int percent){volume=percent;}
 void setPaused(bool value){paused=value;}
}rainOutput;
constexpr int WL_CONNECTED=3;
struct FakeWiFi{int connected=WL_CONNECTED;int status(){return connected;}}WiFi;
InternetPresets internetSettings;
bool rememberInternetUrl(const String &url){return internetSettings.remember(url);}
void saveFavorite(const String &name,const String &url){internetSettings.favorite(name,url);}
void deleteFavorite(const String &url){internetSettings.remove(url);}
struct FakeSerial{template<class...T>void printf(const char*,T...) {}}Serial;
PlayerStatus player;
SavedPlayback musicMemory,uploadMemory;
std::atomic<bool> uploadRequested{false},uploadOwned{false};
uint32_t now=3000,playStartMs=0,positionHoldUntil=0;
unsigned acknowledgements=0,refreshes=0;
int uploadAck=0;
uint32_t millis(){return now;}
void audioLoop(){++audio.loops;}
void publishStatus(){}
void xSemaphoreGive(int){++acknowledgements;}
void refreshLibraries(){++refreshes;}
bool mountFlashStorage(){return true;}
bool validName(const String &name){return !name.empty()&&name[0]!='_'&&name.find('/')==String::npos;}
bool storageReady(StorageSource source){return source==SOURCE_SD?player.sd:player.flash;}
fs::FS &storageFS(StorageSource source){return source==SOURCE_SD?SD:FFat;}
std::vector<TrackInfo> getTracks(StorageSource source){return {{source==SOURCE_SD?"track.mp3":"onboard.mp3",1234}};}
'''
checks=r'''
Cmd cmd(CmdType type,int value=0){Cmd c{};c.type=type;c.value=value;return c;}
int main(){
 player.sd=player.flash=player.rain=player.audioReady=true;
  assert(startTrack("track.mp3",SOURCE_SD,22));
  updateAmplifier();assert(amplifierEnabled);
  handleCommand(cmd(C_PAUSE));assert(!amplifierEnabled);
  handleCommand(cmd(C_PLAY));updateAmplifier();assert(amplifierEnabled);
  handleCommand(cmd(C_VOLUME,0));assert(!amplifierEnabled);
  handleCommand(cmd(C_VOLUME,40));updateAmplifier();assert(amplifierEnabled);
  handleCommand(cmd(C_STOP));updateAmplifier();assert(!amplifierEnabled);
  assert(startTrack("track.mp3",SOURCE_SD,22));
 auto starts=audio.starts;
 for(int percent=0;percent<=100;++percent){handleCommand(cmd(C_VOLUME,percent));assert(player.volume==percent&&audio.volume==percent&&audio.starts==starts);}
 handleCommand(cmd(C_VOLUME,-10));assert(player.volume==0&&audio.volume==0);
 handleCommand(cmd(C_VOLUME,150));assert(player.volume==100&&audio.volume==100);
 player.volume=50;handleCommand(cmd(C_VOLUME_STEP));assert(player.volume==70&&audio.volume==70);
 player.volume=90;handleCommand(cmd(C_VOLUME_STEP));assert(player.volume==100);
 handleCommand(cmd(C_VOLUME_STEP));assert(player.volume==0&&audio.volume==0&&audio.starts==starts);
 for(unsigned i=0;i<1000;++i){handleCommand(cmd(C_VOLUME,50));handleCommand(cmd(C_VOLUME_STEP));assert(player.volume==70&&audio.starts==starts);}
 handleCommand(cmd(C_PAUSE));assert(player.state==ST_PAUSED&&!audio.running);
  handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_RAIN&&player.state==ST_PLAYING&&rainOutput.active()&&audio.closed&&!audio.running);
  updateAmplifier();assert(amplifierEnabled);
 handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_MUSIC&&player.state==ST_PAUSED&&!audio.running&&audio.source==0&&audio.startTime==22);
 player.duration=200;
 handleCommand(cmd(C_SEEK,80));assert(player.position==80&&audio.seekTime==80&&player.state==ST_PAUSED&&!audio.running&&audio.loops==1);
 handleCommand(cmd(C_SEEK,300));assert(player.position==199&&audio.seekTime==199);
 uploadRequested=true;handleCommand(cmd(C_UPLOAD_BEGIN));
 assert(uploadOwned&&audio.closed&&acknowledgements==1&&uploadMemory.state==ST_PAUSED&&uploadMemory.position==199);
 handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_MUSIC); // Upload blocks source changes.
 handleCommand(cmd(C_VOLUME_STEP));assert(player.volume==90); // Volume remains responsive.
 uploadRequested=false;uploadOwned=false;restorePlayback(uploadMemory);
 assert(player.state==ST_PAUSED&&audio.startTime==199&&!audio.running);
 assert(startTrack("onboard.mp3",SOURCE_FLASH));assert(audio.source==1&&player.source==SOURCE_FLASH);
 handleCommand(cmd(C_MODE_TOGGLE));player.sd=false;
 auto rainStarts=rainOutput.starts;
 playRelative(1,true);assert(player.mode==MODE_RAIN&&rainOutput.active()&&rainOutput.starts==rainStarts);
 auto previous=audio.seekTime;handleCommand(cmd(C_SEEK,10));assert(audio.seekTime==previous);
 // Rain pause/play never calls the music decoder's pause routine.
 auto musicPauses=audio.pauses;
 handleCommand(cmd(C_PAUSE));assert(player.state==ST_PAUSED&&rainOutput.paused&&audio.pauses==musicPauses);
 handleCommand(cmd(C_PLAY));assert(player.state==ST_PLAYING&&!rainOutput.paused&&audio.pauses==musicPauses);
 handleCommand(cmd(C_VOLUME,60));assert(rainOutput.volume==60);
 // Both music storage locations survive repeated mode changes and retain paused state.
 player.sd=true;
 for(StorageSource source:{SOURCE_SD,SOURCE_FLASH}) {
  assert(startTrack(source==SOURCE_SD?"track.mp3":"onboard.mp3",source,42));
  player.position=42;handleCommand(cmd(C_PAUSE));
  for(unsigned repeat=0;repeat<200;++repeat){
   handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_RAIN&&rainOutput.active()&&!audio.running);
   handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_MUSIC&&player.source==source&&player.state==ST_PAUSED&&!rainOutput.active()&&!audio.running&&audio.startTime==42);
  }
 }
 // No storage is required for generated rain, and uploads restore a paused rain session.
 player.sd=player.flash=false;
 handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_RAIN&&rainOutput.active());
 handleCommand(cmd(C_PAUSE));uploadRequested=true;handleCommand(cmd(C_UPLOAD_BEGIN));assert(!rainOutput.active());
 uploadRequested=false;uploadOwned=false;restorePlayback(uploadMemory);
 assert(player.mode==MODE_RAIN&&player.state==ST_PAUSED&&rainOutput.active()&&rainOutput.paused);

 // Internet is skipped in the physical cycle until a URL exists.
 player.sd=player.flash=true;
 handleCommand(cmd(C_MODE,MODE_MUSIC));
 handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_RAIN);
 handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_MUSIC);
 // An empty Internet source opens its entry UI without touching an empty URL.
 auto networkStarts=audio.netStarts;
 handleCommand(cmd(C_MODE,MODE_INTERNET));assert(player.mode==MODE_INTERNET&&player.state==ST_STOPPED&&audio.netStarts==networkStarts);
 assert(rememberInternetUrl("https://radio.example/live.mp3"));
 assert(startTrack("track.mp3",SOURCE_SD,37));player.position=37;handleCommand(cmd(C_PAUSE));
 handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_RAIN);
 handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_INTERNET&&!rainOutput.active()&&audio.running&&player.connecting);
 assert(player.activeUrl=="https://radio.example/live.mp3");
 auto localStarts=audio.starts;
 playRelative(1,true);assert(player.mode==MODE_INTERNET&&audio.starts==localStarts);
 player.duration=200;auto seekCount=audio.seekTime;handleCommand(cmd(C_SEEK,30));assert(audio.seekTime==seekCount);
 auto pauses=audio.pauses;handleCommand(cmd(C_PAUSE));assert(player.state==ST_PAUSED&&!audio.running&&audio.pauses==pauses);
 handleCommand(cmd(C_PLAY));assert(player.state==ST_PLAYING&&audio.running&&audio.netStarts==networkStarts+2&&audio.pauses==pauses);
 handleCommand(cmd(C_MODE_TOGGLE));assert(player.mode==MODE_MUSIC&&player.state==ST_PAUSED&&audio.startTime==37);
 // An explicit URL becomes the remembered source; source selection replays it.
 Cmd stream=cmd(C_INTERNET_PLAY);std::snprintf(stream.arg,sizeof(stream.arg),"https://radio.example/two.aac");
 handleCommand(stream);assert(player.mode==MODE_INTERNET&&internetSettings.lastUrl()==stream.arg);
 handleCommand(cmd(C_MODE,MODE_RAIN));handleCommand(cmd(C_MODE,MODE_INTERNET));assert(player.activeUrl==stream.arg&&audio.running);
 uploadRequested=true;handleCommand(cmd(C_UPLOAD_BEGIN));assert(audio.closed&&uploadMemory.mode==MODE_INTERNET);
 uploadRequested=false;uploadOwned=false;restorePlayback(uploadMemory);assert(audio.running&&player.mode==MODE_INTERNET);
 // A paused Internet upload remains paused and never calls pauseResume on a stopped decoder.
 pauses=audio.pauses;
 handleCommand(cmd(C_PAUSE));uploadRequested=true;handleCommand(cmd(C_UPLOAD_BEGIN));
 networkStarts=audio.netStarts;WiFi.connected=0;
 uploadRequested=false;uploadOwned=false;restorePlayback(uploadMemory);
 assert(player.state==ST_PAUSED&&!audio.running&&audio.pauses==pauses&&audio.netStarts==networkStarts);
 WiFi.connected=WL_CONNECTED;
 // Offline or failed connections stop cleanly; no fallback SD song starts.
 WiFi.connected=0;localStarts=audio.starts;networkStarts=audio.netStarts;
 handleCommand(cmd(C_PLAY));assert(player.state==ST_STOPPED&&!player.connecting&&audio.netStarts==networkStarts&&audio.starts==localStarts);
 WiFi.connected=WL_CONNECTED;audio.networkOkay=false;
 handleCommand(cmd(C_PLAY));assert(player.state==ST_STOPPED&&!player.connecting&&audio.closed);
 audio.networkOkay=true;
 // Startup timeout, end-of-stream and network loss stop once without SD auto-advance.
  assert(startInternet(internetSettings.lastUrl()));audio.currentTime=0;
  updateAmplifier();assert(!amplifierEnabled); // Still connecting.
 updateInternetPlayback(now+20001);assert(player.state==ST_STOPPED&&!audio.running&&audio.starts==localStarts);
 assert(startInternet(internetSettings.lastUrl()));audio.currentTime=3;
  updateInternetPlayback(now+3000);assert(!player.connecting&&player.position==3&&player.state==ST_PLAYING);
  updateAmplifier();assert(amplifierEnabled);
 audio.running=false;updateInternetPlayback(now+4000);assert(player.state==ST_STOPPED&&audio.starts==localStarts);
 networkStarts=audio.netStarts;updateInternetPlayback(now+9000);assert(audio.netStarts==networkStarts);
 assert(startInternet(internetSettings.lastUrl()));WiFi.connected=0;
 updateInternetPlayback(now+1000);assert(player.state==ST_STOPPED&&!audio.running);
 WiFi.connected=WL_CONNECTED;
 // A failed startup must never reach decoder methods, even through physical controls.
 player.audioReady=false;player.audioMessage="PSRAM unavailable";
 auto failedStarts=audio.starts,failedPauses=audio.pauses,failedStops=audio.stops;
 int lastVolume=audio.volume;
 for(CmdType type:{C_PLAY,C_PAUSE,C_NEXT,C_PREV,C_SEEK,C_MODE,C_MODE_TOGGLE})handleCommand(cmd(type,20));
 assert(!startTrack("track.mp3",SOURCE_SD)&&!startRain());
 handleCommand(cmd(C_VOLUME,30));assert(player.volume==30&&audio.volume==lastVolume);
 handleCommand(cmd(C_STOP));
 assert(audio.starts==failedStarts&&audio.pauses==failedPauses&&audio.stops==failedStops);
 assert(player.message==player.audioMessage);
 std::cout<<"Failed audio initialization blocks all playback API calls; actual command handlers: volume, mode restoration, Internet pause/upload, startup timeout and connection failure passed\n";
}
'''
with tempfile.TemporaryDirectory(prefix='simple-player-commands-') as directory:
 cpp=Path(directory)/'commands.cpp';binary=Path(directory)/'commands'
 cpp.write_text(prefix+'\n#include "player_controls.h"\n#include "internet_presets.h"\n'+types+fake+'static bool startInternet(const String &url);\n'+'\n'.join(functions)+checks)
 subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',f'-I{root}',str(cpp),'-o',str(binary)],check=True)
 subprocess.run([str(binary)],check=True)
