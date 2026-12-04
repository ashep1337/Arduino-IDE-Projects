"""Exercise actual Internet settings/persistence code with an in-memory NVS fake."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parent.parent
sketch = (root / 'esp32_Mp3-PCB.ino').read_text()
types = sketch[sketch.index('enum PlayState'):sketch.index('// Network identity')]
functions = []
for name in ['jsonEsc', 'publishInternetSettings', 'loadInternetSettings', 'storeInternetSettings',
             'rememberInternetUrl', 'saveFavorite', 'deleteFavorite']:
    start = re.search(r'^static [^\n]+\b' + name + r'\(', sketch, re.M).start()
    functions.append(sketch[start:sketch.index('\n}\n', start) + 3])
prefix = r'''
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include "internet_presets.h"
struct String:std::string {
 using std::string::string; using std::string::operator=;
 String()=default; String(const std::string &s):std::string(s){}
 String(size_t n):std::string(std::to_string(n)){}
};
'''
fake = r'''
PlayerStatus player;
InternetPresets internetSettings;
String publishedInternetJson;
int stateMutex=0;constexpr int portMAX_DELAY=0;
void xSemaphoreTake(int,int){}void xSemaphoreGive(int){}
std::string nvs;unsigned writes=0;bool failWrite=false;
struct Preferences {
 bool begin(const char *name,bool readOnly){assert(std::string(name)=="audio_radio");return !readOnly||!nvs.empty();}
 size_t getBytesLength(const char*){return nvs.size();}
 size_t getBytes(const char*,void *out,size_t size){memcpy(out,nvs.data(),size);return size;}
 size_t putBytes(const char*,const void *data,size_t size){++writes;if(failWrite)return 0;nvs.assign(static_cast<const char*>(data),size);return size;}
 void end(){}
};
'''
checks = r'''
int main(){
 using P=InternetPresets;
 for(const char *url:{"http://radio.example/live", "https://radio.example:8443/live.aac?x=1&y=2", "http://192.168.1.50:8000/a.mp3"}) assert(P::validUrl(url));
 for(const char *url:{"", "ftp://radio.example/a", "https://", "http:///x", "http://x/\r\nInjected", "https://x/a b", "https://user:pass@x/a", "https://x/a#fragment", "https://x:999999999999/a", "https://x:0/a", "http://x:/a", "http://[::1]/a", "http://x\\z/a"}) assert(!P::validUrl(url));
 assert(!P::validUrl("http://x/"+std::string(P::maxUrl,'a')));
 loadInternetSettings();assert(internetSettings.lastUrl().empty()&&writes==0);
 assert(rememberInternetUrl("https://radio.example/live.mp3"));assert(writes==1);
 assert(rememberInternetUrl("https://radio.example/live.mp3"));assert(writes==1); // No redundant flash writes.
 saveFavorite("Station A","https://radio.example/live.mp3");assert(writes==2&&internetSettings.favorites().size()==1);
 saveFavorite("Renamed","https://radio.example/live.mp3");assert(internetSettings.favorites().size()==1&&internetSettings.favorites()[0].name=="Renamed");
 auto saved=nvs;
 // Simulate reboot: load the actual serialized NVS record, including remembered URL.
 internetSettings=P{};player=PlayerStatus{};loadInternetSettings();
 assert(internetSettings.lastUrl()=="https://radio.example/live.mp3"&&internetSettings.favorites()[0].name=="Renamed");
 // A rejected NVS write never changes the live list or remembered URL.
 failWrite=true;
 assert(!rememberInternetUrl("https://other.example/live"));assert(internetSettings.lastUrl()=="https://radio.example/live.mp3"&&nvs==saved);
 saveFavorite("Other","https://other.example/live");assert(internetSettings.favorites().size()==1);
 deleteFavorite("https://radio.example/live.mp3");assert(internetSettings.favorites().size()==1);
 failWrite=false;deleteFavorite("https://radio.example/live.mp3");
 assert(internetSettings.favorites().empty()&&internetSettings.lastUrl()=="https://radio.example/live.mp3");
 // Fill the list and reject overflow without losing saved stations; duplicates update at capacity.
 for(unsigned i=0;i<P::maxFavorites;++i)saveFavorite(("Station "+std::to_string(i)).c_str(),("https://radio.example/"+std::to_string(i)).c_str());
 assert(internetSettings.favorites().size()==P::maxFavorites);
 saved=nvs;saveFavorite("Overflow","https://overflow.example/live");assert(nvs==saved);
 saveFavorite("Updated","https://radio.example/0");assert(internetSettings.favorites()[0].name=="Updated");
 auto bytes=internetSettings.serialize();P restored;assert(restored.load(bytes.data(),bytes.size()));
 assert(restored.favorites().size()==P::maxFavorites&&bytes.size()<=P::maxBytes);
 // Every truncation and checksum-corrupted blob is rejected without altering loaded state.
 auto before=restored.serialize();
 for(size_t i=0;i<bytes.size();++i)assert(!restored.load(bytes.data(),i));
 bytes[8]^=1;assert(!restored.load(bytes.data(),bytes.size())&&restored.serialize()==before);
 assert(publishedInternetJson.find("Updated")!=std::string::npos);
 std::cout<<"URL validation, NVS reboot recovery, write-failure rollback, deduplication, capacity and corrupt-record handling passed\n";
}
'''
with tempfile.TemporaryDirectory(prefix='player-internet-settings-') as directory:
    cpp = Path(directory) / 'settings.cpp'
    binary = Path(directory) / 'settings'
    cpp.write_text(prefix + types + fake + '\n'.join(functions) + checks)
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', f'-I{root}',
                    str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
