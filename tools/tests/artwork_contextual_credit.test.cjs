const assert=require('node:assert/strict'),test=require('node:test'),fs=require('node:fs'),path=require('node:path');
const {contextual,exact}=require('./helpers/artwork_credit_match.cjs');
const cpp=fs.readFileSync(path.resolve(__dirname,'../../src/artwork/artwork_cache.cpp'),'utf8');
const wantedArtist='Geszti Péter & Lotfi Begi feat. Presser Gábor', wantedTitle="Embertelen Dal '22";
const foundArtist='Geszti & Lotfi Begi', foundTitle="Embertelen dal'22 (feat. Presser Gábor & Káté)";
const fixture=require('./fixtures/artwork-credit-examples.json');

test('dotted titles reconcile the Bad Omens / Poppy recording without losing artist or version checks',()=>{
  const matches=(a,t)=>contextual(a,t,'Bad Omens','VAN feat. Poppy');
  for(const name of ['V.A.N','v.a.n.','VAN']) assert.equal(matches('Bad Omens & Poppy',name),true,name);
  assert.equal(contextual('Bad Omens & Poppy','VAN','Bad Omens','V.A.N feat. Poppy'),true);
  for(const a of ['Bad Omens','Bad Omens & Other','Twinkle Twinkle Little Rock Star','Other & Poppy'])
    assert.equal(matches(a,'V.A.N'),false,a);
  for(const t of ['V.A.N (LIVE 2024) (Original Soundtrack)','V.A.N (Remix)','V.A.M','V A N','VA.N'])
    assert.equal(matches('Bad Omens & Poppy',t),false,t);
});

test('Instruction remembers the swapped lead only for the identical recording',()=>{
  const credit={}, query='Instruction feat. Jax Jones, Stefflon Don';
  const hit='Instruction (feat. Demi Lovato & Stefflon Don)';
  assert.equal(contextual('Jax Jones',hit,'Demi Lovato',query,null,null,credit),true);
  assert.equal(credit.swapped,true);
  for(const other of [hit+' [Mr Eazi Remix]',hit.replace('Stefflon Don','Other'),hit+' [Karaoke]','Instruction']){
    const bad={};
    assert.equal(contextual('Jax Jones',other,'Demi Lovato',query,null,null,bad),false);
    assert.ok(!bad.swapped);
  }
  const ordinary={};
  assert.ok(contextual('Bad Omens & Poppy','V.A.N','Bad Omens','VAN feat. Poppy',null,null,ordinary));
  assert.ok(!ordinary.swapped);
});

test('Darkside admits the slash spelling only with the same version and complete corroborated lineup',()=>{
  const query='Darkside feat. AuRa, Tomine Harket', artist='Alan Walker';
  const full='Darkside (feat. Au/Ra & Tomine Harket)', trio=artist+', Au/Ra & Tomine Harket';
  for(const [a,t] of [[artist,full],[trio,'Darkside'],[artist+' feat. Au/Ra & Tomine Harket','Darkside']]){
    const credit={};
    assert.equal(exact(a,t,artist,query),false);
    assert.equal(contextual(a,t,artist,query,null,null,credit),true);
    assert.equal(credit.recoveryOnly,true);
  }
  for(const [a,t] of [[trio,'Darkside (Sped up Remix)'],[artist,'Darkside'],[artist,full+' [Live]'],
      [artist,full.replace('Au/Ra','Au Ra')],[artist,full.replace('Tomine Harket','Wrong Guest')],
      ['Neoni',full],['EdKara',full+' [Karaoke No Guide Melody Version]']])
    assert.equal(contextual(a,t,artist,query,null,null,{}),false,a+' / '+t);
  assert.equal(contextual(artist,'Darkside feat. Au/Ra',artist,'Darkside feat. AuRa',null,null,{}),false);
});

