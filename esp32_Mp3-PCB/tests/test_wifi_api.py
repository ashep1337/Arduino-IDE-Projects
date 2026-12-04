"""Exercise the actual Wi-Fi HTTP handlers, including credential privacy."""
from pathlib import Path
import importlib.util
import json
import re
import subprocess
import tempfile

root=Path(__file__).resolve().parent.parent
spec=importlib.util.spec_from_file_location('wifi_fakes',root/'tests/test_wifi_setup.py')
fakes=importlib.util.module_from_spec(spec)
spec.loader.exec_module(fakes)
sketch=(root/'esp32_Mp3-PCB.ino').read_text()
functions=[]
for name in ['jsonEsc','handleWiFiStatus','handleWiFiSave','handleWiFiScan','handleWiFiClose']:
    start=re.search(r'^static [^\n]+\b'+name+r'\(',sketch,re.M).start()
    functions.append(sketch[start:sketch.index('\n}\n',start)+3])
prefix=r'''
#include <cassert>
#include <atomic>
#include <map>
#include <string>
#include <iostream>
#include "wifi_setup.h"
struct String:std::string {
 using std::string::string;using std::string::operator=;
 String()=default;String(const std::string &s):std::string(s){}
 String(long n):std::string(std::to_string(n)){}
 size_t length()const{return size();}
};
PlayerWiFi networkSetup;
std::atomic<bool> uploadRequested{false};
const char *AP_SSID="ESP32-Audio";
struct FakeServer {
 std::map<std::string,String> args;int code=0;String body;
 String arg(const char *name){return args[name];}
 void send(int status,const char*,const String &text){code=status;body=text;}
}server;
void sendJson(const String &body){server.send(200,"application/json",body);}
'''
checks=r'''
int main(){
 networkSetup.begin("player",AP_SSID,"setup-password",false,0);
 server.args={{"ssid","Exact SSID "},{"password","password-with-space "},{"open","0"}};
 handleWiFiSave();assert(server.code==202&&WiFi.begins==0&&writes==0);
 assert(server.body.find("password-with-space")==std::string::npos);
 networkSetup.tick(1);assert(WiFi.requested=="Exact SSID "&&WiFi.requestedPassword=="password-with-space ");
 WiFi.link("Exact SSID ");networkSetup.tick(2);
 handleWiFiStatus();assert(server.code==200);
 assert(server.body.find("\"password\"")==std::string::npos&&server.body.find("password-with-space")==std::string::npos);
 assert(server.body.find("\"savedSSID\":\"Exact SSID \"")!=std::string::npos);
 std::cout<<server.body<<"\n";
 auto old=nvs;auto begins=WiFi.begins;
 server.args={{"ssid","New SSID"},{"password","tiny"},{"open","0"}};
 handleWiFiSave();assert(server.code==400&&nvs==old&&WiFi.begins==begins);
 server.args["ssid"]=String(std::string("Bad\0Name",8));server.args["password"]="valid-password";
 handleWiFiSave();assert(server.code==400);
 server.args["ssid"]="New SSID";server.args["password"]=String(std::string("secret\0xx",9));
 handleWiFiSave();assert(server.code==400);
 server.args["password"]="";handleWiFiSave();assert(server.code==400);
 server.args["open"]="1";uploadRequested=true;handleWiFiSave();assert(server.code==409&&!networkSetup.busy());
 uploadRequested=false;handleWiFiSave();assert(server.code==202&&networkSetup.busy());
 handleWiFiScan();assert(server.code==409);
 handleWiFiClose();assert(server.code==409); // Can't close recovery mid-test.
 networkSetup.tick(3);assert(WiFi.requestedPassword.empty());
 WiFi.link("New SSID");networkSetup.tick(4);
 handleWiFiScan();assert(server.code==202&&networkSetup.scanning());
 WiFi.scanResult=1;networkSetup.tick(5);handleWiFiStatus();
 assert(server.body.find("Scanned network ")!=std::string::npos);
 handleWiFiClose();assert(server.code==202&&networkSetup.apActive());
 networkSetup.tick(6);assert(!networkSetup.apActive());
}
'''
with tempfile.TemporaryDirectory(prefix='player-wifi-api-') as directory:
    path=Path(directory)
    for name,content in [('WiFi.h',fakes.wifi),('Preferences.h',fakes.preferences),('DNSServer.h',fakes.dns)]:
        (path/name).write_text(content)
    cpp=path/'api.cpp';binary=path/'api'
    cpp.write_text(prefix+'\n'.join(functions)+checks)
    subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',f'-I{path}',f'-I{root}',str(cpp),'-o',str(binary)],check=True)
    result=subprocess.run([str(binary)],check=True,capture_output=True,text=True)
    status=json.loads(result.stdout)
    assert status['savedSSID']=='Exact SSID ' and status['connected']
    assert 'password' not in status
    print('Wi-Fi HTTP: queued POST, exact credentials, open-network choice, upload exclusion, scans, close and password-free status JSON passed')
