const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const test=require('node:test');
const read=f=>fs.readFileSync(path.join(__dirname,'../..',f),'utf8');
const source=read('src/display/display.cpp'),fonts=read('src/display/lcd_font_data.h');
function metrics(name) {
 const glyphs=new Map([...fonts.match(new RegExp('kLcdFont'+name+'Glyphs\\[\\][^]*?= \\{([^]*?)\\n\\};'))[1].matchAll(/\{0x([0-9a-f]+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(-?\d+),\s*(-?\d+),\s*(\d+)\}/g)]
   .map(m=>[String.fromCodePoint(parseInt(m[1],16)),{width:+m[3],height:+m[4],x:+m[5],y:+m[6],advance:+m[7]}]));
 const lineHeight=+fonts.match(new RegExp('kLcdFont'+name+' PROGMEM = \\{[^}]+, \\d+, (\\d+), \\d+\\}'))[1];
 return {glyphs,lineHeight};
}
test('the volume percent follows all 101 values, with room to clear the previous unit on both LCD sizes',()=>{
 const draw=source.match(/static void paintPlayerLevel\([^]*?\n\}/)[0];
 const geometry=draw.slice(draw.indexOf('const int mid'),draw.indexOf('LayoutRect region'))
   .replaceAll('const int ','const ').replace('TouchIcons::Size','28')
   .replace('const start = INFO_X + growth;', '').replace('const width = INFO_W - growth;', '')
   .replace('top + INFO_REGION_H / 2','sy(36) + Math.floor(sy(198)/2)')
   .replace(/(const iconLeft = ).*?\+ (\(.+\) \/ 2);/,'$1start + Math.floor($2);');
 const layout=new Function('ss','sy','start','width','uiTextWidth','digits','unit','fontLineHeight','light',
   geometry+'return {iconLeft,iconW,digitLeft,digitW,digitRight,bandH,mid,valueBandW,unitW};');
 const percent=new Function('light','digitLeft','digitW','uiTextWidth','number','digits','ss',
   'return '+draw.match(/const int percentX = ([^;]+);/)[1].replace('(uiTextWidth(number, digits) + 1) / 2','Math.ceil(uiTextWidth(number, digits)/2)')+';');
 const uiTextWidth=(s,f)=>[...s].reduce((w,ch)=>w+f.glyphs.get(ch).advance,0);
 assert.match(draw,/if \(!digitsOnly\)[^]*?if \(light\) drawTouchSun[^]*?drawVolumeControls\(out, ox, oy, muted, alpha\)/);
 assert.match(draw,/muted \? t.VOLUME_MUTED : t.VOLUME_TITLE/);
 assert.match(draw,/muted \? volumeRestoreLevel : value/);
 assert.match(draw,/COMPACT_LCD \? kLcdFontTitle : kLcdFontLevel/);
 for(const [w,h] of [[480,320],[320,240]]) for(const light of [false,true]){
  const sx=n=>Math.round(n*w/480),sy=n=>Math.round(n*h/320),ss=n=>Math.min(sx(n),sy(n));
  const digits=metrics(light?(w===480?'Large':'Artist'):(w===480?'Level':'Title')),unit=metrics(w===480?'Medium':'Small');
  for(const growth of [0,ss(204)-ss(176)]){
   const start=sx(214)+growth,width=w-start-sx(22);
   const box=layout(ss,sy,start,width,uiTextWidth,digits,unit,f=>f.lineHeight,light);
   const top=box.mid-Math.floor(box.bandH/2);
   if(!light) {
    assert.ok(top>=sy(62)+unit.lineHeight/2 && top+box.bandH<=sy(163));
    assert.ok(sy(62)-unit.lineHeight/2 >=sy(36) && sy(226)<=sy(36)+sy(198));
    assert.ok(uiTextWidth('Hangerő',unit)<=width && uiTextWidth('Némítva',unit)<=width);
    assert.ok(digits.glyphs.get('8').height>metrics(w===480?'Large':'Artist').glyphs.get('8').height);
   }
   assert.ok(box.iconLeft>=start && box.iconLeft+box.iconW<=box.digitLeft);
   assert.ok(box.digitLeft+box.digitW+uiTextWidth('%',unit)<=start+width);
   assert.equal(box.valueBandW%4,0);
   assert.ok(box.digitLeft+box.valueBandW<=start+width);
   assert.equal(box.unitW,uiTextWidth('%',unit));
   for(let v=0;v<=100;v++){
    const textW=uiTextWidth(String(v),digits);
    const pct=percent(light,box.digitLeft,box.digitW,uiTextWidth,String(v),digits,ss);
    let pen=light?box.digitRight-textW:box.digitLeft+box.digitW/2-Math.floor(textW/2);
    assert.equal(pct-pen-textW,ss(4));
    if(!light) {
     assert.ok(pct+box.unitW<=box.digitLeft+box.valueBandW);
     assert.ok(Math.abs((pen+pct+box.unitW)/2-(start+width/2))<=2);
    } else assert.equal(pct,box.digitLeft+box.valueBandW);
    for(const ch of String(v)){
     const g=digits.glyphs.get(ch);
     assert.ok(pen+g.x>=box.digitLeft && pen+g.x+g.width<=box.digitLeft+box.digitW);
     const y=box.mid-Math.floor(digits.lineHeight/2)+g.y;
     assert.ok(y>=top && y+g.height<=top+box.bandH);
     pen+=g.advance;
    }
   }
  }
 }
});
test('larger date/time remains inside the player footer on 480x320 and 320x240 LCDs',()=>{
 const body=source.match(/static void drawDateTimeFooter\([^]*?\n\}/)[0];assert.match(body,/setUiFont\(3\)/);
 for(const [width,height,name] of [[480,320,'Large'],[320,240,'Medium']]) {
  const f=metrics(name),center=height-Math.round(34*height/320);
  for(const text of ['2026.11.15.  23:59','2026-11-15  00:00','8888.08.28.  08:08']) {
   const glyphs=[...text].map(c=>f.glyphs.get(c)),textWidth=glyphs.reduce((s,g)=>s+g.advance,0);
   assert.ok(textWidth<=width-Math.round(44*width/480),[width,text,textWidth]);
   assert.ok(center-Math.floor(f.lineHeight/2)+Math.max(...glyphs.map(g=>g.y+g.height))<height);
  }
 }
 assert.match(body,/stamp == dateTimeFooterMinuteStamp\) return/); // Still only redraw on a minute change.
});