test('Danubius Morning After Dark accepts the same recording with the two leads exchanged',()=>{
  const title='Morning After Dark';
  const wanted=[title+' feat. Timbaland, Soshy',title+' (ft. SoShy & Timbaland)'];
  const found=[title+' (Featuring Nelly Furtado & SoShy)',title+' (feat. Nelly Furtado & SoShy)'];
  for(const query of wanted) for(const full of found) {
    const reason={};
    assert.equal(contextual('Timbaland',full,'Nelly Furtado',query,null,reason),true,full);
    assert.equal(reason.value,'recording credits verified');
    assert.equal(contextual('Nelly Furtado',query,'Timbaland',full),true);
  }
  for(const candidate of [title,title+' (feat. Nelly Furtado)',title+' (feat. Nelly Furtado & Another)',
      title+' (feat. Nelly Furtado & SoShy & Extra Guest)',title+' (feat. Nelly & SoShy)',
      found[0]+' [Feed Me Remix]',found[1]+' (Live)',found[0]+' (Acoustic)',
      title+' (Moto Blanco Radio)',title+' (Made Famous by Timbaland feat. Nelly Furtado & SoShy)'])
    assert.equal(contextual('Timbaland',candidate,'Nelly Furtado',wanted[0]),false,candidate);
  assert.equal(contextual('Ringtone Hitmakers',found[0],'Nelly Furtado',wanted[0]),false);
  const reason={};
  assert.equal(contextual('Timbaland',title+' (feat. Nelly Furtado & SoShy & Extra Guest)',
                          'Nelly Furtado',wanted[0],null,reason),false);
  assert.equal(reason.value,'different lead artist without identical recording credits');
});
test('supplied Geszti recording reconciles field placement, a recording-only short name and additional explicit feature',()=>{
  assert.equal(exact(foundArtist,foundTitle,wantedArtist,wantedTitle),false);
  const reason={};assert.equal(contextual(foundArtist,foundTitle,wantedArtist,wantedTitle,null,reason),true);
  assert.equal(reason.value,'recording credits verified');
  assert.equal(contextual('Geszti','Another Song','Geszti Péter','Another Song'),false);
  assert.equal(fixture.itunes.track.collectionId,fixture.itunes.album.collectionId);
  assert.equal(contextual(fixture.itunes.track.artistName,fixture.itunes.track.trackName,wantedArtist,wantedTitle),true);
});
test('short artist spelling needs both another exact main artist and a requested guest',()=>{
  for(const [a,t,w] of [
    ['Geszti',"Embertelen dal'22 feat. Presser Gábor",'Geszti Péter feat. Presser Gábor'],
    [foundArtist,"Embertelen dal'22",'Geszti Péter & Lotfi Begi'],
    ['Geszti & Lotfi',foundTitle,wantedArtist],
    ['Geszti Tribute & Lotfi Begi',foundTitle,wantedArtist],
    ['Geszti & Another Producer',foundTitle,wantedArtist],
    [foundArtist,"Embertelen dal'22 feat. Geszti",'Geszti Péter & Lotfi Begi feat. Geszti'],
    [foundArtist,"Embertelen dal'22 feat. Wrong Guest & Káté",wantedArtist]
  ]) assert.equal(contextual(a,t,w,wantedTitle),false,`${a} / ${t}`);
});
test('context cannot erase a different title, year, named remix or live/cover version',()=>{
  for(const t of ["Embertelen dal'23 feat. Presser Gábor & Káté",'Embertelen dal (Live, Budapest Arena 2025)',
     "Embertelen dal'22 (Live) feat. Presser Gábor & Káté", "Embertelen dal'22 (Remix) feat. Presser Gábor & Káté",
     "Embertelen dal'22 (Karaoke) feat. Presser Gábor & Káté", "Another Song feat. Presser Gábor & Káté"])
    assert.equal(contextual(foundArtist,t,wantedArtist,wantedTitle),false,t);
  assert.equal(contextual('Main','Song (DJ B Remix) feat. Guest','Main','Song (DJ A Remix) feat. Guest'),false);
  assert.equal(contextual('Main','Song (DJ A Remix) feat. Guest','Main','Song (DJ A Remix) feat. Guest'),true);
});
test('artist and title fields can distribute all requested credits differently',()=>{
  assert.equal(contextual('Henri PFR','Make Love feat. Carston','Henri PFR & Carston','Make Love'),true);
  assert.equal(contextual('Henri PFR','Make Love','Henri PFR & Carston','Make Love'),false);
  assert.equal(contextual('Main & First Guest','Song feat. Second Guest','Main','Song feat. First Guest & Second Guest'),true);
  assert.equal(contextual('Main','Song feat. First Guest & Extra Guest','Main feat. First Guest','Song'),true);
  assert.equal(contextual('Main & Wrong Artist','Song feat. First Guest','Main feat. First Guest','Song'),false);
});
test('explicit conflicting title guests never gain a wildcard from an artist-field credit',()=>{
  assert.equal(contextual('Ofenbach & Nick Waterhouse','Katchi feat. Another Guest','Ofenbach','Katchi feat. Nick Waterhouse'),false);
  assert.equal(contextual('Ofenbach & Another Guest','Katchi','Ofenbach','Katchi feat. Nick Waterhouse'),false);
  assert.equal(contextual('Ofenbach','Katchi feat. Nick Waterhouse & Additional Guest','Ofenbach','Katchi feat. Nick Waterhouse'),true);
});
test('ambiguous guest/version words and malformed or oversized inputs remain conservative',()=>{
  assert.equal(contextual('Main','Song feat. Little Mix Remix','Main','Song feat. Little Mix'),false);
  assert.equal(contextual('Main & Little Mix','Song','Main','Song feat. Little Mix'),true);
  assert.equal(contextual(foundArtist,foundTitle,'x'.repeat(385),wantedTitle),false);
  assert.equal(contextual('Main','Song (feat. Guest','Main','Song feat. Guest'),false);
});
function block(marker){const at=cpp.indexOf('{',cpp.indexOf(marker));let depth=0;for(let i=at;i<cpp.length;i++){if(cpp[i]==='{')depth++;if(cpp[i]==='}'&&!--depth)return cpp.slice(at,i+1);}throw Error(marker);}
// Use the production owner checks as well as the recording comparison. A
// correct song match alone did not catch the original Instruction regression.
function releaseClassifier(){
  const m=require('./helpers/artwork_credit_match.cjs');
  const {parse}=require('./helpers/artwork_track_parts.cjs');
  const kinds=Object.fromEntries(['Album','Single','ArtistCollection','Unverified','Compilation','CreditRecovery'].map(k=>[k,k]));
  const code=marker=>block(marker).replace(/AlbumArtworkKind::/g,'kinds.').replace(/\.length\(\)/g,'.length')
    .replace(/\.c_str\(\)/g,'').replace(/const (String|auto) /g,'const ').replace('AlbumArtworkKind kind =','let kind =');
  const compilation=new Function('artist',code('static bool isCompilationArtist(')
    .replace('artist.trim();','artist=artist.trim();').replace('artist.toLowerCase();','artist=artist.toLowerCase();'));
  const owns=new Function('isCompilationArtist','artworkArtistsMatch','albumArtist','trackArtist','verifiedAliases=null',
    code('static bool albumArtistOwnsTrack(')).bind(null,compilation,m.artistsMatch);
  const albumKind=new Function('kinds','isCompilationArtist','albumArtistOwnsTrack','compilationAlbumTitle','collectionMetadata',
    'albumArtist','trackArtist','albumTitle','primaryType','collection','verifiedAliases=null',
    code('static AlbumArtworkKind albumArtworkKind(').replace('ArtworkReleaseRank::collectionMetadata','collectionMetadata')
      .replace('String lower =','let lower =').replace('lower.toLowerCase();','lower=lower.toLowerCase();'))
    .bind(null,kinds,compilation,owns,t=>/greatest hits|soundtrack/i.test(t),(_c,_g,t)=>t==='compile');
  return new Function('albumArtworkKind','kinds','parse','normalizeArtworkText','album','requestedArtist','owner',
    'title','type="Album"','collection=false','aliases=null',
    code('static AlbumArtworkKind storeArtworkKind(').replace('ArtworkTrackParts::parse','parse')
      .replace('String(primary.data(), primary.size())','primary')).bind(null,albumKind,kinds,parse,m.normalizeArtworkText);
}
test('verified release owner must be one of the two reciprocal leads, never just a common guest',()=>{
  const classify=releaseClassifier(), evidence={}, query='Demi Lovato', title='Tell Me You Love Me (Deluxe)';
  const trackArtist='Jax Jones';
  assert.ok(contextual(trackArtist,'Instruction (feat. Demi Lovato & Stefflon Don)',query,
    'Instruction feat. Jax Jones, Stefflon Don',null,null,evidence));
  const pending={quality:-1,trackArtist,evidence};
  assert.equal(classify(pending,query,'Demi Lovato',title),'CreditRecovery');
  assert.equal(classify(pending,query,'Jax Jones','Normal artist album'),'Album');
  assert.equal(classify(pending,query,'Jax Jones','Instruction - Single'),'Single');
  assert.equal(classify({...pending,evidence:{}},query,'Demi Lovato',title),'Compilation');
  for(const owner of ['Various Artists','Stefflon Don','Demi','Other','Demi Lovato & Another'])
    assert.equal(classify(pending,query,owner,title),'Compilation',owner);
  assert.equal(classify(pending,query,'',title),'Unverified');
  assert.equal(classify(pending,query,'Demi Lovato',title,'Album',true),'ArtistCollection');
  assert.equal(classify(pending,query,'Demi Lovato','Greatest Hits'),'ArtistCollection');
  assert.equal(classify(pending,query,'Demi Lovato',title,'compile'),'ArtistCollection');
});
test('reciprocal duets from the log need two full credits and a verified release',()=>{
  const classify=releaseClassifier();
  for(const [lead,guest,title,record,kind] of [
    ['Kygo','Kodaline','Raging','Cloud Nine','Album'],
    ['Martin Solveig','ALMA','All Stars','All Stars (feat. Alma) - Single','Single']
  ]) {
    const request=title+' feat. '+lead, song=title+' (feat. '+guest+')', artist=guest.toLowerCase();
    const evidence={};
    assert.equal(contextual(lead,song,artist,request),false);
    assert.equal(contextual(lead,song,artist,request,null,null,evidence),true);
    assert.equal(evidence.recoveryOnly,true);
    const row={quality:-1,trackArtist:lead,evidence};
    assert.equal(classify(row,artist,lead,record,kind),'CreditRecovery');
    assert.equal(classify(row,artist,artist,record),'Compilation');
    assert.equal(classify(row,artist,lead,'Greatest Hits'),'ArtistCollection');
    assert.equal(classify(row,artist,'',record),'Unverified');
    for (const bad of [title,song+' [Mercer Remix]',song+' (Live)',song+' [Club Mix]',
                       song.replace(guest,'Other'),song.replace(guest,guest+' & Extra')])
      assert.equal(contextual(lead,bad,artist,request,null,null,{}),false,bad);
  }
});
test('ATC is bound to the returned Apple identity, and unrelated Berkes Olivér features stay rejected',()=>{
  const {itunesArtistAlias}=require('./helpers/artwork_credit_policy.cjs');
  assert.ok(itunesArtistAlias(1451667444,'a touch of class','atc'));
  assert.ok(!itunesArtistAlias(42,'a touch of class','atc'));
  assert.ok(!itunesArtistAlias(1451667444,'a tribute concert','atc'));
  assert.equal(contextual('T. Danny','Ha Nem Alszol (feat. Berkes Olivér)','Berkes Oliver','Csak Barat Vagyok',null,null,{}),false);
  assert.doesNotMatch(cpp,/"http:\/\/musicbrainz\.org\/ws\/2\//);
});
test('Why Oh Why can use Planet Pop only for the exact Apple artist, title and album owner',()=>{
  const {normalizeArtworkText}=require('./helpers/artwork_credit_match.cjs');
  const {itunesArtistAlias}=require('./helpers/artwork_credit_policy.cjs');
  const marker='if (!quality && !alternate && !search.artistIdentityAmbiguous';
  const from=cpp.indexOf(marker);
  assert.ok(from>=0);
  const condition=cpp.slice(from,cpp.indexOf('if (quality) {',from))
    .replaceAll('ArtworkCreditPolicy::','policy.').replaceAll('.c_str()','').replace('.as<unsigned long>()','');
  const verify=new Function('policy','normalizeArtworkText','exactTrackMatch','foundTitle','id','alternate','ambiguous',
    'const foundArtist="A Touch of Class",artist="ATC",lookupTitle="Why Oh Why",result={artistId:id},'+
    'search={artistIdentityAmbiguous:ambiguous},evidence={},albumArtTrace=()=>{};let quality=0;'+condition+
    'return {quality,evidence,trackArtist:foundArtist};')
    .bind(null,{itunesArtistAlias,ATC_ITUNES_ID:1451667444},normalizeArtworkText,exact);
  const classify=releaseClassifier();
  const valid=verify('Why Oh Why',1451667444,false,false);
  assert.equal(valid.quality,-1);
  assert.equal(classify(valid,'ATC','A Touch of Class','Planet Pop'),'CreditRecovery');
  assert.equal(classify(valid,'ATC','Various Artists','Planet Pop'),'Compilation');
  for(const args of [['Why Oh Why (Wicked Kid Radio Edit)',1451667444],['Why Oh Why',5],
                     ['Why Oh Why',1451667444,true],['Why Oh Why',1451667444,false,true]])
    assert.equal(verify(...args).quality,0);
});
test('a verified slash spelling needs an actual artist album or single',()=>{
  const classify=releaseClassifier(), evidence={}, artist='Alan Walker';
  assert.ok(contextual(artist,'Darkside (feat. Au/Ra & Tomine Harket)',artist,
      'Darkside feat. AuRa, Tomine Harket',null,null,evidence));
  const row={quality:-1,trackArtist:artist,evidence};
  assert.equal(classify(row,artist,artist,'Original'),'CreditRecovery');
  assert.equal(classify(row,artist,artist,'Darkside - Single'),'CreditRecovery');
  assert.equal(classify(row,artist,'Another','Original'),'Compilation');
  assert.equal(classify(row,artist,'','Original'),'Unverified');
  assert.equal(classify(row,artist,artist,'Original','Album',true),'ArtistCollection');
});
test('contextual candidates require verified own albums or singles, never unverified or collection fallbacks',()=>{
  const code=block('static bool artworkMatchAllowsRelease(').replace(/AlbumArtworkKind::/g,'kindEnum.');
  const kindEnum=Object.fromEntries(['Album','Single','ArtistCollection','Unverified','Compilation'].map(x=>[x,x]));
  const allows=new Function('kindEnum','artworkMatchNeedsVerifiedAlbum','quality','kind',code).bind(null,kindEnum,q=>q<=2);
  for(const [kind,expected] of Object.entries({Album:true,Single:true,ArtistCollection:false,Unverified:false,Compilation:false}))
    assert.equal(allows(-1,kind),expected,kind);
  kindEnum.CreditRecovery='CreditRecovery';
  for(const q of [-2,-1,0,1,2,3,4]) assert.equal(allows(q,'CreditRecovery'),q===-1);
  assert.equal(allows(4,'Unverified'),true);assert.equal(allows(2,'Single'),false);
});
test('normal matching returns before the new work; no new provider or larger deadline is introduced',()=>{
  const code=block('auto matchCandidate =');
  assert.ok(code.indexOf('if (quality) return quality')<code.indexOf('contextualCreditTrackMatch('));
  const fast=new Function('matchQuality','contextualCreditTrackMatch','foundArtist','foundTitle','artist','lookupTitle','search','rejectionReason','evidence=null',
    code.replace('const int quality','const quality').replace('&search.artistAliases','search.artistAliases').replace('&rejectionReason','rejectionReason'));
  let strictCalls=0;
  for(let i=0;i<1000;i++) assert.equal(fast(()=>{strictCalls++;return 4;},()=>{throw Error('extra matching on a fast success');},'Artist','Song','Artist','Song',{},{}),4);
  assert.equal(strictCalls,1000);
  assert.match(cpp,/deadlineRemaining\(requestDeadlineMs\) > 1500 && !cancelled\(\)/);
  assert.match(cpp,/!quality && incompleteTrack.isNull\(\)/);
  assert.match(cpp,/albums.empty\(\) && !incompleteTrack.isNull\(\)/);
  const fastScan=cpp.indexOf('for (JsonObject track : tracks)');
  const detailLookup=cpp.indexOf('"https://api.deezer.com/track/"');
  const firstInsert=cpp.indexOf('target.push_back',fastScan);
  assert.ok(fastScan>=0 && firstInsert>fastScan && detailLookup>firstInsert);
  assert.match(cpp.slice(fastScan,firstInsert),/auto& target = evidence\.recoveryOnly \? recoveryAlbums : albums/);
  assert.equal((cpp.match(/"https:\/\/api.deezer.com\/track\/"/g)||[]).length,1);
  assert.match(cpp,/detail,\s*deadlineMs, cancelled, nullptr, requestDeadlineMs/);
});
