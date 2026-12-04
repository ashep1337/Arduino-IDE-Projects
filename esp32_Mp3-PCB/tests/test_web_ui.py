"""Run the actual embedded UI in Chromium with simulated player responses."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parent.parent
html=(root/'esp32_Mp3-PCB.ino').read_text().split('R"rawliteral(',1)[1].split(')rawliteral";',1)[0]
fixture=r'''<script>
const originalTimeout=window.setTimeout.bind(window);
window.setTimeout=(fn,ms,...args)=>originalTimeout(fn,ms===8000?50:ms,...args);
let device={firmware:'simple-player-v2.5',internetRevision:1,lastUrl:'https://radio.example/live.mp3',activeUrl:'',connecting:false,audioReady:true,psramBytes:8388608,audioMessage:'Audio ready',state:'playing',vol:40,pos:20,dur:200,file:'test.mp3',mode:'music',source:'sd',sd:true,flash:true,rain:true,busy:false,revision:1,flashFree:6000000,flashTotal:10000000,flashMessage:'Onboard filesystem mounted.',rainMessage:'Continuous rain ready; no SD card or onboard files required.'};
let posts=[],hung=false,lastUpload=null;
let wifiDevice={state:'connected',connected:true,connecting:false,saved:true,ssid:'Home',savedSSID:'Home',targetSSID:'Home',ip:'192.0.2.10',rssi:-45,ap:false,apSSID:'ESP32-Audio',apIP:'192.168.4.1',message:'Connected',scanState:'idle',networks:[]};
let wifiLastRequest=null,wifiReject=false;
let presets={lastUrl:device.lastUrl,revision:1,maxFavorites:10,favorites:[]};
window.confirm=()=>true;
window.fetch=async(path,options={})=>{
 if(hung)return new Promise((resolve,reject)=>options.signal.addEventListener('abort',()=>reject(new DOMException('aborted','AbortError')),{once:true}));
 const url=new URL(path,'http://device');
 if(options.body)for(const [key,value]of options.body)url.searchParams.set(key,value);
 if(options.method==='POST'){
  posts.push(path);
  if(url.pathname==='/api/wifi/save'){
   wifiLastRequest={path,body:options.body};
   if(wifiReject)return{ok:false,text:async()=>'Invalid network settings'};
   wifiDevice.connecting=true;wifiDevice.ap=true;wifiDevice.targetSSID=options.body.get('ssid');wifiDevice.message='Testing connection';
  }
  if(url.pathname==='/api/wifi/scan')wifiDevice.networks=[{ssid:'Home network ',rssi:-40,secure:true},{ssid:'<img src=x onerror=alert(1)>',rssi:-50,secure:false}];
  if(url.pathname==='/api/wifi/close')wifiDevice.ap=false;
  if(url.pathname==='/api/volume')device.vol=Number(url.searchParams.get('v'));
  if(url.pathname==='/api/seek')device.pos=Number(url.searchParams.get('seconds'));
  if(url.pathname==='/api/mode'){device.mode=url.searchParams.get('mode');device.file=device.mode==='rain'?'Built-in rain':'test.mp3'}
  if(url.pathname==='/api/internet/play'){
   device.mode='internet';device.state='playing';device.activeUrl=url.searchParams.get('url');device.lastUrl=device.activeUrl;device.file='radio.example';presets.lastUrl=device.lastUrl;presets.revision++;device.internetRevision=presets.revision;
  }
  if(url.pathname==='/api/internet/favorite'){
   const station={name:url.searchParams.get('name'),url:url.searchParams.get('url')};const old=presets.favorites.find(x=>x.url===station.url);
   if(old)old.name=station.name;else presets.favorites.push(station);
   presets.lastUrl=station.url;device.lastUrl=station.url;presets.revision++;device.internetRevision=presets.revision;
  }
  if(url.pathname==='/api/internet/unfavorite'){
   presets.favorites=presets.favorites.filter(x=>x.url!==url.searchParams.get('url'));presets.revision++;device.internetRevision=presets.revision;
  }
  if(url.pathname==='/api/pause')device.state='paused';
  if(url.pathname==='/api/play'){device.state='playing';if(url.searchParams.has('file')){device.mode='music';device.file=url.searchParams.get('file');device.source=url.searchParams.get('source')}}
 }
 let result=url.pathname==='/api/wifi'?JSON.stringify(wifiDevice):url.pathname==='/api/internet'?JSON.stringify(presets):url.pathname==='/api/status'?JSON.stringify(device):url.pathname==='/api/files'?JSON.stringify([{name:url.searchParams.get('source')==='flash'?'onboard.mp3':'test.mp3',size:1234}]):'Accepted';
 return{ok:true,text:async()=>result};
};
window.XMLHttpRequest=class{
 constructor(){this.upload={}}
 open(method,url){this.url=url}
 send(body){lastUpload={url:this.url,body};originalTimeout(()=>{this.status=200;this.responseText='Upload complete';this.onload()},10)}
};
</script>'''
harness=r'''<script>
(async()=>{
 const assert=(x,msg)=>{if(!x)throw Error(msg)},settle=()=>new Promise(r=>originalTimeout(r,20));
 try{
  await settle();await poll();await loadFiles();
  assert(!$('#seek').disabled&&$('#seek').value==='20','timeline shows position');
  assert($('#device').textContent.includes('Continuous rain ready; no SD card or onboard files required.'),'separate onboard storage and rain status visible');
  device.audioReady=false;device.audioMessage='PSRAM unavailable';await poll();
  assert($('#pp').disabled&&$('#rain-mode').disabled&&$('#prev').disabled,'failed audio init disables playback');
  assert(!$('#pick').disabled&&!$('#vol').disabled,'uploads and volume selection remain usable');
  assert($('#device').textContent.includes('PSRAM unavailable'),'initialization error is visible');
  device.audioReady=true;await poll();
  assert(!document.querySelector('#repair-rain'),'continuous rain requires no file repair action');
  seek.onpointerdown();seek.value=83;seek.oninput();device.pos=24;await poll();
  assert(seek.value==='83'&&$('#elapsed').textContent==='1:23','poll preserves dragged timeline');
  await seek.onchange();assert(device.pos===83&&!seekDrag,'release seeks exactly once');
  device.state='paused';await poll();seek.value=120;await seek.onchange();assert(device.state==='paused'&&device.pos===120,'seeking does not request unpause');
  device.flash=false;device.sd=false;await poll();assert(!$('#rain-mode').disabled,'rain is available with both storage devices absent');
  await $('#rain-mode').onclick();await poll();assert(device.mode==='rain'&&$('#seek').disabled&&$('#prev').disabled,'rain mode disables seeking and track navigation');
  device.flash=true;device.sd=true;await $('#music-mode').onclick();device.state='playing';await poll();assert(!$('#seek').disabled,'music restores timeline');
  volume.value=50;volume.oninput();await volume.onchange();device.vol=70;await poll();
  await new Promise(r=>originalTimeout(r,140));assert(device.vol===70&&$('#vol').value==='70','stale volume timer cannot overwrite button step');
  device.vol=100;await poll();device.vol=0;await poll();assert($('#volv').textContent==='Mute','physical wrap to mute renders');
  $('#library-source').value='flash';await $('#library-source').onchange();await loadFiles();
  assert($('#list').textContent.includes('onboard.mp3'),'flash library lists onboard files');
  await $('#list .name').onclick();await poll();assert(device.source==='flash'&&device.file==='onboard.mp3','onboard track starts through existing player');
  upload([new File(['audio'],'new.mp3',{type:'audio/mpeg'})]);await settle();
  assert(lastUpload.url==='/api/upload?source=flash','drop upload targets selected flash library');
  assert(!uploading,'upload releases controls');

  // Internet recalls the saved URL without clobbering text while the user types.
  await $('#internet-mode').onclick();await poll();
  assert(!$('#internet-panel').hidden&&$('#music-mode').classList.contains('active')===false,'Internet is a distinct source');
  assert($('#stream-url').value==='https://radio.example/live.mp3','saved URL is prefilled');
  $('#stream-url').value='https://radio.example/new.mp3?x=1&y=2';$('#stream-url').oninput();
  await poll();assert($('#stream-url').value.includes('new.mp3'),'poll preserves unfinished URL edits');
  $('#station-name').value='<img src=x onerror=alert(1)>';$('#station-name').oninput();
  await $('#favorite-save').onclick();await poll();
  assert($('#stations').textContent.includes('<img src=x onerror=alert(1)>')&&!$('#stations img'),'favorite names render as text');
  assert($('#station-count').textContent.includes('1/10'),'favorite list count updates');
  await $('#stations button[data-play]').onclick();await poll();
  assert(device.activeUrl==='https://radio.example/new.mp3?x=1&y=2'&&device.mode==='internet','quick select preserves URL query parameters');
  assert($('#seek').disabled&&$('#prev').disabled&&$('#next').disabled,'Internet cannot seek or advance local tracks');
  assert(!$('#vol').disabled&&!$('#pp').disabled,'Internet retains volume and play/pause controls');
  await $('#stations .del').onclick();await poll();
  assert(presets.favorites.length===0&&presets.lastUrl.includes('new.mp3'),'removing favorite preserves last URL');
  assert($('#stream-url').value===presets.lastUrl,'last URL remains available after removal');
  await $('#music-mode').onclick();await poll();

  await loadWiFi();assert($('#wifi-ssid').value==='Home','saved SSID prefilled, no password');
  assert($('#wifi-password').value===''&&!$('#wifi-password').getAttribute('value'),'saved password is never put into the page');
  $('#wifi-toggle').onclick();assert($('#network').open,'Wi-Fi settings can be opened from player');
  await $('#wifi-scan').onclick();await loadWiFi();
  assert($('#wifi-networks').textContent.includes('<img src=x onerror=alert(1)>')&&!$('#wifi-networks img'),'scanned SSIDs are text, not HTML');
  $('#wifi-networks').value='Home network ';$('#wifi-networks').onchange();
  assert($('#wifi-ssid').value==='Home network ','scan selection preserves significant SSID spaces');
  $('#wifi-password').value='test-password ';
  await $('#wifi-form').onsubmit({preventDefault(){}});
  assert(wifiLastRequest.path==='/api/wifi/save'&&!wifiLastRequest.path.includes('?'),'credentials use a POST body, never query string');
  assert(wifiLastRequest.body.get('ssid')==='Home network '&&wifiLastRequest.body.get('password')==='test-password ','submitted credentials preserve spaces');
  assert($('#wifi-password').value===''&&$('#wifi-save').disabled,'queued save clears password and prevents overlapping tests');
  wifiDevice.connected=true;wifiDevice.connecting=false;wifiDevice.message='Connected and saved';await loadWiFi();
  assert($('#wifi-link').href==='http://192.0.2.10/'&&!$('#wifi-close').disabled,'connection result offers the new network address');
  wifiReject=true;$('#wifi-password').value='test-password';
  await $('#wifi-form').onsubmit({preventDefault(){}});await poll();
  assert($('#wifi-message').textContent==='Invalid network settings','save errors survive status rendering');
  wifiReject=false;$('#wifi-open').checked=true;$('#wifi-open').onchange();
  assert($('#wifi-password').disabled&&!$('#wifi-password').required,'open network is an explicit choice');
  await $('#wifi-form').onsubmit({preventDefault(){}});
  assert(wifiLastRequest.body.get('open')==='1'&&wifiLastRequest.body.get('password')==='','open-network submission has no password');
  wifiDevice.connecting=false;wifiDevice.connected=true;await loadWiFi();await $('#wifi-close').onclick();
  assert(!wifiDevice.ap,'setup hotspot can close after connecting');
  hung=true;await poll();assert(!polling&&$('#state').textContent==='Offline','stalled status request times out');
  hung=false;await poll();assert(!polling&&$('#state').textContent.includes('Music'),'poll recovers');
  const done=document.createElement('pre');done.id='result';done.textContent='ALL TESTS PASSED';document.body.append(done);
 }catch(error){const done=document.createElement('pre');done.id='result';done.textContent='FAILED: '+error.stack;document.body.append(done)}
})();
</script>'''
with tempfile.TemporaryDirectory(prefix='simple-player-browser-') as directory:
 page=Path(directory)/'test.html'
 page.write_text(html.replace('<script>',fixture+'<script>',1).replace('</body>',harness+'</body>'))
 result=subprocess.run(['chromium','--headless','--no-sandbox','--disable-gpu','--disable-background-networking','--no-first-run',f'--user-data-dir={directory}/profile','--virtual-time-budget=10000','--dump-dom',page.as_uri()],capture_output=True,text=True,timeout=40)
 if '<pre id="result">ALL TESTS PASSED</pre>' not in result.stdout:
  marker=result.stdout.rfind('<pre id="result">')
  print(result.stdout[marker:marker+2000] if marker>=0 else result.stderr[-2500:]);raise SystemExit(1)
 print('Player UI and Wi-Fi: scan selection, credential POST, connection status, password clearing, errors and hotspot controls passed')
