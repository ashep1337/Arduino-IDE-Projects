// g++ -std=c++11 -Wall -Wextra -Werror tests/test_controls.cpp -o /tmp/simple_player_controls
#include "../player_controls.h"
#include <cassert>
#include <cmath>
#include <iostream>

int main() {
  int volume=0;
  for (int expected : {20,40,60,80,100,0}) { volume=nextVolumePercent(volume); assert(volume==expected); }
  assert(nextVolumePercent(50)==70 && nextVolumePercent(90)==100 && nextVolumePercent(100)==0);
  float previousGain=0;
  for (int percent=0;percent<=100;++percent) {
    float gain=percent==0 ? 0.0f : std::pow(10.0f,playerVolumeDb(percent/100.0f)/20.0f);
    if (percent>0) assert(gain>previousGain);
    assert(gain>=0 && gain<=1);
    previousGain=gain;
  }
  assert(playerVolumeDb(0.5f)==-20.0f && playerVolumeDb(1.0f)==0.0f);
  assert(std::abs(std::pow(10.0f,playerVolumeDb(0.2f)/20.0f)-0.0251189f)<0.00001f);
  ButtonDebounce button; button.begin(false,0);
  assert(!button.update(true,1)); assert(!button.update(false,3)); assert(!button.update(true,6));
  assert(!button.update(true,30)); assert(button.update(true,31));
  assert(!button.update(true,500)); // Holding never repeats.
  assert(!button.update(false,501)); assert(!button.update(true,505));
  assert(!button.update(false,510)); assert(!button.update(false,535));
  assert(!button.update(true,540)); assert(button.update(true,565));
  button.begin(true,0); assert(!button.update(true,100)); // Held at boot is not a press.
  button.begin(false,0xFFFFFFE0u); assert(!button.update(true,0xFFFFFFF0u));
  assert(button.update(true,12)); // Millisecond counter wrap.
  RainGenerator rain; double energy=0,sum=0; int peak=0;
  for (unsigned i=0;i<24000*60;++i) {
    int sample=rain.sample(); peak=std::max(peak,std::abs(sample)); sum+=sample; energy+=double(sample)*sample;
  }
  double rms=std::sqrt(energy/(24000*60));
  assert(peak>1000 && peak<32000 && rms>1000 && rms<15000);
  assert(std::abs(sum/(24000*60))<100);
  std::cout<<"Button debounce, mixed volume steps, 100-level gain curve, mute and rain generator passed\n";
}
