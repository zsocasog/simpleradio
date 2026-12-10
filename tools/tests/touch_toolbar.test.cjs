// Replay the LCD routing and inactivity timers with an instrumented display.
// Contact capture and geometry are exercised separately in touch_controls.cpp.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(path.join(__dirname, '../../src/display/display.cpp'), 'utf8');
const body = signature => source.split(signature + ' {')[1].split(/\r?\n\}/)[0];
const names = new Proxy({}, {get: (_, key) => key});
function harness(initial = 'Spectrum') {
  const views = [], posted = [], painted = [], pages = [], saves = [];
  const cfg = {displayFooterModeId:initial, revision:() => 5, frontLedEnabled:false};
  const c = vm.createContext({
    View:names, Action:names, DisplayFooterMode:names, AppConfig:{instance:()=>cfg},
    TouchSettings:{Save:names, Field:names, takeResult:()=>c.result, ledAvailable:()=>true, acknowledgeGuide:()=>c.acknowledgements++,
      submit:(field, value)=>{saves.push([field,value]);return true;}},
    TouchControls:{target:(view)=>['Disabled','InlineVolume'].includes(view) ? 'None' : c.action, choiceAt:()=>c.choice,
      footerVolumeValue:{contains:()=>c.onValue},guideClose:{contains:()=>c.overClose}},
    TouchPanel:{Contact:names,read:()=>({contact:'Single',id:1,x:50,y:100})},
    StationManager:{instance:()=>({})}, InputController:{instance:()=>({postTouch:cmd=>{posted.push(cmd.action);return c.enqueue;}})},
    gesture:{down:false,sentSteps:0,update(_contact, hit){views.push(hit.view);return {action:hit.action,value:hit.item};}},
    now:10000, lastPoll:0, TOUCH_TIMEOUT_MS:8500, SCREEN_W:480, SCREEN_H:320,
    millis:()=>c.now, touchReady:true, hasRenderedModel:true, lastModel:{apMode:false,volume:35},
    touchStandby:false,idleBlanked:false,idleClockActive:false,idleGuardBlanked:false,panelSleeping:false,
    stationPickerActive:false, touchVolumeOpen:false, volumePopupUntil:0, popupVolume:0,
    isVolumeScreenActive:()=>c.volumePopupUntil>c.now, dismissVolumePopupNow(){c.volumePopupUntil=0;c.touchVolumeOpen=false;},
    temporaryToolbar:false,toolbarBaseKey:initial,touchActivityMs:0,lastActivityMs:0,
    playerVolumeDragging:()=>Boolean(c.dragging),footerVolume:{active:false,touch(){this.active=true;}},paintedVolumeMix:-1,
    pendingGuide:false,touchGuideVisible:false,acknowledgements:0,enqueue:true,
    touchGuideRequested:{exchange(value){const old=c.pendingGuide;c.pendingGuide=value;return old;}},
    footerKeyFor:mode=>mode,lastFooterMode:initial,
    playerLayout:{active:()=>c.moving,target:0}, ART_GROWTH:28, moving:false, touchPage:'Player', submittedPage:'Player',
    settingsSaveError:false,settingsRevision:5,result:'Idle',choice:0,
    touchSettingsOpen:()=>c.touchPage!=='Player', closeTouchSettings(){c.touchPage='Player';c.touchActivityMs=c.now;},
    drawTouchSettings:()=>pages.push(c.touchPage), renderCurrent:()=>painted.push(c.footerMode())
  });
  const js = code => code.replace(/^#(?:if HAS_TOUCH|endif).*$/gm,'').replace(/::/g,'.')
    .replace('static uint32_t lastPoll = 0;', '')
    .replace('TouchControls.Target target;', "const target = {view:'Disabled', action:'None', item:-1};")
    .replace(/\bconst (?:auto|bool|uint8_t|uint32_t|int) /g,'const ')
    .replace(/\bauto&? /g,'let ').replace(/\bint next/g,'let next');
  vm.runInContext('function footerMode(){'+js(body('static DisplayFooterMode footerMode()'))+'\n}',c);
  vm.runInContext('function footerRenderKey(){'+js(body('static uint8_t footerRenderKey()'))+'\n}',c);
  vm.runInContext('function finishTouchGuide(){'+js(body('static void finishTouchGuide()'))+'\n}',c);
  vm.runInContext('function poll(){'+js(body('void Display::pollTouch()'))+'\n}',c);
  const poll=(action='None',ms=17)=>{c.action=action;c.now+=ms;c.poll();return views.at(-1);};
  const paint=()=>{c.lastFooterMode=c.footerRenderKey();};
  return {c,cfg,poll,paint,posted,painted,pages,saves};
}

test('the first guide and a web replay wait for the player, keep the selected footer and accept dismiss, tap or drag',()=>{
  const h=harness('Off'); h.c.pendingGuide=true; h.c.idleBlanked=true;
  assert.equal(h.poll(),'Standby'); assert.equal(h.c.pendingGuide,true);
  h.c.idleBlanked=false; assert.equal(h.poll('Reveal'),'Disabled'); h.paint();
  h.c.overClose=true; h.poll('Reveal'); assert.equal(h.c.acknowledgements,1);
  assert.equal(h.c.footerMode(),'Off'); h.paint(); h.c.overClose=false;
  h.c.pendingGuide=true; h.poll(); h.paint();
  h.poll('Reveal'); assert.equal(h.c.temporaryToolbar,true); assert.equal(h.c.acknowledgements,2);
  h.paint(); h.poll('Dismiss'); h.paint();
  h.c.pendingGuide=true; h.poll(); h.paint(); h.c.enqueue=false;
  h.poll('PlayerVolume'); assert.equal(h.c.touchGuideVisible,true);
  h.c.enqueue=true; h.poll('PlayerVolume'); assert.equal(h.c.touchGuideVisible,false);
  assert.equal(h.c.acknowledgements,3); assert.equal(h.cfg.displayFooterModeId,'Off');
});

test('a tap reveals over Off, touches wait for the painted bar, and repeated station steps keep it open',()=>{
  const {c,cfg,poll,paint,posted,painted}=harness('Off');
  assert.equal(poll('Reveal'),'Player'); assert.equal(c.footerMode(),'Controls');
  assert.equal(poll('Next'),'Disabled'); c.moving=true; paint();
  assert.equal(poll('Next'),'Disabled'); c.moving=false;
  assert.equal(poll('Next'),'Toolbar'); poll('Previous'); assert.deepEqual(posted,['Next','Previous']);
  poll('Dismiss'); assert.equal(c.footerMode(),'Off'); assert.equal(cfg.displayFooterModeId,'Off');
  assert.deepEqual(painted,[]); // Only renderFooterConfigFrame may resize this player.
});
test('temporary controls expire, pinned controls survive taps and inactivity, and missing touch falls back',()=>{
  const h=harness('DateTime'); h.poll('Reveal'); h.paint(); h.poll('None',8501);
  assert.equal(h.c.footerMode(),'DateTime');
  const p=harness('Controls'); p.poll('Dismiss'); p.poll('None',30000);
  assert.equal(p.c.footerMode(),'Controls'); p.c.touchReady=false;
  assert.equal(p.c.footerMode(),'Spectrum'); assert.equal(p.cfg.displayFooterModeId,'Controls');
});
test('volume opens without an audio command, returns to the bar and an IR/Web footer choice takes effect',()=>{
  const h=harness(); h.poll('Reveal'); h.paint(); h.poll('Volume');
  assert.equal(h.c.popupVolume,35); assert.deepEqual(h.posted,[]);
  assert.equal(h.poll('Louder',1000),'Volume'); assert.deepEqual(h.posted,['Louder']);
  h.poll('Back'); assert.equal(h.poll(),'Toolbar');
  h.cfg.displayFooterModeId='Off'; h.poll(); assert.equal(h.c.footerMode(),'Off');
});
test('gear opens explicit choices, Off returns via the small artwork and failed writes stay on the chooser',()=>{
  const h=harness('Controls'); h.poll('Settings'); h.poll('FooterChoices');
  assert.deepEqual(h.pages,['Settings','FooterChoices']);
  h.c.choice=8; h.poll('SelectChoice'); assert.deepEqual(h.saves,[['Footer',8]]);
  h.c.result='Failed'; h.poll(); assert.equal(h.c.settingsSaveError,true);
  assert.equal(h.c.touchPage,'FooterChoices'); h.c.result='Saved'; h.cfg.displayFooterModeId='Off'; h.poll();
  assert.deepEqual(h.painted,['Controls']); assert.equal(h.c.touchPage,'Player'); assert.equal(h.c.footerMode(),'Off');
});

test('only the visible footer percentage opens volume, and covered controls take no taps',()=>{
  const h=harness('Controls'); h.c.footerVolume.active=true;
  assert.equal(h.poll('Next'),'InlineVolume'); assert.deepEqual(h.posted,[]);
  h.c.onValue=true;
  h.poll(); assert.equal(h.c.volumePopupUntil,0);
  h.c.paintedVolumeMix=128; assert.equal(h.poll(),'InlineVolume');
  assert.equal(h.c.touchVolumeOpen,true); assert.equal(h.c.popupVolume,35); assert.deepEqual(h.posted,[]);
});

test('a volume drag from Off keeps its original player target while artwork is shrinking',()=>{
  const h=harness('Off'); h.c.gesture.start={view:'Player'}; h.c.dragging=true;
  assert.equal(h.poll(),'Player'); assert.equal(h.c.footerVolume.active,true);
  h.c.moving=true; assert.equal(h.poll(),'Player');
  h.c.dragging=false; assert.equal(h.poll(),'InlineVolume');
  assert.equal(h.cfg.displayFooterModeId,'Off'); assert.equal(h.c.temporaryToolbar,false);
});

test('a fresh swipe can reverse the return to expanded artwork without tapping hidden controls',()=>{
  const h=harness('Off'); h.c.moving=true; h.c.playerLayout.target=28;
  assert.equal(h.poll('Reveal'),'Player'); assert.equal(h.c.temporaryToolbar,false);
  h.c.dragging=true; assert.equal(h.poll(),'Player'); assert.equal(h.c.footerVolume.active,true);
});

function volumeFrames(mode) {
  const paints=[],restores=[];
  const c=vm.createContext({
    mode, DisplayFooterMode:names, millis:()=>1000,
    playerLayout:{position:0,active:()=>c.moving},
    footerVolume:{active:true,frame(){if (c.finished) this.active=false; return c.mix;}},
    footerMode:()=>c.mode, audioFooterMode:()=>['Spectrum','Vu'].includes(c.mode),
    PlayerState:{instance:()=>({tryVolume:()=>!c.busy})},
    paintedVolumeMix:-1, paintedVolumeLevel:-1, mix:255,
    paintFooterVolume:(_model,value,mix)=>paints.push([value,mix]),
    drawFooterRegion:()=>restores.push(c.mode),
    vuBars:[9,17,4], renderedVuBars:[], VU_BAR_COUNT:3, vuBarsHaveSignal:()=>true,
    std:{copy_n:(src,count,dst)=>dst.splice(0,dst.length,...src.slice(0,count))},
    currentVuLayout:()=>c.mode, rememberVuLayout:style=>restores.push(style), resetRenderedVuMeter(){}
  });
  const render=body('static void renderInlineVolume(const DisplayModel& m)')
    .replaceAll('::','.').replace('const int mix','const mix').replace('uint8_t level','let level');
  vm.runInContext('function frame(m){'+render+'\n}',c);
  return {c,paints,restores,tick:(volume=48)=>c.frame({volume,playing:true})};
}

test('the footer waits for the artwork, keeps the painted level on contention and skips unchanged frames',()=>{
  const {c,paints,restores,tick}=volumeFrames('Off');
  c.playerLayout.position=28; tick();
  c.moving=true; c.playerLayout.position=0; tick(); assert.deepEqual(paints,[]);
  c.moving=false; tick(); tick(); c.busy=true; tick(12); assert.deepEqual(paints,[[48,255]]);
  c.busy=false; tick(0); tick(100); assert.deepEqual(paints.slice(-2),[[0,255],[100,255]]);
  c.finished=true; c.mix=0; tick(); assert.deepEqual(restores,[]); assert.equal(c.paintedVolumeMix,-1);
});

test('release hands live heights back to the audio renderer and restores the current non-audio footer',()=>{
  for (const mode of ['Vu','Spectrum','Controls','DateTime','Station','Volume']) {
    const {c,paints,restores,tick}=volumeFrames('Off');
    tick(); c.mode=mode; c.finished=true; c.mix=0; tick(); tick();
    assert.deepEqual(restores,[mode]);
    if (['Vu','Spectrum'].includes(mode)) {
      assert.deepEqual(paints,[[48,255],[48,0]]); assert.deepEqual(c.renderedVuBars,c.vuBars);
    } else assert.deepEqual(paints,[[48,255]]);
  }
});

test('LCD settings commit only the chosen fields and restore them after a write failure', () => {
  const dir=path.join(__dirname,'../../src/input');
  const options=fs.readFileSync(path.join(dir,'touch_settings.h'),'utf8');
  const program=fs.readFileSync(path.join(dir,'touch_settings.cpp'),'utf8');
  const config={displayFooterMode:'spectrum',displayVuStyle:'bars',themeAccent:'custom',themeCustomColor:'#123456',frontLedEnabled:false};
  const footers=Array.from(options.matchAll(/\{"(\w+)", (nullptr|"\w+"), &I18n/g), m=>({mode:m[1],style:m[2]==='nullptr'?null:JSON.parse(m[2])}));
  const themes=Array.from(options.matchAll(/\{"(\w+)", &I18n/g),m=>({key:m[1]}));
  const c=vm.createContext({Field:names,Save:names,config,footers,themes,available:true,storage:true,writes:0,applied:0,
    now:6000,millis:()=>c.now,lastGuideAttempt:0,guideAcknowledged:{value:false,load(){return this.value;},store(v){this.value=v;}},
    state:{value:'Pending',load(){return this.value;},store(v){this.value=v;}},
    AppConfig:{instance:()=>config}, StatusLed:{instance:()=>({applyConfig:()=>c.applied++})},
    selectedFooter:()=>footers.findIndex(f=>f.mode===config.displayFooterMode && (!f.style || f.style===config.displayVuStyle)),
    selectedTheme:()=>themes.findIndex(t=>t.key===config.themeAccent), ledAvailable:()=>c.available
  });
  config.applyJson=delta=>{Object.assign(config,delta);return true;};
  config.save=()=>{c.writes++;return c.storage;};
  const service=program.split('bool service(bool writable) {')[1].split(/\r?\n\}/)[0]
    .replaceAll('::','.').replace('auto& config = AppConfig.instance();','').replace('static uint32_t lastGuideAttempt = 0;','')
    .replace('JsonDocument change, previous;', 'const change={}, previous={};')
    .replaceAll('const auto&','const').replaceAll('bool(pendingChoice)','Boolean(pendingChoice)')
    .replace(/bool (changed|saved)/g,'let $1').replace('!previous.overflowed() && !change.overflowed()','true');
  vm.runInContext('function save(writable){'+service+'\n}',c);
  const choose=(field,index,writable=true)=>{c.state.store('Pending');c.pendingField=field;c.pendingChoice=index;return Boolean(c.save(writable));};
  assert.equal(choose('Footer',3),true); assert.equal(config.displayFooterMode,'vu'); assert.equal(config.displayVuStyle,'symmetric');
  assert.equal(choose('Footer',3),false); assert.equal(c.writes,1);
  assert.equal(choose('Footer',1),true); assert.equal(config.displayFooterMode,'controls');
  assert.equal(choose('Theme',1),true); assert.equal(choose('Theme',5),true);
  assert.equal(config.themeAccent,'custom'); assert.equal(config.themeCustomColor,'#123456');
  c.available=false; assert.equal(choose('Led',1),false); assert.equal(config.frontLedEnabled,false);
  c.available=true; assert.equal(choose('Led',1),true); assert.equal(config.frontLedEnabled,true);
  c.storage=false; assert.equal(choose('Footer',2),false); assert.equal(c.state.value,'Failed');
  assert.equal(config.displayFooterMode,'controls'); assert.equal(config.displayVuStyle,'symmetric');
  assert.equal(config.frontLedEnabled,true); assert.equal(c.applied,5);
  c.state.store('Idle'); c.guideAcknowledged.store(true);
  const before=c.writes; c.save(false); assert.equal(c.writes,before);
  c.save(true); assert.equal(config.touchGuideSeen,false); assert.equal(c.guideAcknowledged.load(),true);
  c.storage=true; c.now+=5001; c.save(true);
  assert.equal(config.touchGuideSeen,true); assert.equal(c.guideAcknowledged.load(),false);
  c.guideAcknowledged.store(true); c.save(true); assert.equal(c.writes,before+2);
  const storage=fs.readFileSync(path.join(dir,'../config/app_config.cpp'),'utf8');
  assert.ok(storage.includes('touchGuideSeen = doc["touchGuideSeen"] | false'));
  assert.ok(storage.includes('doc["touchGuideSeen"] = touchGuideSeen'));
});
