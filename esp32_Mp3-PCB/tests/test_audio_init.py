"""Run the actual audio startup against failing memory and I2S implementations."""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parent.parent
sketch=(root/'esp32_Mp3-PCB.ino').read_text()
types=sketch[sketch.index('enum PlayState'):sketch.index('// Network identity')]
start=sketch.index('static bool initializeAudio() {')
function=sketch[start:sketch.index('\n}\n',start)+3]
prefix=r'''
#include <cassert>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <iostream>
#include "player_controls.h"
#include "pcb_pins.h"
using String=std::string;
'''
fake=r'''
constexpr const char *ESP_ARDUINO_VERSION_STR="test";
constexpr int MALLOC_CAP_SPIRAM=1;
bool initOkay=true,detected=true,allocateOkay=true,pinoutOkay=true;
 unsigned pinouts=0,volumeCalls=0,stepCalls=0,curveCalls=0,allocations=0,frees=0,monoCalls=0;
uint32_t total=8388608;
struct FakeESP{uint32_t getPsramSize(){return total;}}ESP;
struct FakeSerial{template<class...T>void printf(const char*,T...){}template<class T>void println(const T&) {}}Serial;
bool psramInit(){return initOkay;}bool psramFound(){return detected;}
bool esp_psram_is_initialized(){return true;}uint32_t esp_psram_get_size(){return 8388608;}
size_t heap_caps_get_free_size(int){return 8000000;}
void *ps_malloc(size_t bytes){++allocations;return allocateOkay?std::malloc(bytes):nullptr;}
void testFree(void *pointer){++frees;std::free(pointer);}
#define free testFree
struct FakeAudio{
  void forceMono(bool enabled){assert(enabled);++monoCalls;}
  bool setPinout(int bclk,int ws,int data){assert(bclk==8&&ws==9&&data==10);++pinouts;return pinoutOkay;}
 void setVolumeSteps(int steps){assert(steps==100);++stepCalls;}
 void setVolumeCurve(float (*curve)(float)){assert(curve(.5f)==-20.0f);++curveCalls;}
 void setVolume(int){++volumeCalls;}
}audio;
PlayerStatus player;
void reset(){player=PlayerStatus{};pinouts=volumeCalls=stepCalls=curveCalls=allocations=frees=monoCalls=0;initOkay=detected=allocateOkay=pinoutOkay=true;total=8388608;}
'''
checks=r'''
int main(){
 reset();initOkay=detected=false;total=0;
 assert(!initializeAudio()&&!player.audioReady&&allocations==0&&pinouts==0&&volumeCalls==0);
 assert(player.audioMessage.find("PSRAM unavailable")!=String::npos);
 reset();total=1024*1024;assert(!initializeAudio()&&pinouts==0&&allocations==0);
 reset();allocateOkay=false;assert(!initializeAudio()&&pinouts==0&&allocations==1&&frees==0);
 reset();pinoutOkay=false;assert(!initializeAudio()&&pinouts==1&&allocations==1&&frees==1&&volumeCalls==0&&curveCalls==0);
 reset();assert(initializeAudio()&&player.audioReady&&player.psramBytes==8388608);
  assert(pinouts==1&&allocations==1&&frees==1&&volumeCalls==1&&stepCalls==1&&curveCalls==1&&monoCalls==1);
 std::cout<<"Actual startup: missing PSRAM, small heap, allocation failure, I2S failure and successful initialization passed\n";
}
'''
with tempfile.TemporaryDirectory(prefix='player-audio-init-') as directory:
 cpp=Path(directory)/'startup.cpp';binary=Path(directory)/'startup'
 cpp.write_text(prefix+types+fake+function+checks)
 subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',f'-I{root}',str(cpp),'-o',str(binary)],check=True)
 subprocess.run([str(binary)],check=True)
