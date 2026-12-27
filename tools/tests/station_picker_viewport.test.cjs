const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');
const source = fs.readFileSync(path.resolve(__dirname, '../../src/display/station_picker_policy.h'), 'utf8');
const display = fs.readFileSync(path.resolve(__dirname, '../../src/display/display.cpp'), 'utf8');

function body(signature, text = source) {
  const at = text.indexOf(signature); assert.ok(at >= 0, signature);
  const start = text.indexOf('{', at); let depth = 0;
  for (let i = start; i < text.length; i++) {
    if (text[i] === '{') depth++;
    if (text[i] === '}' && --depth === 0) return text.slice(start, i+1);
  }
  throw new Error(signature);
}
const translate = text => text.replace(/\bconst (?:int|size_t) /g, 'const ')
  .replace(/\bint /g, 'let ').replace(/static_cast<(?:size_t|int)>\(/g, 'Number(');
const view = vm.runInNewContext(`
  const ROWS=3, FOCUS=1;
  function rowIndex(focus,count,row) ${translate(body('constexpr int rowIndex('))}
  function layout(height) {
    function y(base) ${body('constexpr int y(').replace('return (base * height + 160) / 320;', 'return Math.floor((base * height + 160) / 320);')}
    function top(row) ${body('constexpr int top(')}
    function center(row) ${body('constexpr int center(')}
    function bandHeight(row) ${body('constexpr int bandHeight(')}
    function rowAt(py) ${body('constexpr int rowAt(')}
    return { top, center, bandHeight, rowAt };
  }
  ({rowIndex,layout});
`);

test('focus stays centered at both ends, with no duplicate or phantom rows for short lists', () => {
  const rows=(focus,count)=>[0,1,2].map(r=>view.rowIndex(focus,count,r));
  assert.deepEqual(rows(0,0),[-1,-1,-1]);
  assert.deepEqual(rows(0,1),[-1,0,-1]);
  assert.deepEqual(rows(0,2),[-1,0,1]);
  assert.deepEqual(rows(1,2),[0,1,-1]);
  assert.deepEqual(rows(-1,5),[-1,-1,-1]);
  assert.deepEqual(rows(5,5),[-1,-1,-1]);
  for(let n=3;n<=100;n++) for(let i=0;i<n;++i)
    assert.deepEqual(rows(i,n),[(i+n-1)%n,i,(i+1)%n]);
});

test('each LCD pixel in the three drawn bands hits its own row, including compact screens', () => {
  for (const height of [320,240]) {
    const l=view.layout(height);
    assert.deepEqual([0,1,2,3].map(l.top),height===320?[54,123,245,320]:[41,92,184,240]);
    assert.deepEqual([0,1,2].map(l.center),height===320?[87,184,281]:[65,138,211]);
    for(let y=-1;y<l.top(0);y++)assert.equal(l.rowAt(y),-1);
    assert.equal(l.rowAt(height),-1);
    for(let row=0;row<3;row++) {
      const radius = (height===320 ? [22,38,22] : [15,26,15])[row];
      assert.ok(l.bandHeight(row)<=l.bandHeight(1));
      assert.ok(l.center(row)-radius>=l.top(row));
      assert.ok(l.center(row)+radius<=l.top(row+1));
      for(let y=l.top(row);y<l.top(row+1);y++)assert.equal(l.rowAt(y),row);
    }
  }
});

function compositor() {
  const ids=[92,10,75,404,17,88], paints=[], headers=[];
  const manager={version:1, revision(){return this.version;},count:()=>ids.length,
    indexOfStation:id=>ids.indexOf(id),
    stationAtIndex(i,out){if(ids[i]===undefined)return false;out.id=ids[i];return true;}};
  const c=vm.createContext({manager,StationPickerPolicy:view,PICKER_VISIBLE_ROWS:3,
    lastModel:{playing:true,stationId:10},stationPickerSelectedId:10,stationPickerRenderedSelectedId:-1,
    pickerRenderedRevision:0,pickerPlayingId:-1,pickerLabels:[{},{},{}],
    drawPickerRow(row,index,station,full){
      const id=station?.id??-1;
      paints.push({row,index,id,full,live:id!==-1 && id===c.pickerPlayingId});
      c.pickerLabels[row]={stationId:id};
    },drawPickerHeader:(i,n)=>headers.push([i,n])});
  const code=translate(body('void Display::drawStationPicker(',display))
    .replace('auto& manager = StationManager::instance();','')
    .replace(/const (?:bool|uint32_t) /g,'const ').replaceAll('StationPickerPolicy::','StationPickerPolicy.')
    .replace('Station station;','const station={};').replace('nullptr : &station','null : station');
  vm.runInContext('function paint(full=false) '+code,c);
  return {c,ids,manager,paints,headers};
}

test('carousel follows station IDs, reports position, and never marks browsing as playback', () => {
  const {c,paints,headers}=compositor();
  c.paint(true);
  assert.deepEqual(paints.map(p=>p.id),[92,10,75]);
  assert.deepEqual(paints.map(p=>p.live),[false,true,false]);
  assert.deepEqual(headers,[[1,6]]);
  paints.length=0;
  c.stationPickerSelectedId=92;
  c.paint();
  assert.deepEqual(paints.map(p=>p.id),[88,92,10]);
  assert.deepEqual(paints.map(p=>p.live),[false,false,true]);
  assert.ok(paints.every(p=>!p.full));
  assert.deepEqual(headers.at(-1),[0,6]);
  paints.length=0;
  c.stationPickerSelectedId=88;
  c.paint();
  assert.deepEqual(paints.map(p=>p.id),[17,88,92]);
  assert.deepEqual(headers.at(-1),[5,6]);
});

test('only old and new live rows change on external playback commands, with no repeated header', () => {
  const {c,paints,headers}=compositor();
  c.paint(true);
  paints.length=0;
  c.paint();
  assert.equal(paints.length,0);
  c.lastModel.stationId=75;
  c.paint();
  assert.deepEqual(paints.map(p=>[p.id,p.live]),[[10,false],[75,true]]);
  paints.length=0;
  c.lastModel.playing=false;
  c.paint();
  assert.deepEqual(paints.map(p=>[p.id,p.live]),[[75,false]]);
  assert.equal(headers.length,1);
});

test('web edits repaint all bands, clearing old neighbours and never substituting a deleted focus', () => {
  const {c,paints,headers,manager,ids}=compositor();
  c.paint(true);
  ids.splice(0,ids.length,10,404);
  manager.version++;
  paints.length=0;
  c.paint();
  assert.deepEqual(paints.map(p=>p.id),[-1,10,404]);
  assert.ok(paints.every(p=>p.full));
  assert.deepEqual(headers.at(-1),[0,2]);
  ids.shift();
  manager.version++;
  paints.length=0;
  c.paint();
  assert.equal(paints.length,0);
  assert.notEqual(c.pickerRenderedRevision,manager.version);
});


test('one reusable band refuses low or fragmented PSRAM and never allocates internal RAM', () => {
  const code=body('static lgfx::LGFX_Sprite* pickerCanvas(',display)
    .replace('static lgfx::LGFX_Sprite frame(&lcd);','')
    .replace(/static (?:bool|unsigned long) (?:ready|attempted|lastAttempt) = [^;]+;/g,'')
    .replace(/\bconst (?:size_t|uint32_t) /g,'const ')
    .replace('sizeof(uint16_t)','2').replace('void* buffer','const buffer')
    .replace(/frame->/g,'frame.').replace(/&frame/g,'frame').replace(/nullptr/g,'null');
  const bytes=480*view.layout(320).bandHeight(1)*2;
  for(const [free,largest,expected] of [[600000,bytes,false],[900000,bytes-1,false],[900000,bytes,true]]) {
    const allocations=[];
    const h=vm.createContext({ready:false,attempted:false,lastAttempt:0,
      SCREEN_W:480,PICKER_VIEWPORT_H:view.layout(320).bandHeight(1),MALLOC_CAP_SPIRAM:4,MALLOC_CAP_8BIT:8,
      millis:()=>10000,heap_caps_get_free_size:()=>free,heap_caps_get_largest_free_block:()=>largest,
      heap_caps_malloc:(bytes,caps)=>{allocations.push({bytes,caps});return {};},heap_caps_free:()=>{},
      frame:{buffer:null,setBuffer(buffer){this.buffer=buffer;},getBuffer(){return this.buffer;}}
    });
    vm.runInContext('function canvas() '+code,h);
    assert.equal(Boolean(h.canvas()),expected);
    assert.equal(allocations.length,expected ? 1 : 0);
    if(expected)assert.deepEqual(allocations[0],{bytes,caps:12});
  }
});

function transferHarness() {
  const width=7,height=8,pixels=Uint16Array.from({length:width*height},(_,i)=>i+100);
  const screen=new Uint16Array(width*height),writes=[];
  let window,cursor=0;
  const lcd={startWrite(){},endWrite(){},setAddrWindow(x,y,w,h){window={x,y,w,h};cursor=0;},
    writePixels(data,count,swap) {
      assert.equal(swap,false);writes.push(count);
      for(let i=0;i<count;i++,cursor++) {
        const x=window.x+cursor%window.w, y=window.y+Math.floor(cursor/window.w);
        assert.ok(cursor < window.w*window.h);
        screen[y*width+x]=data[i];
      }
    }
  };
  const h=vm.createContext({SCREEN_W:width,lcd,frame:{getBuffer:()=>pixels}});
  const code=translate(body('static void presentPickerRect(',display))
    .replace(/const uint16_t\* pixels = [^;]+;/,'const pixels = frame.getBuffer();')
    .replace('pixels + sourceY * SCREEN_W','pixels.subarray(sourceY * SCREEN_W)')
    .replace('pixels + (sourceY + line) * SCREEN_W + x','pixels.subarray((sourceY + line) * SCREEN_W + x)');
  vm.runInContext('function present(x,sourceY,width,height,screenY) '+code,h);
  return {h,pixels,screen,writes,width};
}

test('cropped LCD transfers retain the full sprite stride and leave unrelated pixels untouched', () => {
  const {h,pixels,screen,writes,width}=transferHarness();
  h.present(2,1,3,2,4);
  for(let y=0;y<8;y++)for(let x=0;x<width;x++) {
    assert.equal(screen[y*width+x],y>=4&&y<6&&x>=2&&x<5 ? pixels[(y-3)*width+x] : 0);
  }
  assert.deepEqual(writes,[3,3]);
});

test('a full-width list band uses a single contiguous LCD write', () => {
  const {h,pixels,screen,writes,width}=transferHarness();
  h.present(0,2,width,3,4);
  assert.deepEqual(screen.slice(4*width,7*width),pixels.slice(2*width,5*width));
  assert.deepEqual(writes,[3*width]);
});
