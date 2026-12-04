"""Exercise the actual rain driver with simulated I2S DMA and GPIO routing."""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parent.parent
stub=r'''
#pragma once
#include <cstdint>
#include <cstddef>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <vector>
using esp_err_t=int;
constexpr int ESP_OK=0,ESP_ERR_TIMEOUT=1,ESP_ERR_INVALID_STATE=2;
constexpr int I2S_NUM_1=1,I2S_ROLE_MASTER=1,I2S_GPIO_UNUSED=-1,I2S_DATA_BIT_WIDTH_32BIT=32,I2S_SLOT_MODE_STEREO=2;
struct FakeChannel{bool enabled=false;};using i2s_chan_handle_t=FakeChannel*;
struct i2s_chan_config_t{int id,role;unsigned dma_desc_num,dma_frame_num;bool auto_clear;};
struct i2s_std_config_t{struct Clock{unsigned rate;}clk_cfg;struct Slot{int bits,mode;}slot_cfg;struct Pins{int mclk,bclk,ws,dout,din;}gpio_cfg;};
#define I2S_CHANNEL_DEFAULT_CONFIG(id,role) i2s_chan_config_t{id,role,8,256,true}
#define I2S_STD_CLK_DEFAULT_CONFIG(rate) i2s_std_config_t::Clock{rate}
#define I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(bits,mode) i2s_std_config_t::Slot{bits,mode}
inline int routeSignals[50]={};
inline unsigned allocations=0,enables=0,disables=0;
inline bool failNew=false,failInit=false,failEnable=false;
inline size_t writeLimit=SIZE_MAX;
inline int writeResult=ESP_OK;
inline std::vector<int32_t> captured;
inline esp_err_t i2s_new_channel(const i2s_chan_config_t *cfg,i2s_chan_handle_t *tx,void*){
 assert(cfg->id==1&&cfg->dma_desc_num==8&&cfg->dma_frame_num==256&&cfg->auto_clear);
 ++allocations;if(failNew)return ESP_ERR_INVALID_STATE;*tx=new FakeChannel;return ESP_OK;
}
inline esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t,const i2s_std_config_t *cfg){
 assert(cfg->clk_cfg.rate==24000&&cfg->slot_cfg.bits==32&&cfg->slot_cfg.mode==2);
 assert(cfg->gpio_cfg.bclk==-1&&cfg->gpio_cfg.ws==-1&&cfg->gpio_cfg.dout==-1); // Music pins stay untouched during setup.
 return failInit?ESP_ERR_INVALID_STATE:ESP_OK;
}
inline esp_err_t i2s_del_channel(i2s_chan_handle_t handle){delete handle;return ESP_OK;}
inline esp_err_t i2s_channel_enable(i2s_chan_handle_t handle){++enables;if(failEnable)return ESP_ERR_INVALID_STATE;assert(!handle->enabled);handle->enabled=true;return ESP_OK;}
inline esp_err_t i2s_channel_disable(i2s_chan_handle_t handle){++disables;assert(handle->enabled);handle->enabled=false;return ESP_OK;}
inline esp_err_t i2s_channel_write(i2s_chan_handle_t handle,const void *src,size_t bytes,size_t *written,uint32_t timeout){
 assert(handle->enabled&&timeout==20);*written=writeResult==ESP_ERR_INVALID_STATE?0:std::min(bytes,writeLimit);
 const int32_t *samples=static_cast<const int32_t*>(src);
 captured.insert(captured.end(),samples,samples+*written/4);return writeResult;
}
'''
checks=r'''
#include "continuous_rain.h"
#include "pcb_pins.h"
#include <iostream>
#include <cmath>
void musicRoute(){routeSignals[4]=I2S0O_BCK_OUT_IDX;routeSignals[5]=I2S0O_WS_OUT_IDX;routeSignals[6]=I2S0O_SD_OUT_IDX;}
int main(){
 musicRoute();
 ContinuousRain rain;assert(rain.begin(4,5,6)&&rain.ready()&&!rain.active());
 assert(routeSignals[4]==I2S0O_BCK_OUT_IDX&&allocations==1);
 assert(rain.start(60)&&rain.active()&&routeSignals[4]==I2S1O_BCK_OUT_IDX);
 for(unsigned i=0;i<120*24000/256;++i)assert(rain.render());
 assert(rain.framesWritten()==120*24000); // Cross two former loop boundaries with no restart.
 assert(enables==1&&disables==0);
 double before=0,after=0;
 for(unsigned frame=60*24000-256;frame<60*24000;++frame)before+=std::abs(double(captured[frame*2]));
 for(unsigned frame=60*24000;frame<60*24000+256;++frame)after+=std::abs(double(captured[frame*2]));
 assert(before>1e8&&after>1e8); // No minute-boundary fade or silence.
 for(size_t i=0;i<captured.size();i+=2)assert(captured[i]==captured[i+1]);
 rain.setPaused(true);for(int i=0;i<5;++i)assert(rain.render());
 for(size_t i=captured.size()-512;i<captured.size();++i)assert(captured[i]==0);
 auto frames=rain.framesWritten();rain.setPaused(false);for(int i=0;i<5;++i)assert(rain.render());
 assert(rain.framesWritten()>frames&&enables==1); // Resume never reopens the channel.
 rain.setVolume(0);for(int i=0;i<5;++i)assert(rain.render());
 for(size_t i=captured.size()-512;i<captured.size();++i)assert(captured[i]==0);
 rain.stop();assert(!rain.active()&&routeSignals[4]==I2S0O_BCK_OUT_IDX&&routeSignals[5]==I2S0O_WS_OUT_IDX&&routeSignals[6]==I2S0O_SD_OUT_IDX);
 for(int i=0;i<200;++i){assert(rain.start(40));assert(rain.render());rain.stop();assert(routeSignals[6]==I2S0O_SD_OUT_IDX);}
 assert(allocations==1); // Repeated mode changes reuse the initialized channel.
 // Partial timeout writes must produce precisely the same samples as full writes.
 ContinuousRain full;assert(full.begin(4,5,6));captured.clear();assert(full.start(40));
 for(int i=0;i<8;++i)assert(full.render());
 auto expected=captured;full.stop();
 ContinuousRain partial;assert(partial.begin(4,5,6));captured.clear();assert(partial.start(40));
 writeLimit=128;writeResult=ESP_ERR_TIMEOUT;
 for(int i=0;i<128;++i)assert(partial.render());
 assert(captured==expected&&partial.framesWritten()==2048);
 writeLimit=0;frames=partial.framesWritten();assert(partial.render()&&partial.framesWritten()==frames);
 writeLimit=SIZE_MAX;writeResult=ESP_ERR_INVALID_STATE;assert(!partial.render());partial.stop();assert(routeSignals[6]==I2S0O_SD_OUT_IDX);
 writeResult=ESP_OK;
 ContinuousRain unavailable;failNew=true;assert(!unavailable.begin(4,5,6)&&!unavailable.ready()&&!unavailable.start(30));failNew=false;
 ContinuousRain badInit;failInit=true;assert(!badInit.begin(4,5,6)&&!badInit.ready());failInit=false;
  ContinuousRain badEnable;assert(badEnable.begin(4,5,6));failEnable=true;assert(!badEnable.start(50)&&!badEnable.active()&&routeSignals[6]==I2S0O_SD_OUT_IDX);
  failEnable=false;
  ContinuousRain pcb;assert(pcb.begin(I2S_BCLK,I2S_LRC,I2S_DOUT));
  assert(pcb.start(40)&&routeSignals[8]==I2S1O_BCK_OUT_IDX&&routeSignals[9]==I2S1O_WS_OUT_IDX&&routeSignals[10]==I2S1O_SD_OUT_IDX);
  assert(pcb.render());pcb.stop();
  assert(routeSignals[8]==I2S0O_BCK_OUT_IDX&&routeSignals[9]==I2S0O_WS_OUT_IDX&&routeSignals[10]==I2S0O_SD_OUT_IDX);
 std::cout<<"Continuous 120-second synthesis, 200 output handoffs, pause/mute ramps, partial writes and I2S failures passed\n";
}
'''
with tempfile.TemporaryDirectory(prefix='continuous-rain-') as directory:
 directory=Path(directory);(directory/'driver').mkdir();(directory/'soc').mkdir()
 (directory/'driver/i2s_std.h').write_text(stub)
 (directory/'esp_rom_gpio.h').write_text('#pragma once\ninline void esp_rom_gpio_connect_out_signal(unsigned pin,unsigned sig,bool,bool){routeSignals[pin]=sig;}\n')
 (directory/'soc/gpio_sig_map.h').write_text('#pragma once\n#define I2S0O_BCK_OUT_IDX 22\n#define I2S0O_WS_OUT_IDX 24\n#define I2S0O_SD_OUT_IDX 25\n#define I2S1O_BCK_OUT_IDX 28\n#define I2S1O_WS_OUT_IDX 29\n#define I2S1O_SD_OUT_IDX 30\n')
 cpp=directory/'rain.cpp';binary=directory/'rain';cpp.write_text(checks)
 subprocess.run(['g++','-std=c++17','-O2','-Wall','-Wextra','-Werror',f'-I{directory}',f'-I{root}',str(cpp),'-o',str(binary)],check=True)
 subprocess.run([str(binary)],check=True)
