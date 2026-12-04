#pragma once
#include <driver/i2s_std.h>
#include <esp_rom_gpio.h>
#include <soc/gpio_sig_map.h>
#include <cmath>
#include "player_controls.h"

// The music library owns I2S0 for its lifetime. Rain owns I2S1, initialized
// without GPIO assignments. Only this class changes the existing GPIO output
// matrix while the music decoder is stopped. No library internals are accessed.
class ContinuousRain {
public:
  static constexpr uint32_t sampleRate = 24000;
  static constexpr size_t blockFrames = 256;
  bool begin(int bclk, int ws, int data) {
    if (channel_) return true;
    bclk_=bclk; ws_=ws; data_=data;
    i2s_chan_config_t config=I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1,I2S_ROLE_MASTER);
    config.dma_desc_num=8; config.dma_frame_num=blockFrames; config.auto_clear=true;
    lastError_=i2s_new_channel(&config,&channel_,nullptr);
    if (lastError_!=ESP_OK) { channel_=nullptr; return false; }
    i2s_std_config_t standard={};
    standard.clk_cfg=I2S_STD_CLK_DEFAULT_CONFIG(sampleRate);
    standard.slot_cfg=I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,I2S_SLOT_MODE_STEREO);
    standard.gpio_cfg.mclk=I2S_GPIO_UNUSED; standard.gpio_cfg.bclk=I2S_GPIO_UNUSED;
    standard.gpio_cfg.ws=I2S_GPIO_UNUSED; standard.gpio_cfg.dout=I2S_GPIO_UNUSED;
    standard.gpio_cfg.din=I2S_GPIO_UNUSED;
    lastError_=i2s_channel_init_std_mode(channel_,&standard);
    if (lastError_!=ESP_OK) { i2s_del_channel(channel_); channel_=nullptr; return false; }
    for (unsigned i=0;i<sampleRate/2;++i) generator_.sample();
    return true;
  }
  bool ready() const { return channel_!=nullptr; }
  bool active() const { return active_; }
  esp_err_t lastError() const { return lastError_; }
  uint64_t framesWritten() const { return writtenBytes_/8; }
  void setVolume(int percent) {
    percent=percent<0?0:percent>100?100:percent;
    targetGain_=percent==0?0.0f:std::pow(10.0f,playerVolumeDb(percent/100.0f)/20.0f);
  }
  void setPaused(bool paused) { paused_=paused; }
  bool start(int percent) {
    if (!ready()) return false;
    if (active_) { setVolume(percent); paused_=false; return true; }
    setVolume(percent); gain_=0; paused_=false; pending_=offset_=0; writtenBytes_=0;
    lastError_=i2s_channel_enable(channel_);
    if (lastError_!=ESP_OK) return false;
    route(true); active_=true; return true;
  }
  // One bounded write per control-task update. Keep partial blocks on timeout;
  // never discard samples, restart the generator, or use a finite file counter.
  bool render() {
    if (!active_) return true;
    if (offset_==pending_) {
      constexpr float gainStep=1.0f/(sampleRate*0.03f);
      for (size_t i=0;i<blockFrames;++i) {
        float target=paused_?0.0f:targetGain_;
        float delta=target-gain_;
        gain_+=std::fabs(delta)<=gainStep?delta:(delta>0?gainStep:-gainStep);
        int32_t sample=int32_t(std::lround(float(generator_.sample())*gain_*65536.0f));
        samples_[2*i]=samples_[2*i+1]=sample;
      }
      pending_=sizeof(samples_); offset_=0;
    }
    size_t written=0;
    lastError_=i2s_channel_write(channel_,reinterpret_cast<uint8_t *>(samples_)+offset_,pending_-offset_,&written,20);
    offset_+=written; writtenBytes_+=written;
    return lastError_==ESP_OK || lastError_==ESP_ERR_TIMEOUT;
  }
  void stop() {
    if (!active_) return;
    // Fade to zero and push silence through the short DMA queue before handing
    // the amplifier back to music. A held/stuck driver cannot block forever.
    paused_=true;
    for (unsigned i=0;i<14;++i) if (!render()) break;
    lastError_=i2s_channel_disable(channel_);
    active_=false; pending_=offset_=0; gain_=0;
    route(false);
  }
private:
  void route(bool rain) {
    esp_rom_gpio_connect_out_signal(bclk_,rain?I2S1O_BCK_OUT_IDX:I2S0O_BCK_OUT_IDX,false,false);
    esp_rom_gpio_connect_out_signal(ws_,rain?I2S1O_WS_OUT_IDX:I2S0O_WS_OUT_IDX,false,false);
    esp_rom_gpio_connect_out_signal(data_,rain?I2S1O_SD_OUT_IDX:I2S0O_SD_OUT_IDX,false,false);
  }
  i2s_chan_handle_t channel_=nullptr;
  esp_err_t lastError_=ESP_OK;
  int bclk_=4,ws_=5,data_=6;
  bool active_=false,paused_=false;
  float gain_=0,targetGain_=0;
  RainGenerator generator_;
  int32_t samples_[blockFrames*2]={};
  size_t pending_=0,offset_=0;
  uint64_t writtenBytes_=0;
};
