"""Run the real Wi-Fi controller against asynchronous radio and NVS fakes."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parent.parent
wifi=r'''
#pragma once
#include <string>
constexpr int WL_CONNECTED=3,WL_DISCONNECTED=6,WIFI_STA=1,WIFI_AP_STA=3;
constexpr int WIFI_SCAN_RUNNING=-1,WIFI_SCAN_FAILED=-2,WIFI_AUTH_OPEN=0;
struct FakeIP{std::string value;std::string toString()const{return value;}};
struct FakeWiFi {
 int state=WL_DISCONNECTED,scanResult=WIFI_SCAN_FAILED,modeValue=0;
 bool ap=false,disconnectWorks=true,persistentValue=true,autoReconnect=true;
 unsigned begins=0,disconnects=0;std::string current,requested,requestedPassword;
 void persistent(bool value){persistentValue=value;}
 void setHostname(const char*){assert(modeValue==0);}
 void mode(int value){modeValue=value;}
 void setSleep(bool){}void setAutoReconnect(bool value){autoReconnect=value;}
 int status()const{return state;}
 std::string SSID(int index=-1)const{return index<0?current:std::string("Scanned network ");}
 int RSSI(int=-1)const{return -42;}int encryptionType(int)const{return 1;}
 FakeIP localIP()const{return {"192.0.2.10"};}
 void disconnect(bool a,bool b){assert(!a&&!b);++disconnects;if(disconnectWorks){state=WL_DISCONNECTED;current.clear();}}
 void begin(const char *ssid,const char *password){++begins;requested=ssid;requestedPassword=password;}
 bool softAP(const char*,const char*){ap=true;return true;}
 FakeIP softAPIP(){return {"192.168.4.1"};}
 void softAPdisconnect(bool off){assert(off);ap=false;}
 void scanDelete(){scanResult=WIFI_SCAN_FAILED;}
 int scanNetworks(bool async,bool hidden){assert(async&&hidden);scanResult=WIFI_SCAN_RUNNING;return scanResult;}
 int scanComplete(){return scanResult;}
 void link(const std::string &ssid){current=ssid;state=WL_CONNECTED;}
}inline WiFi;
'''
preferences=r'''
#pragma once
#include <string>
#include <cstring>
inline std::string nvs;
inline unsigned writes=0;
inline bool failWrite=false;
struct Preferences {
 bool begin(const char *name,bool readOnly){assert(std::string(name)=="audio_wifi");return !readOnly||!nvs.empty();}
 size_t getBytesLength(const char*){return nvs.size();}
 size_t getBytes(const char*,void *out,size_t size){memcpy(out,nvs.data(),size);return size;}
 size_t putBytes(const char*,const void *data,size_t size){++writes;if(failWrite)return 0;nvs.assign(static_cast<const char*>(data),size);return size;}
 void end(){}
};
'''
dns=r'''
#pragma once
struct DNSServer{template<class T>bool start(int,const char*,T){return true;}void stop(){}void processNextRequest(){}};
'''
checks=r'''
#include <cassert>
#include <iostream>
#include "wifi_setup.h"
using Setup=PlayerWiFi;
const char *oldSSID="Home network ",*oldPassword="test-password";
void radioReset(){WiFi=FakeWiFi{};}
void link(Setup &setup,const char *ssid,uint32_t now){WiFi.link(ssid);setup.tick(now);}
int main(){
 assert(Setup::Profile::valid(oldSSID,oldPassword));
 assert(Setup::Profile::valid("Open", ""));
 assert(Setup::Profile::valid("Hex",std::string(64,'a')));
 assert(!Setup::Profile::valid("Hex",std::string(64,'z')));
 assert(!Setup::Profile::valid("",oldPassword));
 assert(!Setup::Profile::valid(std::string(33,'s'),oldPassword));
 assert(!Setup::Profile::valid("Home","short"));
 assert(!Setup::Profile::valid("Home\nInjected",oldPassword));
 Setup fresh;fresh.begin("player","Setup","setup-password",false,0);
 assert(fresh.apActive()&&!fresh.hasSaved()&&!fresh.busy()&&WiFi.begins==0&&writes==0);
 assert(!WiFi.persistentValue&&!WiFi.autoReconnect);
 assert(fresh.request(oldSSID,oldPassword));
 assert(fresh.busy()&&WiFi.begins==0&&writes==0); // Handler queues; it never connects or saves.
 fresh.tick(1);assert(WiFi.begins==1&&WiFi.requested==oldSSID&&writes==0);
 link(fresh,oldSSID,100);assert(fresh.connected()&&fresh.hasSaved()&&writes==1&&fresh.apActive());
 assert(std::string(fresh.savedSSID())==oldSSID); // Trailing SSID space must survive.
 auto good=nvs;
 fresh.tick(30100);assert(!fresh.apActive()&&fresh.connected());
 // Reboot loads our single checksummed NVS record, with no compiled-in credentials.
 radioReset();Setup boot;boot.begin("player","Setup","setup-password",false,0);
 assert(boot.hasSaved()&&!boot.apActive()&&boot.busy());boot.tick(1);
 assert(WiFi.requested==oldSSID&&WiFi.requestedPassword==oldPassword);
 link(boot,oldSSID,100);assert(boot.connected()&&writes==1);
 // A wrong candidate preserves the last good profile, opens recovery, and restores the old network.
 assert(boot.request("Wrong network","wrong-password"));boot.tick(200);
 assert(nvs==good&&boot.apActive());boot.tick(15200);assert(boot.busy()&&nvs==good);
 boot.tick(15201);assert(WiFi.requested==oldSSID);
 link(boot,oldSSID,15300);assert(boot.connected()&&boot.apActive()&&nvs==good);
 assert(std::string(boot.message()).find("failed")!=std::string::npos);
 assert(std::string(boot.message()).find("wrong-password")==std::string::npos);
 boot.tick(60000);assert(boot.apActive()); // Failed test cannot auto-close the recovery hotspot.
 // A stale old connection to the SAME SSID cannot validate a changed password.
 WiFi.disconnectWorks=false;auto beforeWrites=writes;unsigned beforeBegins=WiFi.begins;
 assert(boot.request(oldSSID,"new-password"));boot.tick(60001);boot.tick(60002);
 assert(writes==beforeWrites&&WiFi.begins==beforeBegins&&nvs==good);
 boot.tick(62001);assert(nvs==good&&writes==beforeWrites);
 WiFi.disconnectWorks=true;boot.tick(62002);link(boot,oldSSID,62100);
 // A successful new connection plus failed NVS write leaves the saved profile intact.
 failWrite=true;assert(boot.request("New network","new-password"));boot.tick(63000);
 link(boot,"New network",63100);assert(boot.connected()&&boot.apActive()&&nvs==good);
 assert(std::string(boot.savedSSID())==oldSSID&&std::string(boot.message()).find("saving failed")!=std::string::npos);
 failWrite=false;
 // Explicit boot recovery keeps setup open while reconnecting to the saved router.
 radioReset();Setup forced;forced.begin("player","Setup","setup-password",true,0);
 forced.tick(1);link(forced,oldSSID,100);forced.tick(60000);
 assert(forced.connected()&&forced.apActive()&&nvs==good);
 assert(forced.requestClose()&&forced.apActive());forced.tick(60001);assert(!forced.apActive());
 // Runtime network loss reopens setup, retries in the background, then closes after recovery.
 WiFi.state=WL_DISCONNECTED;forced.tick(61000);forced.tick(61001);forced.tick(76001);
 assert(forced.apActive()&&!forced.connected()&&nvs==good);
 forced.tick(106001);forced.tick(106002);link(forced,oldSSID,106100);
 assert(forced.connected()&&forced.apActive());forced.tick(136100);assert(!forced.apActive());
 // Scanning is asynchronous and excludes overlapping connection attempts.
 assert(forced.startScan()&&forced.scanning());assert(!forced.request("New","new-password"));
 WiFi.scanResult=2;forced.tick(137000);assert(!forced.scanning());
 // Corrupt or incompatible records fall back to setup without erasing any NVS namespace.
 radioReset();nvs[4]^=1;auto damaged=nvs;Setup corrupt;corrupt.begin("player","Setup","setup-password",false,0);
 assert(!corrupt.hasSaved()&&corrupt.apActive()&&nvs==damaged);
 // A first-time failed candidate is cancelled, not allowed to associate later unsaved.
 radioReset();nvs.clear();Setup empty;empty.begin("player","Setup","setup-password",false,0);
 assert(empty.request("Unreachable","test-password"));empty.tick(100);
 auto disconnects=WiFi.disconnects;empty.tick(15100);
 assert(!empty.busy()&&!empty.hasSaved()&&empty.apActive()&&nvs.empty()&&WiFi.disconnects>disconnects);
 std::cout<<"Wi-Fi: first boot, exact SSID preservation, reboot persistence, stale connections, bad credentials, NVS rollback, recovery and asynchronous scanning passed\n";
}
'''
if __name__=='__main__':
    with tempfile.TemporaryDirectory(prefix='player-wifi-test-') as directory:
        path=Path(directory)
        for name,content in [('WiFi.h',wifi),('Preferences.h',preferences),('DNSServer.h',dns)]:
            (path/name).write_text(content)
        cpp=path/'wifi.cpp';binary=path/'wifi'
        cpp.write_text(checks)
        subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',f'-I{path}',f'-I{root}',str(cpp),'-o',str(binary)],check=True)
        subprocess.run([str(binary)],check=True)
