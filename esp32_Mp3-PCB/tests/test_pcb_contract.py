"""Check the actual GPIO contract and amplifier gating, optionally against KiCad."""
from pathlib import Path
import os
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parent.parent
sketch = (root / "esp32_Mp3-PCB.ino").read_text()
header = (root / "pcb_pins.h").read_text()
pins = {name: int(value) for name, value in re.findall(r"\b(\w+)\s*=\s*(\d+)", header)}
expected = dict(SD_CS=4, SD_MOSI=5, SD_SCK=6, SD_MISO=7,
                I2S_BCLK=8, I2S_LRC=9, I2S_DOUT=10, AMP_ENABLE=11,
                LED_DATA=12, BTN_MODE=13, BTN_NEXT=14, BTN_VOLUME=15,
                BTN_LIGHT=16, SD_DETECT=17, USB_PRESENT=18)
assert all(pins[name] == value for name, value in expected.items())
assert len(set(expected.values())) == len(expected)
setup = sketch[sketch.index("void setup() {"):]
assert setup.index("digitalWrite(AMP_ENABLE, LOW)") < setup.index("Serial.begin")
assert "digitalRead(SD_DETECT) == HIGH" in setup
assert "next.update(digitalRead(BTN_NEXT) == LOW" in sketch
audio_task = sketch[sketch.index("static void audioTask("):sketch.index("static void buttonTask(")]
assert audio_task.index("audioLoop()") < audio_task.index("updateAmplifier()")
close = sketch[sketch.index("static void closePlayback()"):sketch.index("static bool startInternet(", sketch.index("static void closePlayback()"))]
assert close.index("setAmplifierEnabled(false)") < close.index("rainOutput.stop()")

project = os.environ.get("SOUNDMACHINE_PCB_PROJECT")
if project:
    netlist = ET.parse(Path(project) / "esp32_sound_machine.net").getroot()
    nets = {net.attrib["name"]: net for net in netlist.findall("./nets/net")}
    names = {"I2S_LRC": "I2S_LRCLK", "LED_DATA": "LED_DATA_3V3", "SD_SCK": "SD_SCK_IO"}
    for name, gpio in expected.items():
        nodes = nets[names.get(name, name)].findall("node")
        assert any(n.attrib["ref"] == "U1" and
                   n.attrib.get("pinfunction", "").split("_")[0] == f"IO{gpio}"
                   for n in nodes), (name, gpio)
    print("All 15 firmware GPIO assignments match the KiCad netlist")

types = sketch[sketch.index("enum PlayState"):sketch.index("// Network identity")]
start = sketch.index("static void setAmplifierEnabled(")
end = sketch.index("static void audioLoop()", start)
helpers = sketch[start:end]
cpp = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <string>
#include <iostream>
#include "pcb_pins.h"
using String = std::string;
constexpr int LOW=0, HIGH=1;
bool enabled=false;
void digitalWrite(int pin,int level){assert(pin==11);enabled=level==HIGH;}
''' + types + r'''
PlayerStatus player;
std::atomic<bool> uploadOwned{false};
struct FakeAudio{bool running=false;bool isRunning(){return running;}}audio;
struct FakeRain{
  bool running=false;uint64_t frames=0;
  bool active(){return running;}uint64_t framesWritten(){return frames;}
}rainOutput;
''' + helpers + r'''
int main(){
  setAmplifierEnabled(false);assert(!enabled);
  player.audioReady=true;player.state=ST_PLAYING;player.volume=40;
  updateAmplifier();assert(!enabled);
  audio.running=true;updateAmplifier();assert(enabled);
  player.volume=0;updateAmplifier();assert(!enabled);
  player.volume=40;player.state=ST_PAUSED;updateAmplifier();assert(!enabled);
  player.state=ST_PLAYING;uploadOwned=true;updateAmplifier();assert(!enabled);
  uploadOwned=false;player.mode=MODE_INTERNET;player.connecting=true;
  updateAmplifier();assert(!enabled);
  player.connecting=false;updateAmplifier();assert(enabled);
  player.mode=MODE_RAIN;updateAmplifier();assert(!enabled);
  rainOutput.running=true;updateAmplifier();assert(!enabled);
  rainOutput.frames=256;updateAmplifier();assert(enabled);
  player.audioReady=false;updateAmplifier();assert(!enabled);
  player.audioReady=true;player.state=ST_STOPPED;updateAmplifier();assert(!enabled);
  std::cout<<"PCB pin contract and real amplifier GPIO gating passed\n";
}
'''
with tempfile.TemporaryDirectory(prefix="pcb-contract-") as directory:
    path = Path(directory)
    (path / "contract.cpp").write_text(cpp)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    f"-I{root}", str(path / "contract.cpp"), "-o", str(path / "contract")],
                   check=True)
    subprocess.run([str(path / "contract")], check=True)