test('short station names stay centered, long ones scroll within a buffered strip',()=>{
 const body=source.match(/static void drawStationFooter\([^]*?\n\}/)[0];
 assert.match(body,/setUiFont\(3\)/);
 assert.doesNotMatch(body,/fitText/);
 assert.match(body,/StationFooter::offset = 0/);
 assert.match(body,/uiTextWidth\(StationFooter::text\) - StationFooter::width/);
 assert.match(body,/if \(StationFooter::travel\) StationFooter::paint/);
 assert.match(body,/middle_center/);
 assert.match(source,/drawUiTextOnSprite\(line, text, -offset, 0, font/);
 const frame=source.match(/void Display::renderTextFooterFrame\(\) \{[^]*?\n\}/)[0];
 for(const guard of ['levelFeedbackActive()','stationPickerActive','playerSlide.running','idleClockActive','DisplayFooterMode::Station']) assert.ok(frame.includes(guard));
});

test('station strip waits at each end, reverses and never scrolls if the name fits',()=>{
 const tick=source.match(/namespace StationFooter \{[^]*?static void tick\(uint32_t now\) (\{[^]*?\n\})/)[1]
   .replace('static_cast<int32_t>(now - due)','((now - due)|0)').replace('const bool','const');
 const motion=new Function('travel','due','holdMs','stepMs',
   'let direction=1, offset=0, draws=[]; function paint(){draws.push(offset)} function tick(now) '+tick+';return {tick,draws};');
 const m=motion(3,1400,1400,36);
 for(const ms of [0,1399,1400,1410,1436,1472,2871])m.tick(ms);
 assert.deepEqual(m.draws,[1,2,3]);
 for(const ms of [2872,2908,2944,4343,4344])m.tick(ms);
 assert.deepEqual(m.draws,[1,2,3,2,1,0,1]);
 const fixed=motion(0,0,1400,36);fixed.tick(5000);assert.deepEqual(fixed.draws,[]);
 const roll=motion(4,0xfffffffe,1400,36);roll.tick(3);assert.deepEqual(roll.draws,[1]);
});

test('an ordinary minute repaints the time suffix over the player gradient',()=>{
 const rule=source.match(/static void drawDateTimeFooterLine\(const String& line, bool sameDate\) \{([^]*?)\n\}/)[1]
   .replace(/const int /g,'const ').replace(/\*currentUiFont/g,'font').replaceAll('.length()', '.length')
   .replace('PlayerLayout::Rect field{0, FOOTER_TEXT_CENTER_Y - height / 2, SCREEN_W, height};',
            'const field={x:0,y:FOOTER_TEXT_CENTER_Y-Math.floor(height/2),w:SCREEN_W,h:height};')
   .replace(/(SCREEN_W|width) \/ 2/g,'Math.floor($1/2)').replace('&field','field');
 const paint=new Function('line','sameDate','SCREEN_W','FOOTER_TEXT_CENTER_Y','font','fontLineHeight',
                          'uiTextWidth','cAccent','middle_center','drawClockText',rule);
 for(const [w,h,name] of [[480,320,'Large'],[320,240,'Medium']]){
   const font=metrics(name),center=h-Math.round(34*h/320);
   const width=text=>[...text].reduce((sum,ch)=>sum+font.glyphs.get(ch).advance,0);
   for(const line of ['2026.11.29.  15:00','2026-11-29  09:59']){
     const draw=same=>paint(line,same,w,center,font,f=>f.lineHeight,width,1,0,
       (_text,_x,_y,_font,_color,_datum,_from,_to,field,gradient)=>{
         assert.equal(gradient,true);
         assert.equal(field.w,same?width(line.slice(-5)):w);
         assert.equal(field.x,same?w/2-Math.floor(width(line)/2)+width(line.slice(0,-5)):0);
       });
     draw(true);draw(false);
   }
 }
});
