const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const test=require('node:test');
const root=path.resolve(__dirname,'../..');
const app=fs.readFileSync(path.join(root,'data/app.js'),'utf8');
const html=fs.readFileSync(path.join(root,'data/index.html'),'utf8');
const attrs=tag=>Object.fromEntries([...tag.matchAll(/([\w-]+)="([^"]*)"/g)].map(m=>[m[1],m[2]]));
const sliders=[...html.matchAll(/<input\b[^>]*type="(?:range|color)"[^>]*>/g)].map(m=>attrs(m[0]));
const fields=app.match(/const playerSliderFields = \{[^]*?\n\};/)[0];
const names=['setValue','setText','sliderIsProtected','setConfigValue','beginSliderGesture','announceSliderEditing',
 'resetPlayerSliderCommits','trackSliderInput','finishSliderGesture','queuePlayerPreview','flushPlayerPreview',
 'sendPlayerControls','flushReleasedSliders','acknowledgePlayerSliders','acknowledgeConfigSliders','initSliderControls',
 'sendCommand','setVolume','changeVolume','numberValue','eqValue','setEq','mirrorEq','setBalance','syncBalance','mirrorBalance',
 'clampNumber','percentFrom255','balanceLabel','dbLabel','setPercentLabel','setRawPercentLabel',
 'syncEncoderSensitivity','syncIrSensitivity','syncTouchTiming','syncEqLabels','validHexColor','normalizeHexColor',
 'syncThemeCustomColorFromPicker','syncThemeCustomColorFromText','syncFrontLedColorFromPicker','syncFrontLedColorFromText',
 'frontLedLightMode','setFrontLedLightMode','collectConfig','postConfig','queueConfigSave','saveConfigNow',
 'applyConfigToUI','updateUI','timeToMinutes','minutesToTime'];
const functions=names.map(name=>{
 const found=app.match(new RegExp('(?:async )?function '+name+'\\([^]*?\\n\\}'));
 assert.ok(found,name);return found[0];
}).join('\n');
const settle=()=>new Promise(resolve=>setImmediate(resolve));
function target(){
 const listeners=new Map();
 return {listeners,addEventListener(type,fn,capture=false){if(!listeners.has(type))listeners.set(type,[]);listeners.get(type).push({fn,capture});},
  fire(type,event={}){const e={type,preventDefault(){},...event};for(const {fn} of [...listeners.get(type)||[]].sort((a,b)=>Number(b.capture)-Number(a.capture)))fn(e);}};
}
function harness({live=true,hold=false}={}){
 const nodes=new Map(),timers=new Map(),frames=[],requests=[],replies=[],statuses=[];
 let clock=0,nextTimer=1;
 for(const m of html.matchAll(/<[\w-]+\b[^>]*\bid="([^"]+)"[^>]*>/g)){
  const a=attrs(m[0]);const node={...target(),id:a.id,type:a.type||'',checked:false,disabled:false,textContent:'',
   style:{},dataset:{},classList:{add(){},remove(){},toggle(){}},setAttribute(){}};
  let value=a.value||'';Object.defineProperty(node,'value',{get:()=>value,set:v=>{value=String(v);}});
  nodes.set(a.id,node);
 }
 const context=vm.createContext({console,Map,Set,Object,Number,String,Math,URLSearchParams,
  document:{...target(),getElementById:id=>nodes.get(id),querySelectorAll:()=>sliders.map(s=>nodes.get(s.id))},
  window:target(),WebSocket:{OPEN:1},themePresets:{green:{}},irActions:[],
  t:(_key,fallback)=>fallback,
  setTimeout:(fn,delay)=>{const id=nextTimer++;timers.set(id,{fn,at:clock+delay});return id;},
  clearTimeout:id=>timers.delete(id),clearInterval(){},
  setConfigSaveState:state=>statuses.push(state),
  updateIrPanel(){},syncEncoderControls(){},syncDisplayFooterMode(){},
  syncDisplayIdleMode(){},syncFrontLedControls(){},syncThemeAccent(){},syncVolumeCurve(){},
  applyThemeAccent(){},normalizeThemeAccent:v=>v||'green',
  updatePlayButtons(){},renderStations(){},syncStationPlayButtons(){},updateCover(){},streamConnectionMessage:()=>''});
 context.fetch=(url,options)=>{
  const values=Object.fromEntries(options.body);requests.push({url,values});
  const reply=()=>({ok:true,json:async()=>Object.fromEntries(Object.entries(values).map(([k,v])=>[k,/^-?\d+$/.test(v)?Number(v):v]))});
  return hold&&url==='/api/config/save'?new Promise(resolve=>replies.push(()=>resolve(reply()))):Promise.resolve(reply());
 };
 context.socket={readyState:1,send:text=>frames.push(JSON.parse(text))};
 vm.runInContext([
  'let ws=socket,configSaveTimer,configSaveStatusTimer,configSaving=false,configSavePending=false,deferredConfigAction={};',
  'let configSaveDeferred=false,sliderRevision=0,playerPreviewTimer=null,playerPreviewPending={},sliderEditAnnounced=false;',
  'const sliderGestures=new Map(),sliderDirty=new Map();',fields,
  'let currentConfig={},configLoaded=false,irPollTimer,selectedIrAction="",playing=false,currentStationId=-1;',
  'let hardwareCapabilities={transientPlayerControls:'+live+',encoder2:{available:false},frontRgbLed:{logoLight:true,ringLight:true,continuousVolume:true}};',
  'const $=id=>document.getElementById(id);',functions,'initSliderControls();'
 ].join('\n'),context);
 const defaults={brightness:128,dayBrightness:255,nightBrightness:16,displayIdleBrightness:16,touchDoubleTapMs:240,
  encoderSensitivity:8,irSensitivity:40,frontLedBrightness:128,frontLedStandbyBrightness:13,
  frontLedRingEnabled:true,frontLedStandbyMode:'display',frontLedStandbyColor:'#dca84f',frontLedVolumeAlways:false,
  frontLedLogoMode:'sync',frontLedLogoBrightness:128,frontLedLogoColor:'#dca84f',
  frontLedLogoStandbyMode:'sync',frontLedLogoStandbyBrightness:13,frontLedLogoStandbyColor:'#dca84f',
  themeCustomColor:'#a9f7bf',frontLedColor:'#a9f7bf',themeAccent:'custom'};
 context.applyConfigToUI(defaults);context.updateUI({volume:50,eqLow:0,eqMid:0,eqHigh:0,balance:0,stationId:-1,playing:true});
 function fire(id,type,event={}){
  const node=nodes.get(id);node.fire(type,event);
  if(type==='input'){const s=sliders.find(s=>s.id===id);if(s.oninput)vm.runInContext('(function(){'+s.oninput+'}).call($('+JSON.stringify(id)+'))',context);}
 }
 return {context,nodes,timers,frames,requests,replies,statuses,fire,
  run:code=>vm.runInContext(code,context),
  input(id,value){nodes.get(id).value=value;fire(id,'input');},
  down(id,pointerId=1){fire(id,'pointerdown',{pointerId});},
  up(pointerId=1,type='pointerup'){context.document.fire(type,{pointerId});},
  async advance(ms){const end=clock+ms;for(;;){const first=[...timers].filter(([,v])=>v.at<=end).sort((a,b)=>a[1].at-b[1].at)[0];if(!first)break;clock=first[1].at;timers.delete(first[0]);first[1].fn();await settle();}clock=end;await settle();},
  saves:()=>requests.filter(r=>r.url==='/api/config/save'),
  commits:()=>frames.filter(f=>f.persist===true),
  previews:()=>frames.filter(f=>f.persist===false)};
}
const finalValue=s=>s.type==='color'?'#123456':s.min==='-12'?3:s.id==='soundBalance'?45:s.id==='encoderSensitivity'?5:s.id==='irSensitivity'?55:s.id==='touchDoubleTapMs'?330:75;
test('every range and native color control uses shared release handlers without input autosave',()=>{
 assert.equal(sliders.length,21);assert.equal(sliders.filter(s=>s.type==='range').length,16);
 for(const s of sliders){assert.doesNotMatch(s.oninput,/queueConfigSave|saveConfigNow/);assert.equal(s.onchange,undefined);assert.equal(s.onblur,undefined);}
 assert.match(app,/initSliderControls\(\);/);
});
test('ring modes save independently of the logo and keep legacy standby brightness',()=>{
 const h=harness();
 h.nodes.get('frontLedPower').checked=false;
 h.nodes.get('frontLedStandbyDisplay').checked=false;
 h.nodes.get('frontLedStandbySeparate').checked=true;
 h.nodes.get('frontLedStandbyCustom').checked=true;
 const data=h.context.collectConfig();
 assert.equal(data.frontLedRingEnabled,'0');
 assert.equal(data.frontLedStandbyMode,'custom');
 assert.equal(data.frontLedStandbyBrightness,'13');
 assert.equal(data.frontLedStandbyColor,'#dca84f');
 assert.equal(data.frontLedLogoMode,'sync');
 h.run('hardwareCapabilities.frontRgbLed.ringLight=false');
 const legacy=h.context.collectConfig();
 for(const name of ['frontLedRingEnabled','frontLedStandbyMode','frontLedStandbyColor']) assert.equal(name in legacy,false);
 assert.equal(legacy.frontLedStandbyBrightness,'13');
});
test('light switches round-trip all saved modes and preserve nested choices until reloaded',()=>{
 const h=harness();
 for(const [prefix,modes] of [
  ['frontLedStandby',['display','sync','theme','custom','off']],
  ['frontLedLogo',['sync','theme','custom','off']],
  ['frontLedLogoStandby',['sync','theme','custom','off']]
 ]){
  for(const mode of modes){
   h.context.setFrontLedLightMode(prefix,mode);
   assert.equal(h.context.collectConfig()[prefix+'Mode'],mode);
  }
  h.nodes.get(prefix+'Power').checked=true;
  assert.equal(h.context.collectConfig()[prefix+'Mode'],'custom');
  const link=h.nodes.get(prefix+(prefix==='frontLedStandby'?'Display':'Sync'));
  link.checked=true;
  assert.equal(h.context.collectConfig()[prefix+'Mode'],prefix==='frontLedStandby'?'display':'sync');
  link.checked=false;
  assert.equal(h.context.collectConfig()[prefix+'Mode'],'custom');
 }
});
test('a late settings response does not undo a second LED switch change',()=>{
 const h=harness();
 h.run('hardwareCapabilities.frontRgbLed.volumeCue=true');
 const config=h.run('currentConfig');
 h.nodes.get('frontLedStandbyDisplay').checked=false;
 h.nodes.get('frontLedStandbySeparate').checked=true;
 h.nodes.get('frontLedLogoPower').checked=false;
 h.nodes.get('frontLedReverse').checked=true;
 h.run('configSavePending=true');
 h.context.applyConfigToUI(config);
 const data=h.context.collectConfig();
 assert.equal(data.frontLedStandbyMode,'theme');
 assert.equal(data.frontLedLogoMode,'off');
 assert.equal(data.frontLedReverse,'1');
});
test('continuous indication is opt-in and omitted when older firmware lacks it',()=>{
 const h=harness();
 assert.equal(h.context.collectConfig().frontLedVolumeAlways,'0');
 h.nodes.get('frontLedVolumeAlways').checked=true;
 assert.equal(h.context.collectConfig().frontLedVolumeAlways,'1');
 h.run('hardwareCapabilities.frontRgbLed.continuousVolume=false');
 assert.equal('frontLedVolumeAlways' in h.context.collectConfig(),false);
});
test('logo fields require compatible firmware and never submit a wiring draft',()=>{
 const h=harness();
 h.nodes.get('frontLedLogoCount').value=3;
 const data=h.context.collectConfig();
 assert.equal(data.frontLedLogoMode,'sync');
 assert.equal(data.frontLedLogoStandbyBrightness,'13');
 assert.equal('frontLedLogoCount' in data,false);
 h.run('hardwareCapabilities.frontRgbLed.logoLight=false');
 assert.equal(Object.keys(h.context.collectConfig()).some(key=>key.startsWith('frontLedLogo')),false);
});
test('touch timing shows the live gap and never sends it to firmware missing the field',()=>{
 const h=harness();
 assert.equal(h.nodes.get('touchDoubleTapMsValue').textContent,'240 ms');
 h.context.applyConfigToUI({touchDoubleTapMs:390});
 assert.equal(h.nodes.get('touchDoubleTapMsValue').textContent,'390 ms');
 h.context.applyConfigToUI({brightness:128});
 assert.equal('touchDoubleTapMs' in h.context.collectConfig(),false);
});
test('touch timing uses matching UI and firmware limits and survives save and load',()=>{
 const config=fs.readFileSync(path.join(__dirname,'../../src/config/app_config.cpp'),'utf8');
 const server=fs.readFileSync(path.join(__dirname,'../../src/web/web_server.cpp'),'utf8');
 const slider=sliders.find(s=>s.id==='touchDoubleTapMs');
 assert.deepEqual([slider.min,slider.max,slider.step,slider.value],['160','500','10','240']);
 assert.match(server,/setInt\("touchDoubleTapMs"\)/);
 assert.equal((config.match(/doc\["touchDoubleTapMs"\] = touchDoubleTapMs;/g)||[]).length,2);
 const normalize=config.match(/const int ms = constrain\(doc\["touchDoubleTapMs"\].*\r?\n\s+touchDoubleTapMs = .*?;/)[0]
   .replace('const int ms','const ms').replace('doc["touchDoubleTapMs"].as<int>()','input')
   .replace('touchDoubleTapMs =','return').replace('((ms + 5) / 10)','Math.floor((ms + 5) / 10)');
 const check=new Function('input','constrain',normalize);
 const clamp=(n,min,max)=>Math.min(max,Math.max(min,n));
 assert.deepEqual([-1,160,244,245,500,700].map(n=>check(n,clamp)),[160,160,240,250,500,500]);
});
test('all configuration sliders and color pickers wait through long pauses and save once on release',async()=>{
 for(const s of sliders.filter(s=>!['volume','soundEqLow','soundEqMid','soundEqHigh','soundBalance'].includes(s.id))){
  const h=harness();if(s.type==='range')h.down(s.id);
  h.input(s.id,finalValue(s));await h.advance(2000);assert.equal(h.saves().length,0,s.id);
  if(s.type==='range')h.up();else h.fire(s.id,'change');
  h.fire(s.id,'change');h.fire(s.id,'blur');await h.advance(140);
  assert.equal(h.saves().length,1,s.id);assert.equal(h.saves()[0].values[s.id],String(finalValue(s)),s.id);
 }
});
test('volume, all EQ bands and balance preview live without persistent commands, then commit once',async()=>{
 for(const s of sliders.filter(s=>['volume','soundEqLow','soundEqMid','soundEqHigh','soundBalance'].includes(s.id))){
  const h=harness();h.down(s.id);h.input(s.id,finalValue(s));await h.advance(80);
  assert.equal(h.previews().length,1,s.id);assert.equal(h.commits().length,0);
  await h.advance(2000);assert.equal(h.commits().length,0);assert.equal(h.saves().length,0);
  h.up();h.fire(s.id,'change');h.fire(s.id,'blur');await h.advance(300);
  assert.equal(h.commits().length,1,s.id);assert.equal(h.saves().length,0,s.id);
 }
});
test('continuous motion is throttled rather than silenced until the pointer stops',async()=>{
 const h=harness();h.down('volume');
 for(let i=0;i<20;++i){h.input('volume',i+10);await h.advance(16);}
 assert.ok(h.previews().length>=3&&h.previews().length<=4);
 assert.equal(h.commits().length,0);h.up();assert.equal(h.commits().length,1);
 assert.equal(h.commits()[0].volume,29);
});
test('keyboard repeat and key release do not save; Enter commits the adjustment',async()=>{
 for(const id of ['brightness','volume']){
  const h=harness();h.fire(id,'keydown',{key:'ArrowRight'});
  for(const value of [110,120,130]){h.input(id,value);h.fire(id,'change');await h.advance(300);}
  assert.equal(h.saves().length,0,id);assert.equal(h.commits().length,0,id);
  h.context.document.fire('keyup',{key:'ArrowRight'});await settle();await h.advance(140);
  assert.equal(h.saves().length+h.commits().length,0,id);
  h.fire(id,'keydown',{key:'Enter'});await h.advance(140);
  assert.equal(h.saves().length+h.commits().length,1,id);
 }
});

test('all ranges keep separate keyboard taps together until Enter or focus leaves',async()=>{
 for(const s of sliders.filter(s=>s.type==='range')) for(const boundary of ['enter','blur']){
  const h=harness();
  for(const key of ['ArrowLeft','ArrowRight','ArrowUp','ArrowDown','PageUp','PageDown','Home','End']){
   h.fire(s.id,'keydown',{key});h.input(s.id,finalValue(s));h.fire(s.id,'change');
   h.context.document.fire('keyup',{key});await h.advance(1000);
   assert.equal(h.saves().length+h.commits().length,0,s.id+' '+key);
  }
  if(boundary==='enter')h.fire(s.id,'keydown',{key:'Enter'});else h.fire(s.id,'blur');
  await h.advance(200);assert.equal(h.saves().length+h.commits().length,1,s.id+' '+boundary);
  h.fire(s.id,'change');h.fire(s.id,'blur');h.context.document.fire('keyup',{key:'Enter'});
  await h.advance(1000);assert.equal(h.saves().length+h.commits().length,1,s.id+' duplicate');
 }
});

test('a native blur/change while any range pointer is still held cannot save',async()=>{
 for(const s of sliders.filter(s=>s.type==='range')){
  const h=harness();h.down(s.id,12);h.input(s.id,finalValue(s));
  h.fire(s.id,'blur');h.fire(s.id,'change');h.run('saveConfigNow()');await h.advance(2000);
  assert.equal(h.saves().length+h.commits().length,0,s.id);
  h.up(12);h.fire(s.id,'change');await h.advance(200);
  // Config saves deferred by another control may accompany the player commit.
  assert.equal(h.commits().length,['volume','soundEqLow','soundEqMid','soundEqHigh','soundBalance'].includes(s.id)?1:0,s.id);
  assert.equal(h.saves().length,1,s.id);
 }
});
test('pointer cancel, release outside the slider, and blur share one commit',async()=>{
 for(const type of ['pointerup','pointercancel','windowblur']){
  const h=harness();h.down('brightness',7);h.input('brightness',201);
  if(type==='windowblur')h.context.window.fire('blur');else h.up(7,type);
  h.fire('brightness','blur');h.fire('brightness','change');await h.advance(140);
  assert.equal(h.saves().length,1,type);
 }
});
test('pointer click without an edit causes no save',async()=>{
 const h=harness();h.down('brightness');h.up();h.fire('brightness','change');h.fire('brightness','blur');await h.advance(1000);
 assert.equal(h.saves().length,0);assert.equal(h.commits().length,0);
});
test('right click does not start an editor session',()=>{
 const h=harness();h.fire('brightness','pointerdown',{pointerId:1,button:2});
 assert.equal(h.frames.length,0);
});
test('backgrounding a touch page commits once instead of leaving an editor session active',async()=>{
 const h=harness();h.down('brightness');h.input('brightness',201);
 h.context.document.hidden=true;h.context.document.fire('visibilitychange');
 h.fire('brightness','blur');await h.advance(140);assert.equal(h.saves().length,1);
 assert.equal(h.frames.at(-1).controlEdit,false);
});
test('an in-flight config reply cannot replace a newer drag value or save mid-drag',async()=>{
 const h=harness({hold:true});h.down('brightness');h.input('brightness',20);h.up();await h.advance(140);
 assert.equal(h.saves().length,1);
 h.down('encoderSensitivity');h.input('encoderSensitivity',5);
 h.replies.shift()();await settle();assert.equal(h.nodes.get('encoderSensitivity').value,'5');
 await h.advance(1000);assert.equal(h.saves().length,1);
 h.up();await h.advance(140);assert.equal(h.saves().length,2);
 assert.equal(h.saves()[1].values.encoderSensitivity,'5');h.replies.shift()();await settle();
});
test('an unrelated config save waits for the final active slider',async()=>{
 const h=harness();h.down('volume',1);h.input('volume',66);h.down('brightness',2);h.input('brightness',200);
 h.run('saveConfigNow()');h.up(1);await h.advance(1000);
 h.context.updateUI({playing:true,stationId:-1,volume:66,eqLow:0,eqMid:0,eqHigh:0,balance:0});
 assert.equal(h.saves().length,0);assert.equal(h.commits().length,0);
 h.up(2);await h.advance(140);assert.equal(h.saves().length,1);assert.equal(h.commits().length,1);
});
test('a prior commit can be acknowledged during a new unchanged pointer hold',()=>{
 const h=harness();h.down('volume');h.input('volume',66);h.up();h.down('volume');
 h.context.updateUI({playing:true,stationId:-1,volume:66});h.up();
 h.context.updateUI({playing:true,stationId:-1,volume:42});
 assert.equal(h.nodes.get('volume').value,'42');assert.equal(h.commits().length,1);
});
test('a saved config revision clears pending state even during an unchanged pointer hold',async()=>{
 const h=harness({hold:true});h.down('brightness');h.input('brightness',20);h.up();await h.advance(140);
 h.down('brightness');h.replies.shift()();await settle();h.up();
 h.context.applyConfigToUI({brightness:88});assert.equal(h.nodes.get('brightness').value,'88');
});
test('stale player echoes cannot move edited or unacknowledged controls',()=>{
 const h=harness();h.down('volume');h.input('volume',66);
 const state={playing:true,stationId:-1,volume:50,eqLow:0,eqMid:0,eqHigh:0,balance:0};
 h.context.updateUI(state);assert.equal(h.nodes.get('volume').value,'66');
 h.up();h.context.updateUI(state);assert.equal(h.nodes.get('volume').value,'66');
 h.context.updateUI({...state,volume:66});h.context.updateUI({...state,volume:42});
 assert.equal(h.nodes.get('volume').value,'42');
});
test('reconnect resubmits released values; old firmware never gets live save traffic',async()=>{
 const h=harness();h.context.socket.readyState=0;h.down('volume');h.input('volume',72);await h.advance(80);h.up();
 assert.equal(h.commits().length,0);
 h.run('resetPlayerSliderCommits()');h.context.socket.readyState=1;h.run('flushPlayerPreview();flushReleasedSliders()');
 assert.equal(h.commits().length,1);assert.equal(h.commits()[0].volume,72);
 const old=harness({live:false});old.down('volume');old.input('volume',62);await old.advance(1000);
 assert.equal(old.frames.length,0);old.up();assert.equal(old.commits().length,1);
});
test('direct volume buttons discard obsolete queued preview values',async()=>{
 const h=harness();h.down('volume');h.input('volume',40);h.context.setVolume(75);await h.advance(80);h.up();
 assert.equal(h.previews().length,0);assert.equal(h.frames.filter(f=>f.volume===75).length,1);
});
test('zero standby brightness survives save acknowledgement and UI refresh',async()=>{
 const h=harness();h.down('displayIdleBrightness');h.input('displayIdleBrightness',0);h.up();await h.advance(140);
 assert.equal(h.nodes.get('displayIdleBrightness').value,'0');
});
test('device-side footer refresh preserves a locally edited brightness value',()=>{
 const h=harness();h.down('brightness');h.input('brightness',211);
 h.context.applyConfigToUI({brightness:80,displayFooterMode:'datetime',displayVuStyle:'classic'});
 assert.equal(h.nodes.get('brightness').value,'211');
 assert.equal(h.nodes.get('displayFooterMode').value,'datetime');
 assert.equal(h.nodes.get('displayVuStyle').value,'classic');
});

test('returning a config slider to its loaded value still commits once and releases editing protection',async()=>{
 for(const s of sliders.filter(s=>!['volume','soundEqLow','soundEqMid','soundEqHigh','soundBalance'].includes(s.id))){
  const h=harness(),original=h.nodes.get(s.id).value;
  h.down(s.id);h.input(s.id,finalValue(s));h.input(s.id,original);h.up();if(s.type==='color')h.fire(s.id,'change');await h.advance(140);
  assert.equal(h.saves().length,1,s.id);assert.equal(h.saves()[0].values[s.id],original,s.id);
  assert.equal(h.run('sliderDirty.has('+JSON.stringify(s.id)+')'),false,s.id);
 }
});
