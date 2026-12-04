"""Exercise real storage mount and legacy rain cleanup against an in-memory FAT mock."""
from pathlib import Path
import re
import subprocess
import tempfile

root=Path(__file__).resolve().parent.parent
sketch=(root/'esp32_Mp3-PCB.ino').read_text()
types=sketch[sketch.index('enum PlayState'):sketch.index('// Network identity')]
functions=[]
for name in ['mountFlashStorage','removeLegacyRain']:
 start=re.search(r'^static [^\n]+\b'+name+r'\(',sketch,re.M).start()
 functions.append(sketch[start:sketch.index('\n}\n',start)+3])
prefix=r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "player_controls.h"
using std::min;
struct String:std::string {
 using std::string::string; using std::string::operator=;
 String()=default;String(const std::string &s):std::string(s){}String(size_t n):std::string(std::to_string(n)){}
};
'''
fake=r'''
constexpr uint32_t RAIN_RATE=24000,RAIN_SECONDS=60,RAIN_SAMPLES=RAIN_RATE*RAIN_SECONDS,RAIN_BYTES=44+RAIN_SAMPLES*2;
const char *RAIN_FILE="/__rain.wav";
constexpr int FILE_WRITE=1,ESP_PARTITION_TYPE_DATA=1,ESP_PARTITION_SUBTYPE_DATA_FAT=2;
bool hasPartition=true,blank=true,blankChecked=false,existingMount=false,createFails=false,renameFails=false,writeFails=false;
unsigned mounts=0;bool formatAllowed=false;
struct esp_partition_t{uint32_t size=0x9E0000;} partition;
const esp_partition_t *esp_partition_find_first(int,int,const char*){return hasPartition?&partition:nullptr;}
bool flashPartitionBlank(){assert(mounts==0);blankChecked=true;return blank;}
struct FakeSerial {template<class T>void println(const T&){}template<class...T>void printf(const char*,T...) {}}Serial;
void delay(unsigned){}
struct File {
 std::shared_ptr<std::vector<uint8_t>> data;size_t cursor=0;
 operator bool()const{return bool(data);}
 size_t size()const{return data?data->size():0;}
 size_t read(uint8_t *out,size_t count){if(!data)return 0;count=min(count,data->size()-cursor);memcpy(out,data->data()+cursor,count);cursor+=count;return count;}
 size_t write(const uint8_t *in,size_t count){if(!data||writeFails)return 0;data->insert(data->end(),in,in+count);return count;}
 void flush(){}void close(){data.reset();}
};
struct FakeFS {
 std::map<std::string,std::shared_ptr<std::vector<uint8_t>>> files;
 bool begin(bool format){assert(blankChecked);++mounts;formatAllowed=format;blank=false;return existingMount||format;}
 bool remove(const char *path){return files.erase(path)>0;}
 bool rename(const char *from,const char *to){if(renameFails||!files.count(from)||files.count(to))return false;files[to]=files[from];files.erase(from);return true;}
 size_t freeBytes(){size_t used=0;for(auto &f:files)used+=f.second->size();return 5*1024*1024-used;}
 File open(const char *path,int mode=0){
  if(mode==FILE_WRITE){if(createFails)return {};files[path]=std::make_shared<std::vector<uint8_t>>();}
  return files.count(path)?File{files[path]}:File{};
 }
}FFat;
PlayerStatus player;
'''
checks=r'''
void reset(){mounts=0;blankChecked=false;formatAllowed=false;}
int main(){
 reset();assert(mountFlashStorage());assert(formatAllowed&&mounts==1); // Blank checked before mount mutates it.
 reset();blank=false;existingMount=true;assert(mountFlashStorage());assert(!formatAllowed);
 reset();existingMount=false;assert(!mountFlashStorage());assert(!formatAllowed&&player.flashMessage.find("could not mount")!=String::npos);
 reset();hasPartition=false;assert(!mountFlashStorage());assert(mounts==0&&player.flashMessage.find("No onboard FAT partition")!=String::npos);
 FFat.files["/song.mp3"]=std::make_shared<std::vector<uint8_t>>(100,42);
 FFat.files["/__rain.wav"]=std::make_shared<std::vector<uint8_t>>(3000000,0);
 FFat.files["/.rain.tmp"]=std::make_shared<std::vector<uint8_t>>(100,0);
 player.flash=false;removeLegacyRain();assert(FFat.files.size()==3);
 player.flash=true;removeLegacyRain();assert(FFat.files.size()==1&&FFat.files.count("/song.mp3"));
 assert((*FFat.files["/song.mp3"])[0]==42);
 removeLegacyRain();assert(FFat.files.size()==1); // Repeated startups are harmless.
 std::cout<<"Blank-partition ordering, existing-data preservation and generated-file cleanup tests passed\n";
}
'''
with tempfile.TemporaryDirectory(prefix='simple-player-storage-') as directory:
 source=Path(directory)/'storage.cpp';binary=Path(directory)/'storage'
 source.write_text(prefix+types+fake+'\n'.join(functions)+checks)
 subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',f'-I{root}',str(source),'-o',str(binary)],check=True)
 subprocess.run([str(binary)],check=True)
