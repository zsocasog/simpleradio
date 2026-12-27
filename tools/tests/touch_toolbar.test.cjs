// Replay the LCD routing and inactivity timers with an instrumented display.
// Contact capture and geometry are exercised separately in touch_controls.cpp.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(path.join(__dirname, '../../src/display/display.cpp'), 'utf8').replace(/\r\n/g,'\n');
const body = signature => source.split(signature + ' {')[1].split(/\r?\n\}/)[0];
const names = new Proxy({}, {get: (_, key) => key});
function harness(initial = 'Spectrum') {
  const views = [], posted = [], painted = [], pages = [], saves = [];
  const cfg = {displayFooterModeId:initial, revision:() => 5, frontLedEnabled:false, displayInvert:false,
    lcdFooterMode(){return this.displayFooterModeId;},
    autoBrightness:false,brightness:230,dayBrightness:185,nightBrightness:40,touchDoubleTapMs:240};
  const c = vm.createContext({
    View:names, Action:names, DisplayFooterMode:names, AppConfig:{instance:()=>cfg},
    TouchSettings:{Save:names, Field:names, takeResult:()=>c.result, ledAvailable:()=>true, acknowledgeGuide:()=>c.acknowledgements++,
      selectedFooter:()=>c.footerIndex,submit:(field, value)=>{saves.push([field,value]);return true;}},
    TouchControls:{target:(view)=>view==='Disabled' ? 'None' : view==='InlineVolume' &&
      !['Louder','Quieter','Mute','VolumeDrag','Dismiss'].includes(c.action) ? 'None' : c.action,
      volumeButtonAction:a=>['Louder','Quieter','Mute'].includes(a), choiceAt:()=>c.choice,
      footerGroupAt:()=>c.choice,footerGroupFor:i=>[2,3,4].includes(i)?1:0,brightnessModeAt:()=>c.choice,
      dragBrightness:(initial,dy)=>initial-dy,cycleFooter:(_,dir)=>dir===1?2:8,
      brightnessRowAt:()=>c.choice,brightnessValue:x=>x,
      guideTarget:()=>c.overClose?'DismissGuide':c.action,inGuide:a=>['GuideNext','GuidePrevious','DismissGuide'].includes(a),
      turnGuide:(page,a)=>(page+(a==='GuideNext'?1:4))%5},
    pairReports:[],TouchPanel:{Contact:names,retry:()=>c.panelResponds,read:()=>({contact:'Single',id:1,x:50,y:100}),
      recordPair:(reason,action)=>c.pairReports.push([reason,action]),
      recordSwipe:action=>c.swipes.push(action)},swipes:[],
    StationManager:{instance:()=>({})}, InputController:{instance:()=>({postTouch:cmd=>{posted.push(cmd.action);return c.enqueue;}})},
    gesture:{down:false,sentSteps:0,start:{},pair:{active:false},poll(_contact, hit,_id,_x,_y,_now,shortcuts,delay){
      c.delay=delay;c.allowShortcuts=shortcuts;views.push(hit.view);
      // Vertical drags are independent of whether the moving player accepts a tap.
      const action=c.dragging&&c.action==='PlayerVolume'?'PlayerVolume':hit.action;
      return {action,value:c.delta??hit.item};}},
    secondPoint:()=>({}),day:true,scheduledDaytime:()=>c.day,
    playerLight:{motion:{touch(){this.active=true;}}},clearPlayerFeedback(){c.footerVolume.active=false;c.playerLight.held=false;},
    drawFooterRegion(){},stopPlayerBrightness(){c.playerLight.held=c.playerLight.motion.active=false;},
    stopPlayerVolume(){c.footerVolume.active=false;},
    now:10000, lastPoll:0, TOUCH_TIMEOUT_MS:8500, SCREEN_W:480, SCREEN_H:320,
    millis:()=>c.now, touchReady:true, hasRenderedModel:true, lastModel:{apMode:false,volume:35},
    touchStandby:false,idleBlanked:false,idleClockActive:false,idleGuardBlanked:false,panelSleeping:false,
    stationPickerActive:false,
    showVolumeFeedback(now,previous,touch,toolbar=false){
      c.footerVolume.active=true;c.footerVolume.toolbar ||= toolbar;c.footerVolume.previous=previous;
      c.footerVolume.holdMs=c.footerVolume.toolbar?5000:touch?3000:2000;
      c.footerVolume.touchedAt=now;
    },
    temporaryToolbar:false,toolbarBaseKey:initial,touchActivityMs:0,lastActivityMs:0,
    playerVolumeDragging:()=>Boolean(c.dragging),footerVolume:{active:false,touch(){this.active=true;}},paintedVolumeMix:-1,
    pendingGuide:false,touchGuideVisible:false,touchGuidePage:0,acknowledgements:0,enqueue:true,
    touchGuideRequested:{store(value){c.pendingGuide=value;},exchange(value){const old=c.pendingGuide;c.pendingGuide=value;return old;}},
    footerKeyFor:mode=>mode,lastFooterMode:initial,
    playerLayout:{active:()=>c.moving,target:0}, ART_GROWTH:28, moving:false, touchPage:'Player', submittedPage:'Player',
    settingsSaveError:false,settingsRevision:5,result:'Idle',choice:0,
    footerIndex:0,footerGroup:0,drawFooterChoices:()=>pages.push('Group'+c.footerGroup),
    brightnessPreview:-1,brightnessDraws:[],drawBrightnessRow:(...args)=>c.brightnessDraws.push(args),
    touchSettingsOpen:()=>c.touchPage!=='Player', closeTouchSettings(){c.touchPage='Player';c.touchActivityMs=c.now;},
    drawTouchSettings:()=>pages.push(c.touchPage), renderCurrent:()=>painted.push(c.footerMode())
  });
  const js = code => code.replace(/^#(?:if HAS_TOUCH|endif).*$/gm,'').replace(/::/g,'.')
    .replace('static uint32_t lastPoll = 0;', '')
    .replace('TouchControls.Target target;', "const target = {view:'Disabled', action:'None', item:-1};")
    .replace(/\bconst (?:auto&?|bool|uint8_t|uint32_t|int) /g,'const ')
    .replace(/\bauto&? /g,'let ').replace(/\bint next/g,'let next');
  vm.runInContext('function footerMode(){'+js(body('static DisplayFooterMode footerMode()'))+'\n}',c);
  vm.runInContext('function footerRenderKey(){'+js(body('static uint8_t footerRenderKey()'))+'\n}',c);
  vm.runInContext('function finishTouchGuide(){'+js(body('static void finishTouchGuide()'))+'\n}',c);
  const preview=js(body('static void previewTouchBrightness(const AppConfig& config, const TouchControls::Command& command)'))
    .replace('using TouchSettings.Field;', 'const Field=TouchSettings.Field;');
  vm.runInContext('function previewTouchBrightness(config, command){'+preview+'\n}',c);
  const light=js(body('static void handlePlayerBrightness(const DisplayModel& m, const TouchControls::Command& command,\n                                   TouchSettings::Save saved, uint32_t now)'))
    .replace('using TouchSettings.Field;', 'const Field=TouchSettings.Field;');
  vm.runInContext('function handlePlayerBrightness(m,command,saved,now){'+light+'\n}',c);
  vm.runInContext('function poll(){'+js(body('void Display::pollTouch()'))+'\n}',c);
  const poll=(action='None',ms=17)=>{c.action=action;c.now+=ms;c.poll();return views.at(-1);};
  const paint=()=>{c.lastFooterMode=c.footerRenderKey();};
  return {c,cfg,poll,paint,posted,painted,pages,saves};
}

test('a late touch controller restores pinned controls and only requests unseen guidance',()=>{
  for (const seen of [false,true]) {
    const h=harness('Controls');
    h.cfg.touchGuideSeen=seen; h.c.touchReady=false; h.paint();
    assert.equal(h.c.footerMode(),'Spectrum'); h.poll(); assert.equal(h.c.touchReady,false);
    h.c.panelResponds=true; h.poll();
    assert.equal(h.c.touchReady,true); assert.equal(h.c.footerMode(),'Controls');
    assert.equal(h.c.pendingGuide,!seen); assert.deepEqual(h.posted,[]);
  }
});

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

test('all guide captions fit the LCD font without clipping in both resolutions',()=>{
  const font=fs.readFileSync(path.join(__dirname,'../../src/display/lcd_font_data.h'),'utf8')
    .split('kLcdFontSmallGlyphs[]')[1].split('};')[0];
  const glyphs=new Map([...font.matchAll(/\{0x([a-fA-F0-9]+),[^\n]+?, (\d+)\}/g)]
    .map(m=>[String.fromCodePoint(parseInt(m[1],16)),Number(m[2])]));
  for(const lang of ['en','hu','template']){
    const pack=fs.readFileSync(path.join(__dirname,'../../data/i18n',lang+'.js'),'utf8');
    const tips=[...pack.matchAll(/"TOUCH_GUIDE_([A-Z]+)": "([^"]+)"/g)];
    assert.equal(tips.length,12);
    for (const [,key,text] of tips) {
      const width=[...text].reduce((w,char)=>w+glyphs.get(char),0);
      for (const scale of [1,2/3]) {
        const available=['ONE','TWO'].includes(key)?80:scale===1?180:220;
        assert.ok(width<=Math.round(scale*available),lang+' '+key+' '+width);
      }
    }
  }
});

test('the guide pages stay on the footer and gestures are available on the player above it',()=>{
  const h=harness('Spectrum');const {c}=h;
  for(const action of ['CycleFooter','PlayerMute','CommitBrightness','TogglePlay','Next']) {
    c.footerVolume.active=false; h.paint(); c.pendingGuide=true; h.poll();h.paint();
    assert.equal(c.touchGuidePage,0);
    for (const page of [1,2,3,4,0]) {
      h.poll('GuideNext');assert.equal(c.touchGuidePage,page); assert.equal(c.allowShortcuts,false);
      assert.notEqual(c.footerRenderKey(),c.lastFooterMode); h.paint();
    }
    h.poll('GuidePrevious');assert.equal(c.touchGuidePage,4);h.paint();
    assert.equal(c.touchGuideVisible,true); h.poll(action);
    assert.equal(c.allowShortcuts,true); assert.equal(c.touchGuideVisible,false);
  }
  assert.equal(c.acknowledgements,5);
  assert.deepEqual(h.posted,['PlayerMute','TogglePlay','Next']);
});

test('a pending flash save does not start a zoom or cancel a temporary toolbar',()=>{
  const {c,cfg,poll,paint}=harness('Off');
  let committed='Off';
  cfg.lcdFooterMode=()=>committed;
  cfg.displayFooterModeId='Spectrum';
  assert.equal(c.footerMode(),'Off');
  assert.equal(poll('Reveal'),'Player'); paint();
  poll(); assert.equal(c.footerMode(),'Controls');
  committed='Spectrum';
  poll(); assert.equal(c.footerMode(),'Spectrum');
  assert.equal(c.temporaryToolbar,false);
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
test('the speaker opens on the player without an audio command and restores the underlying footer',()=>{
  const h=harness(); h.poll('Reveal'); h.paint(); h.poll('Volume');
  assert.equal(h.c.footerVolume.previous,35);assert.deepEqual(h.posted,[]);
  assert.equal(h.c.footerMode(),'Spectrum');assert.deepEqual(h.painted,[]);
  h.c.paintedVolumeMix=255;
  assert.equal(h.poll('Louder',1000),'InlineVolume'); assert.deepEqual(h.posted,['Louder']);
  assert.equal(h.c.footerVolume.holdMs,5000);
  h.poll('Dismiss');assert.equal(h.c.now-h.c.footerVolume.touchedAt,5000);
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

test('opening VU selects its group and switching categories never changes the saved footer',()=>{
  const h=harness('Controls'); h.c.footerIndex=3; h.cfg.touchDoubleTapMs=370;
  h.poll('Settings'); h.poll('FooterChoices');
  assert.equal(h.c.footerGroup,1); assert.equal(h.c.delay,370);
  h.c.choice=2; h.poll('FooterGroup'); assert.equal(h.pages.at(-1),'Group2');
  assert.deepEqual(h.saves,[]); h.c.choice=7; h.poll('SelectChoice');
  assert.deepEqual(h.saves,[['Footer',7]]);
});
test('brightness previews while dragging, cancels cleanly and saves just the released row',()=>{
  const h=harness('Controls'); const {c,cfg}=h;
  h.poll('Settings'); h.poll('ToggleInvert'); h.poll('Brightness');
  c.choice=1; h.poll('BrightnessMode');
  assert.deepEqual(h.saves,[['Invert',true],['AutoBrightness',1]]);
  cfg.autoBrightness=true;
  Object.assign(c.gesture,{start:{action:'BrightnessDrag',item:2},down:true,consumed:false,startX:100,dx:29,confirmedX:25});
  h.poll();h.poll();assert.equal(c.brightnessPreview,125);
  assert.deepEqual(c.brightnessDraws,[[2,125,40]]);
  c.gesture.consumed=true; h.poll(); assert.equal(c.brightnessPreview,-1);
  assert.deepEqual(c.brightnessDraws.at(-1),[2,40,125]); assert.equal(h.saves.length,2);
  c.gesture.consumed=false; h.poll(); c.gesture.down=false;
  c.previewTouchBrightness(cfg,{action:'BrightnessDrag',value:125});
  assert.deepEqual(h.saves.at(-1),['NightBrightness',125]);
  const paints=h.pages.length;
  c.result='Saved';h.poll(); assert.equal(c.brightnessPreview,-1);
  assert.equal(h.pages.length,paints);
  h.poll('Back'); assert.equal(c.touchPage,'Settings');
});
test('paired commands use the active schedule slot, save once on release and never post a station change',()=>{
  for(const [auto,day,field,value] of [[false,false,'Brightness',210],[true,true,'DayBrightness',165],[true,false,'NightBrightness',20]]){
    const h=harness('Spectrum'); h.cfg.autoBrightness=auto;h.c.day=day;
    h.c.gesture.down=true; h.c.delta=16; h.poll('PreviewBrightness'); h.c.delta=20;h.poll('PreviewBrightness');
    assert.equal(h.c.playerLight.level,value); assert.deepEqual(h.saves,[]);
    h.c.day=!day;h.c.gesture.down=false;h.poll('CommitBrightness');
    assert.deepEqual(h.saves,[[field,value]]); assert.deepEqual(h.posted,[]);
    h.c.result='Saved';h.poll();assert.equal(h.c.playerLight.saving,false);
  }
  const h=harness('Spectrum');h.c.delta=1;h.poll('CycleFooter');h.c.delta=-1;h.poll('CycleFooter');
  assert.deepEqual(h.saves,[['Footer',2],['Footer',8]]); assert.deepEqual(h.posted,[]);
  assert.deepEqual(h.c.swipes,['CycleFooter','CycleFooter']);
  h.poll('PlayerMute');assert.deepEqual(h.posted,['PlayerMute']);assert.equal(h.c.footerVolume.active,true);
});
test('only completed pair outcomes are forwarded to the panel diagnostics',()=>{
  const h=harness('Spectrum');
  h.poll('PreviewBrightness');
  assert.deepEqual(h.c.pairReports,[]);
  h.c.gesture.pairResult='brightness'; h.poll('CommitBrightness');
  h.c.gesture.pairResult='bad_report'; h.poll('None');
  h.c.gesture.pairResult=null; h.poll('None');
  assert.deepEqual(h.c.pairReports,[['brightness','CommitBrightness'],['bad_report','None']]);
});
test('cancelled and stale paired brightness edits discard their preview without writing',()=>{
  for(const stale of [false,true]){
    const h=harness('Spectrum');h.c.gesture.down=true;h.c.delta=25;h.poll('PreviewBrightness');
    if(stale)h.cfg.revision=()=>6;else h.c.gesture.consumed=true;
    h.poll('CommitBrightness');assert.equal(h.c.playerLight.held,false);assert.deepEqual(h.saves,[]);
  }
});
test('only the visible volume strip accepts the three buttons and the old toolbar remains covered',()=>{
  const h=harness('Controls'); h.c.footerVolume.active=true;
  assert.equal(h.poll('Next'),'InlineVolume'); h.poll('Mute'); assert.deepEqual(h.posted,[]);
  h.c.paintedVolumeMix=128; assert.equal(h.poll('Mute'),'InlineVolume');
  h.poll('Quieter');h.poll('Louder');h.poll('Next');
  assert.deepEqual(h.posted,['Mute','Quieter','Louder']);
  assert.equal(h.c.footerVolume.holdMs,3000);
});

test('a volume drag from Off keeps its original player target while artwork is shrinking',()=>{
  const h=harness('Off'); h.c.gesture.start={view:'Player'}; h.c.dragging=true;
  assert.equal(h.poll('PlayerVolume'),'Player'); assert.equal(h.c.footerVolume.active,true);
  h.c.moving=true; assert.equal(h.poll(),'Player');
  h.c.dragging=false; assert.equal(h.poll(),'InlineVolume');
  assert.equal(h.cfg.displayFooterModeId,'Off'); assert.equal(h.c.temporaryToolbar,false);
});

test('a fresh swipe can reverse the return to expanded artwork without tapping hidden controls',()=>{
  const h=harness('Off'); h.c.moving=true; h.c.playerLayout.target=28;
  assert.equal(h.poll('Reveal'),'Player'); assert.equal(h.c.temporaryToolbar,false);
  h.c.dragging=true; assert.equal(h.poll('PlayerVolume'),'Player'); assert.equal(h.c.footerVolume.active,true);
});

test('volume strips use the live grid and update only changed columns during a drag',()=>{
  const paint=body('static void paintFooterVolume(const DisplayModel& m, uint8_t level, int mix)');
  assert.match(paint,/vuBarXInLayout\(layout, index\)/);
  assert.match(paint,/volumeFooterHeight\(i, layout.maxH, units\)/);
  assert.doesNotMatch(paint,/drawUiText|volumeLeft|labelRight/);
  const width=Number(paint.match(/constexpr int stripW = (\d+);/)[1]);
  // LovyanGFX pushSprite permits DMA to retain pixels across iterations of
  // startWrite. Exercise the same synchronous transfer as the spectrum bars.
  assert.doesNotMatch(paint,/strip\.pushSprite\(|writePixelsDMA\(|static uint16_t pixels\[/);
  const transfer=paint.slice(paint.indexOf('lcd.setAddrWindow('),paint.lastIndexOf('  }'))
    .replace('pixels + firstRow * stripW','pixels.subarray(firstRow * stripW)');
  const crop=paint.slice(paint.indexOf('const int right = left'),paint.indexOf('for (int row = firstRow'))
    .replace('const int right','const right').replace(/\bint (firstRow|radius)/g,'let $1')
    .replace('const Column& bar : columns','const bar of columns')
    .replace('(zero.height + 1) / 2','Math.floor((zero.height + 1) / 2)').replace('continue;', 'return;');
  for (const [screen,top,height] of [[480,242,78],[320,182,58]]) {
    let dest,offset,lines,written=0;
    const frame=new Uint16Array(screen*height), pixels=new Uint16Array(width*height);
    const lcd={
      setAddrWindow(x,y,w,h){
        assert.ok(y>=top && y+h<=top+height && h>0); assert.equal(w,width);
        dest=x; offset=y-top; lines=h;
      },
      writePixels(src,count,swap){
        assert.equal(swap,false); assert.equal(count,width*lines); written+=count;
        for(let row=0; row<lines; ++row)
          frame.set(src.subarray(row*width,(row+1)*width),(offset+row)*screen+dest);
      }
    };
    const axis=screen===480?278:209, signX=screen===480?451:305;
    const geometry={
      pixels,lcd,stripW:width,FOOTER_REGION_Y:top,FOOTER_REGION_H:height,axis,
      layout:{barWidth:screen===480?9:6},mirrored:true,max:Math.max,
      columns:[{x:32,dirtyRadius:16},{x:64,dirtyRadius:0}]
    };
    const send=vm.runInNewContext('(left,levelOnly)=>{'+crop+transfer+'}',geometry);
    for(let left=0;left<screen;left+=width) { pixels.fill(left+1); send(left,false); }
    pixels.fill(0);
    assert.equal(written,screen*height);
    for(let x=0;x<screen;++x) assert.equal(frame[(height-1)*screen+x],Math.floor(x/width)*width+1);
    written=0;
    for(let row=0;row<height;++row) pixels.fill(1000+row,row*width,(row+1)*width);
    for(let left=0;left<screen;left+=width) send(left,true);
    assert.ok(written<screen*height/4);
    const center=axis-top;
    assert.equal(frame[(center-16)*screen+32],1000+center-16);
    assert.equal(frame[(center+16)*screen+32],1000+center+16);
    assert.equal(frame[(center+17)*screen+32],33);
    assert.equal(frame[center*screen+64],65);
    assert.equal(frame[center*screen+signX-5],Math.floor((signX-5)/width)*width+1);
    geometry.axis=screen===480?311:233;geometry.mirrored=false;
    geometry.columns[0].dirtyRadius=screen===480?65:48;
    written=0;send(32,true);
    assert.equal(written,width*geometry.columns[0].dirtyRadius);
    assert.equal(offset+lines,geometry.axis-top);
  }
});

function volumeFrames(mode) {
  const paints=[],restores=[];
  const c=vm.createContext({
    mode, DisplayFooterMode:names, now:1000, millis:()=>c.now, FooterVolume:{Glint:{FadeMs:260}},
    playerLayout:{position:0,active:()=>c.moving},
    footerVolume:{active:true,frame(){if (c.finished) this.active=false; return c.mix;}},
    footerMode:()=>c.mode, audioFooterMode:()=>['Spectrum','Vu'].includes(c.mode),
    PlayerState:{instance:()=>({tryVolume:()=>!c.busy})},
    paintedVolumeMix:-1, paintedVolumeLevel:-1, mix:255, volumeRestoreLevel:30,
    volumeFeedbackVisible:{store(){}},volumeGlint:{tracking:false,since:1000,update(){}},
    playerVolumeDragging:()=>false,lastWaveMs:0,
    paintFooterVolume:(_model,value,mix)=>paints.push([value,mix]),levels:[],title:'Original',
    paintPlayerLevel:(_model,value,mix)=>c.levels.push([value,mix]),drawInfoRegion:m=>c.restored=m.title,
    drawFooterRegion:()=>restores.push(c.mode),
    vuBars:[9,17,4], renderedVuBars:[], VU_BAR_COUNT:3, vuBarsHaveSignal:()=>true,
    std:{copy_n:(src,count,dst)=>dst.splice(0,dst.length,...src.slice(0,count))},
    currentVuLayout:()=>c.mode, rememberVuLayout:style=>restores.push(style), resetRenderedVuMeter(){}
  });
  const render=body('static void renderInlineVolume(const DisplayModel& m)')
    .replaceAll('::','.').replace(/const (int|bool|uint32_t) /g,'const ').replace('uint8_t level','let level')
    .replace('static uint32_t lastWaveMs = 0;','').replace('&volumeRestoreLevel','volumeRestoreLevel');
  vm.runInContext('function frame(m){'+render+'\n}',c);
  return {c,paints,restores,tick:(volume=48)=>c.frame({volume,playing:true,title:c.title})};
}

test('the footer waits for the artwork, keeps the painted level on contention and skips unchanged frames',()=>{
  const {c,paints,restores,tick}=volumeFrames('Off');
  c.playerLayout.position=28; tick();
  c.moving=true; c.playerLayout.position=0; tick(); assert.deepEqual(paints,[]);
  c.moving=false; tick(); tick(); c.busy=true; tick(12); assert.deepEqual(paints,[[48,255]]);
  c.busy=false; tick(0); tick(100); assert.deepEqual(paints.slice(-2),[[0,255],[100,255]]);
  assert.deepEqual(c.levels,paints);c.title='Updated while dragging';
  c.finished=true; c.mix=0; tick(); assert.deepEqual(restores,[]); assert.equal(c.paintedVolumeMix,-1);
  assert.equal(c.restored,c.title);
});

test('mute sends one last dark frame even if the LCD missed the end of the fade',()=>{
  const {c,paints,tick}=volumeFrames('Spectrum');
  tick(0); c.now=1140; tick(0); c.now=1700; tick(0);
  assert.deepEqual(paints,[[0,255],[0,255],[0,255]]);
  c.now=1760; tick(0); assert.equal(paints.length,3);
  tick(28); assert.deepEqual(paints.at(-1),[28,255]);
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
  Object.assign(config,{displayInvert:false,autoBrightness:false,brightness:230,dayBrightness:210,nightBrightness:40,solarBrightness:true});
  c.storage=true;
  assert.equal(choose('Invert',1),true); assert.equal(config.displayInvert,true);
  assert.equal(choose('Brightness',130),true); assert.equal(config.brightness,130);
  assert.equal(choose('AutoBrightness',1),true); assert.equal(config.autoBrightness,true);
  assert.equal(choose('DayBrightness',198),true); assert.equal(config.dayBrightness,198);
  assert.equal(choose('NightBrightness',18),true); assert.equal(config.nightBrightness,18);
  assert.equal(config.solarBrightness,true); assert.equal(config.brightness,130);
  c.storage=false; assert.equal(choose('DayBrightness',150),false); assert.equal(config.dayBrightness,198);
  assert.equal(choose('Invert',0),false); assert.equal(config.displayInvert,true);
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
