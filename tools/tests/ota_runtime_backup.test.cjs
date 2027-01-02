const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm'),assert=require('node:assert/strict'),test=require('node:test');
const root=path.resolve(__dirname,'../..');
const header=fs.readFileSync(path.join(root,'src/storage/ota_backup.h'),'utf8');
const web=fs.readFileSync(path.join(root,'src/web/web_server.cpp'),'utf8');
function body(source,marker){const start=source.indexOf('{',source.indexOf(marker));let depth=0;for(let i=start;i<source.length;i++){if(source[i]==='{')depth++;if(source[i]==='}'&&!--depth)return source.slice(start,i+1);}throw Error(marker);}
const translate=code=>code.replace(/nullptr/g,'null').replace(/\bentries_/g,'this.entries').replace(/\bbytes_/g,'this.used')
 .replace(/\ballocate_\(/g,'this.allocate(').replace(/\brelease_\(/g,'this.release(')
 .replace(/entries\.size\(\)/g,'entries.length').replace(/std::string_view\(entry.path\)/g,'entry.path')
 .replace(/path\.size\(\)/g,'path.length').replace(/path\.empty\(\)/g,'!path.length')
 .replace(/for \(const auto& entry : this.entries\)/g,'for (const entry of this.entries)')
 .replace(/for \(auto& entry : this.entries\)/g,'for (const entry of this.entries)')
 .replace('uint8_t* data =','const data =').replace('this.entries.push_back({std::string(path), data, size});','this.entries.push({path, data, size});')
 .replace('entry.path.c_str()','entry.path').replace('this.entries.clear();','this.entries.length=0;');
const Snapshot=new Function('MAX_BYTES','MAX_FILES','MAX_PATH',`return class {
 entries=[];used=0;constructor(allocate,release){this.allocate=allocate;this.release=release;} count(){return this.entries.length;} bytes(){return this.used;}
 add(path,size,read)${translate(body(header,'bool add('))}
 restore(write)${translate(body(header,'bool restore('))}
 clear()${translate(body(header,'void clear('))}
}`)(4*1024*1024,128,160);
function harness(){
 const files=new Map(),freed=[],writes=[];let allocationOk=true,readOk=true,writeOk=true;
 const backup=new Snapshot(n=>allocationOk?new Uint8Array(n):null,data=>freed.push(data));
 const open=p=>{
  if(p==='/logos'){
   const names=[...files.keys()].filter(n=>n.startsWith('/logos/'));let index=0;
   return {isDirectory:()=>true,openNextFile:()=>index<names.length?open(names[index++]):false};
  }
  if(!files.has(p))return false;let offset=0;
  return {isDirectory:()=>false,name:()=>p,size:()=>files.get(p).length,close(){},
   read(data,n){if(!readOk)return 0;const part=files.get(p).subarray(offset,offset+n);data.set(part);offset+=part.length;return part.length;}};
 };
 const c=vm.createContext({otaRuntimeBackup:backup,otaRuntimeBackupReady:false,progress:0,otaStorageProgress(){c.progress++;},Serial:{printf(){}},
  LittleFS:{exists:p=>p==='/logos'?[...files.keys()].some(n=>n.startsWith('/logos/')):files.has(p),mkdir:()=>true,
   open(p,mode='r'){if(mode==='r')return open(p);let bytes=new Uint8Array();
    return {write(data,n){if(!writeOk)return 0;const next=new Uint8Array(bytes.length+n);next.set(bytes);next.set(data.subarray(0,n),bytes.length);bytes=next;files.set(p,bytes);writes.push(p);return n;},
     size:()=>bytes.length,flush(){},close(){if(!files.has(p))files.set(p,bytes);},getWriteError:()=>false};}}});
 const code=source=>source.replace(/for \(const char\* path : \{([^}]+)\}\)/g,'for(const path of [$1])')
  .replace(/ReadOnlyStorage::(?:exists|directoryExists)\(LittleFS.mountpoint\(\), (path|"\/logos")\)/g,'LittleFS.exists($1)')
  .replace(/auto capture = \[\]\(const char\* path\)/,'const capture = path =>')
  .replace(/\[&\]\(uint8_t\* data, size_t size\)/,'(data,size)=>')
  .replace(/\[\]\(const char\* path, const uint8_t\* data, size_t size\)/,'(path,data,size)=>')
  .replace(/for \(File file =/,'for (let file =').replace(/\bFile (file|root) =/g,'const $1 =')
  .replace(/\bString name =/,'let name =').replace(/const (?:String|int|size_t|bool) /g,'const ').replace(/\bsize_t /g,'let ')
  .replace('name.remove(0, slash + 1);','name=name.substring(slash+1);').replace(/\.c_str\(\)/g,'')
  .replace(/std::min\(/g,'Math.min(').replace(/size_t\(4096\)/g,'4096').replace(/unsigned\(([^)]+)\)/g,'$1')
  .replace(/strncmp\(path, "\/logos\/", 7\) == 0/g,'path.startsWith("/logos/")')
  .replace(/data \+ offset/g,'data.subarray(offset)');
 vm.runInContext(`function clearOtaRuntimeBackups()${code(body(web,'static void clearOtaRuntimeBackups('))}
 function backupOtaRuntimeFiles()${code(body(web,'static bool backupOtaRuntimeFiles('))}
 function restoreOtaRuntimeFiles()${code(body(web,'static bool restoreOtaRuntimeFiles('))}`,c);
 return {c,files,backup,freed,writes,failAllocation:()=>allocationOk=false,failRead:()=>readOk=false,failWrite:()=>writeOk=false,resumeWrite:()=>writeOk=true};
}
test('data update preserves generated and custom binary logos at their exact paths, with settings and JSON backups',()=>{
 const h=harness(),saved=new Map([
  ['/stations.json',Buffer.from('{"stations":[{"id":6,"logo":"/logos/station-6-radio-1.png"}]}')],
  ['/config.json',Buffer.from('{"theme":"amber"}')],['/wifi.json.bak',Buffer.from('{"ssid":"saved"}')],
  ['/logos/station-6-radio-1.png',Buffer.from([137,80,78,71,0,255,0,129])],['/logos/custom.png',Buffer.from([0,0,255,128,0])]
 ]);
 saved.forEach((data,p)=>h.files.set(p,data));h.files.set('/logos/unfinished.tmp',Buffer.from('partial'));
 assert.equal(h.c.backupOtaRuntimeFiles(),true);assert.equal(h.backup.entries.length,saved.size);
 h.files.clear();h.files.set('/index.html',Buffer.from('new web UI'));
 assert.equal(h.c.restoreOtaRuntimeFiles(),true);
 saved.forEach((data,p)=>assert.deepEqual(Buffer.from(h.files.get(p)),data,p));
 assert.equal(h.files.has('/logos/unfinished.tmp'),false);assert.equal(Buffer.from(h.files.get('/index.html')).toString(),'new web UI');
 h.c.clearOtaRuntimeBackups();assert.equal(h.backup.used,0);assert.equal(h.freed.length,saved.size);
});
test('an allocation failure or incomplete file read discards the incomplete snapshot before the update starts',()=>{
 for(const reason of ['memory','read']){const h=harness();h.files.set('/stations.json',Buffer.from('saved'));h.files.set('/logos/station-1.png',Buffer.from([0,255]));
  reason==='memory'?h.failAllocation():h.failRead();assert.equal(h.c.backupOtaRuntimeFiles(),false);assert.equal(h.c.otaRuntimeBackupReady,false);assert.equal(h.backup.used,0);assert.equal(h.writes.length,0);}
});
test('short restore writes report failure and retain original bytes for a successful retry',()=>{
 const h=harness();h.files.set('/logos/station-1.png',Buffer.from([0,255,128,0]));assert.equal(h.c.backupOtaRuntimeFiles(),true);
 h.files.clear();h.failWrite();assert.equal(h.c.restoreOtaRuntimeFiles(),false);assert.equal(h.c.otaRuntimeBackupReady,true);assert.equal(h.freed.length,0);
 assert.equal(h.c.backupOtaRuntimeFiles(),true); // Does not replace the original with the incomplete target.
 h.resumeWrite();assert.equal(h.c.restoreOtaRuntimeFiles(),true);assert.deepEqual(Buffer.from(h.files.get('/logos/station-1.png')),Buffer.from([0,255,128,0]));
});
test('backup limits and duplicate paths refuse capture rather than silently dropping images',()=>{
 const h=harness();assert.equal(h.backup.add('/large',4*1024*1024,()=>true),true);
 assert.equal(h.backup.add('/extra',1,()=>{throw Error('must not allocate');}),false);
 assert.equal(h.backup.add('/large',0,()=>true),false);h.backup.clear();
 for(let n=0;n<128;n++)assert.equal(h.backup.add('/'+n,0,()=>true),true);
 assert.equal(h.backup.add('/overflow',0,()=>true),false);
});
test('OTA refuses to unmount or erase if the complete settings/logo snapshot cannot be captured',()=>{
 const events=[],request={attributes:{},setAttribute(k,v){this.attributes[k]=v;},getAttribute(k){return this.attributes[k]||'';},hasParam:()=>true,getParam:()=>({value:()=> '1'})};
 const c=vm.createContext({otaUploadActive:false,storedReadInProgress:{load:()=>false},vTaskDelay(){},otaRuntimeBackupReady:false,otaUploadLastMs:0,otaUploadGeneration:0,OTA_UPLOAD_STALE_MS:30000,
  rebootPending:false,otaUploadOk:false,validFilesystemSize:()=>true,reserveOtaFilesystem:()=>true,OtaAccess:{resume:()=>events.push('resume')},
  millis:()=>100,otaRequestPassword:()=> 'test',SIMPLE_RADIO_OTA_PASSWORD:'test',I18n:{current:()=>({OTA_BACKUP_FAILED:'backup failed'})},
  stopPlaybackForMaintenance:()=>events.push('stop'),backupOtaRuntimeFiles:()=>false,clearOtaRuntimeBackups(){},
  LittleFS:{end:()=>events.push('unmount')},Update:{begin:()=>{events.push('erase');return true;}},Serial:{printf(){}},String});
 const begin=body(web,'static bool beginOtaUpload(').replace(/->/g,'.').replace(/I18n::/g,'I18n.').replace(/const uint32_t /g,'const ').replace('1000U','1000').replace(/String\(\+\+otaUploadGeneration\).c_str\(\)/,'String(++otaUploadGeneration)');
 vm.runInContext('function beginOtaUpload(request,total,command,filesystemTarget,validHeader=true)'+begin.replaceAll('OtaAccess::','OtaAccess.').replace('const bool ','const '),c);
 assert.equal(c.beginOtaUpload(request,100,0,true),false);assert.deepEqual(events,['resume']);assert.equal(request.attributes.error,'backup failed');
});

test('snapshot and restore both share CPU time while copying large logos',()=>{
 const h=harness();
 h.files.set('/logos/large.png',Buffer.alloc(8193,7));
 assert.equal(h.c.backupOtaRuntimeFiles(),true);
 assert.equal(h.c.progress,3);
 assert.equal(h.c.restoreOtaRuntimeFiles(),true);
 assert.equal(h.c.progress,6);
});

function uploadHarness(){
 const calls=[],writes=[];
 const c=vm.createContext({
  otaUploadActive:true,otaUploadFailed:false,otaUploadLastMs:0,otaUploadGeneration:1,otaUploadedBytes:0,
  progress:[],OtaProgress:{accepted:(count,total)=>c.progress.push([count,total])},
  beginOtaUpload:(_req,_size,_cmd,_fs,validHeader)=>validHeader,failOtaUpload:(_,reason)=>calls.push(reason),finishOtaUpload:()=>calls.push('finish'),
  request:{getAttribute:()=> '1'},millis:()=>1,String,
  I18n:{current:()=>({OTA_UPLOAD_INCOMPLETE:'gap',OTA_WRITE_FAILED:'failed'})},
  Update:{write(data,n){writes.push(data.subarray(0,n));return n;}},
  nullptr:null,ESP_OK:0,esp_task_wdt_status:()=>0,esp_task_wdt_reset:()=>calls.push('reset'),
  vTaskDelay:ticks=>calls.push(ticks)
 });
 const handle=body(web,'static void handleOtaChunk(')
  .replaceAll('->','.').replaceAll('I18n::','I18n.').replaceAll('OtaProgress::','OtaProgress.').replaceAll('std::min','Math.min')
  .replace(/const(expr)? size_t /g,'const ').replace('size_t offset','let offset')
  .replace('data + offset','data.subarray(offset)');
 vm.runInContext('function otaStorageProgress()'+body(web,'static void otaStorageProgress(')+
  ' function put(data,index,total,filesystemTarget=true){const len=data.length,command=0;'+handle+'}',c);
 return {c,calls,writes};
}

test('OTA yields per sector for both coalesced and fragmented writes without dropping bytes',()=>{
 const input=Buffer.alloc(4*4096+71);
 for(let i=0;i<input.length;i++)input[i]=i%251;
 input[0]=0xe9;
 for(const chunk of [1,1436,4096,11052,input.length]){
  const {c,calls,writes}=uploadHarness();
  for(let offset=0;offset<input.length;offset+=chunk)c.put(input.subarray(offset,offset+chunk),offset,input.length,chunk!==1436);
  assert.deepEqual(Buffer.concat(writes),input);
  assert.deepEqual(c.progress.at(-1),[input.length,input.length]);
  assert.equal(c.progress.length,Math.ceil(input.length/chunk));
  assert.ok(writes.every(b=>b.length<=4096));
  assert.deepEqual(calls,['reset',1,'reset',1,'reset',1,'reset',1,'finish']);
 }
});

test('OTA does not finalize incomplete or failed writes',()=>{
 for(const index of [1,3,7]){
  const {c,calls}=uploadHarness();
  c.put(Buffer.alloc(2),0,4);c.put(Buffer.alloc(2),index,4);
  assert.deepEqual(calls,['gap']);
 }
 const {c,calls}=uploadHarness();
 c.Update.write=()=>0;
 c.put(Buffer.alloc(4),0,4);
 assert.deepEqual(c.progress,[]);
 assert.deepEqual(calls,['failed']);
});

// Run the actual HTTP state transitions with the flash and task boundaries
// simulated. The native test checks the counter itself with competing readers.
function otaSession(){
 const events=[];
 const c=vm.createContext({
  String,now:0,millis:()=>c.now,vTaskDelay:()=>{c.now+=10;},
  staticFileClients:0,bulkLogoFile:false,browserArtworkFile:false,stationStorageBusy:()=>false,settingsSavePending:()=>false,
  storedReadInProgress:{load:()=>false},otaUploadGeneration:0,otaUploadLastMs:0,otaUploadActive:false,otaRuntimeBackupReady:false,
  webAssetCacheDisabled:{store(value){c.cacheDisabled=value;}},
  otaFilesystemUnmounted:false,otaUploadedBytes:0,OTA_UPLOAD_STALE_MS:30000,rebootPending:false,otaUploadOk:false,
  OtaAccess:{pause(){c.paused=true;events.push('pause');},resume(){c.paused=false;events.push('resume');},
    drained:()=>c.now>=c.readUntil,paused:()=>c.paused},
  phase:'idle',playing:true,otaResumePlayback:false,paused:false,
  OtaProgress:{Recovery:'recovery',Stopping:'stopping',current:()=>c.phase,
   holding:()=>!['idle','failed'].includes(c.phase),
   requestStop:()=>{events.push('stop');c.phase=c.stuck?'stopping':0;},
   fail:keep=>{c.phase=keep?'recovery':'failed';},complete:()=>{c.phase=100;}},
  PlayerState:{instance:()=>({snapshot:()=>({playing:c.playing}),applyCommand(cmd){c.playing=cmd.play;},toJson:()=>String(c.playing)})},
  ws:{count:()=>0},updateCachedStateJson:()=>true,
  readUntil:30,otaRequestPassword:()=> 'ok',SIMPLE_RADIO_OTA_PASSWORD:'ok',validFilesystemSize:n=>n===0x6e0000,
  Serial:{printf(){}},I18n:{current:()=>({OTA_BUSY:'busy',OTA_UPLOAD_INCOMPLETE:'size',OTA_RESTORE_FAILED:'restore',OTA_BEGIN_FAILED:'memory',OTA_NOT_FIRMWARE_BIN:'magic',OTA_BAD_PASSWORD:'password'})},
  backupOtaRuntimeFiles:()=>{
   if(!c.otaRuntimeBackupReady)events.push('backup');c.otaRuntimeBackupReady=true;return true;},
  clearOtaRuntimeBackups:()=>{c.otaRuntimeBackupReady=false;},
  restoreOtaRuntimeFiles:()=>{if(c.otaRuntimeBackupReady)events.push('restore');return c.canRestore;},
  canRestore:true,canMount:true,canAllocate:true,otaErrorText:s=>s,
  LittleFS:{end:()=>events.push('unmount'),begin:format=>{assert.equal(format,false);events.push('mount');return c.canMount;}},
  Update:{isRunning:()=>c.running,begin:()=>{events.push('allocate');return c.running=c.canAllocate;},
   abort:()=>{events.push('abort');c.running=false;},end:partial=>{assert.equal(partial,false);events.push('end');c.running=false;return true;}},
  WebUiCompatibility:{refresh:()=>events.push('refresh')}
 });
 for (const [type,name,args] of [
   ['bool','reserveOtaFilesystem',''],['void','abortOtaUpload',''],['void','remountLittleFsAfterFailedOta',''],
   ['void','watchOtaDisconnect','request'],['void','failOtaUpload','request,error'],
   ['bool','stopPlaybackForMaintenance',''],['void','cancelMaintenance',''],
   ['bool','beginOtaUpload','request,total,command,filesystemTarget,validHeader'],['void','finishOtaUpload','request']
 ]) {
  const code=body(web,'static '+type+' '+name+'(').replaceAll('->','.').replaceAll('::','.')
   .replace(/const (uint32_t|bool|String) /g,'const ').replace(/(\d+)U/g,'$1').replaceAll('.c_str()','')
   .replaceAll('auto& player','const player').replace(/JsonDocument (stop|resume);/g,'const $1={};')
   .replace('static_cast<unsigned long>','Number').replace('static_cast<unsigned>','Number')
   .replace('[generation]() {','() => {');
  vm.runInContext('function '+name+'('+args+')'+code,c);
 }
 function start(n=0x6e0000,filesystem=true,valid=true){
  const req={setAttribute(k,v){this[k]=v;},onDisconnect(fn){this.disconnect=fn;},hasParam:()=>true,getParam:()=>({value:()=> '1'})};
  req.admitted=c.beginOtaUpload(req,n,100,filesystem,valid);
  return req;
 }
 return {events,c,start};
}

test('filesystem OTA waits for readers through restore, then a late disconnect is harmless',()=>{
 const {c,events,start}=otaSession();
 const req=start();assert.ok(req.admitted);assert.equal(c.now,30);
 assert.equal(c.cacheDisabled,true);
 assert.deepEqual(events,['pause','backup','allocate','stop','unmount']);
 assert.equal(start().error,'busy');
 c.finishOtaUpload(req);req.disconnect();
 assert.equal(req.otaOk,'1');
 assert.equal(c.phase,100);assert.equal(c.playing,false);
 assert.deepEqual(events.slice(5),['end','mount','restore','refresh','resume']);
});
test('wrong size, open files, busy readers and allocation failure leave flash and playback untouched',()=>{
 for(const [changes,size,expected] of [
   [{},400,'size'],[{staticFileClients:1},undefined,'busy'],[{bulkLogoFile:true},undefined,'busy'],
   [{stationStorageBusy:()=>true},undefined,'busy'],[{readUntil:5000},undefined,'busy'],[{canAllocate:false},undefined,'memory']
 ]){
  const {c,events,start}=otaSession();Object.assign(c,changes);
  const req=start(size);assert.equal(req.error,expected);assert.ok(!req.admitted);assert.ok(!c.otaUploadActive);
  assert.ok(!c.cacheDisabled);
  assert.ok(!events.some(step=>['stop','restore','unmount','end'].includes(step)));
  if(events.includes('pause'))assert.equal(events.at(-1),'resume');
  if(changes.readUntil)assert.equal(c.now,3000);
 }
});
test('disconnect, incomplete mount and retry keep originals and isolate generations',()=>{
 const {c,events,start}=otaSession();
 const first=start();c.canMount=false;first.disconnect();
 assert.equal(c.phase,'recovery');assert.equal(c.playing,false);
 assert.equal(c.otaUploadActive,false);assert.equal(c.otaRuntimeBackupReady,true);
 assert.ok(!events.includes('resume'));
 c.canMount=true;const second=start();first.disconnect();assert.ok(c.otaUploadActive);
 c.canRestore=false;c.finishOtaUpload(second);
 assert.equal(c.phase,'recovery');assert.equal(c.playing,false);
 assert.equal(second.error,'restore');assert.equal(c.otaRuntimeBackupReady,true);
 assert.ok(!events.includes('resume'));
 c.canRestore=true;const third=start();c.finishOtaUpload(third);
 assert.equal(events.filter(x=>x==='backup').length,1);assert.equal(events.at(-1),'resume');
 assert.equal(c.otaRuntimeBackupReady,false);assert.equal(third.otaOk,'1');
 assert.equal(c.phase,100);
});

test('only an admitted update stops playback and recoverable disconnect restores the previous intent',()=>{
 for(const filesystem of [true,false])for(const playing of [true,false]){
  const {c,start}=otaSession();c.playing=playing;
  const request=start(undefined,filesystem);
  assert.ok(request.admitted);assert.equal(c.phase,0);assert.equal(c.playing,false);
  request.disconnect();
  assert.equal(c.phase,'failed');assert.equal(c.playing,playing);assert.equal(c.paused,false);
 }
});

test('a bad header or password never pauses the station or changes the screen',()=>{
 const {c,events,start}=otaSession();
 assert.equal(start(100,false,false).error,'magic');
 c.otaRequestPassword=()=> 'wrong';
 assert.equal(start().error,'password');
 assert.equal(c.phase,'idle');assert.equal(c.playing,true);assert.deepEqual(events,[]);
});

test('timeout waiting for the pump aborts without erasing or rewriting the mounted filesystem',()=>{
 const {c,events,start}=otaSession();c.stuck=true;
 const req=start();assert.equal(req.error,'busy');assert.ok(!req.admitted);
 assert.equal(c.phase,'failed');assert.equal(c.playing,true);assert.equal(c.paused,false);
 assert.deepEqual(events,['pause','backup','allocate','stop','abort','resume']);
});

test('failed finalization never publishes 100 percent or leaves the player stopped',()=>{
 const {c,start}=otaSession();const req=start(1024,false);
 c.Update.end=()=>false;c.finishOtaUpload(req);
 assert.equal(c.phase,'failed');assert.equal(c.playing,true);assert.equal(c.otaUploadOk,false);
});
