const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const { withoutFeatureCredit } = require('./helpers/artwork_title_policy.cjs');
const root = path.resolve(__dirname, '../..');
const read = p => fs.readFileSync(path.join(root, p), 'utf8');
const cpp = read('src/artwork/artwork_cache.cpp');
const policy = read('src/artwork/album_search_policy.h');
const titles = read('src/artwork/artwork_title_match.h');
function block(source, marker) {
  const at = source.indexOf(marker); assert.ok(at >= 0, marker);
  const start = source.indexOf('{', at); let depth = 0;
  for (let i = start; i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    if (source[i] === '}' && --depth === 0) return source.slice(start, i + 1);
  }
  throw new Error(marker);
}
const roundSource = policy.slice(policy.indexOf('class MusicBrainzRound'));
const roundBody = roundSource.slice(roundSource.indexOf('public:') + 7, roundSource.indexOf('private:'))
  .replace(/constexpr bool (\w+)\(\) const/g, '$1()')
  .replace(/constexpr (?:bool|void) (\w+)\(\)/g, '$1()')
  .replace(/\b(deferred_|retrying_|retryConsumed_)\b/g, 'this.$1');
const Round = new Function(`return class { deferred_=false; retrying_=false; retryConsumed_=false; ${roundBody} }`)();
const fetchBody = block(cpp, 'auto fetchMusicBrainz =')
  .replace('int status = 0;', 'let status = 0;')
  .replace('uint32_t retryAfterMs = 0;', 'let retryAfterMs = 0;')
  .replace('static_cast<unsigned long>(musicBrainzPause.durationMs / 1000)', 'musicBrainzPause.durationMs / 1000')
  .replace('const bool ok = fetchArtworkJson(url, target ? *target : doc, deadlineMs, cancelled, &status, requestDeadlineMs, &retryAfterMs);',
    'const ok = fetchApi(url, (value, retry = 0) => { status = value; retryAfterMs = retry; });');
const fetchMb = new Function('search', 'waitForMusicBrainz', 'fetchApi', 'albumArtTrace', 'url',
  'musicBrainzPause = {response(){}}', 'millis = () => 0', fetchBody);
test('MusicBrainz forwards server timing and status to the cross-song pause', () => {
  const search = { musicBrainz: new Round() }, events = [];
  fetchMb(search, () => true, (_url, set) => { set(503, 65000); return false; },
    () => {}, '/recording/', {response(...args){ events.push(args); }}, () => 3100);
  assert.deepEqual(events, [[3100, 503, 65000]]);
  const gate = block(cpp, 'auto waitForMusicBrainz =');
  assert.ok(gate.includes('if (musicBrainzPause.remaining(millis())) return false;'));
});
test('503 suppresses all intermediate MusicBrainz calls, including artist verification; retry is bounded', () => {
  const search = { musicBrainz: new Round(), retryReleaseGroup: false };
  const calls = [], events=[]; let waits = 0;
  const run = (url, status) => fetchMb(search, () => { ++waits; return true; },
    (url, setStatus) => { calls.push(url); setStatus(status); return status === 200; }, line=>events.push(line), url);
  assert.equal(run('/recording/?query=title', 503), false);
  assert.equal(run('/release-group/?query=title', 200), false);
  assert.equal(run('/artist/artist-id', 200), false);
  assert.equal(waits, 1); assert.equal(calls.length, 1);
  assert.ok(!events.some(msg=>msg.includes('starting one API request')));
  assert.equal(search.musicBrainz.beginRetry(), true);
  assert.equal(run('/artist/artist-id', 503), false);
  assert.equal(run('/recording/?query=title', 200), false);
  assert.equal(calls.length, 2); assert.equal(search.musicBrainz.beginRetry(), false);
  assert.equal(events.filter(msg=>msg.includes('starting one API request')).length,1);
});
test('ordinary misses and non-503 failures do not schedule the special retry', () => {
  for (const status of [200, 404, -1]) {
    const search = { musicBrainz: new Round() };
    fetchMb(search, () => true, (_url, setStatus) => { setStatus(status); return status === 200; }, () => {}, '/recording/?');
    assert.equal(search.musicBrainz.beginRetry(), false);
  }
});
test('a failed release-group query is remembered, and a new song has a fresh policy', () => {
  const search = { musicBrainz: new Round(), retryReleaseGroup: false };
  fetchMb(search, () => true, (_url, setStatus) => { setStatus(503); return false; }, () => {}, '/release-group/?query=x');
  assert.equal(search.retryReleaseGroup, true); assert.equal(new Round().canRequest(), true);
});

const budgetClass = policy.slice(policy.indexOf('class Budget'), policy.indexOf('// One song'));
const budgetBody = budgetClass.slice(budgetClass.indexOf('public:') + 7, budgetClass.indexOf('private:'))
  .replace('constexpr explicit Budget(uint32_t started) : started_(started) {}', 'constructor(started) { this.started_=started; }')
  .replace(/constexpr (?:uint32_t|bool) (\w+)\(uint32_t now\) const/g, '$1(now)')
  .replace(/const uint32_t /g, 'const ').replace(/metadataRemaining\(/g, 'metadataRemaining(')
  .replace(/return remaining\(/g, 'return this.remaining(')
  .replace(/= metadataRemaining\(/g, '= this.metadataRemaining(')
  .replace(/return now \+ metadataRemaining\(/g, 'return now + this.metadataRemaining(')
  .replace(/return metadataRemaining\(/g, 'return this.metadataRemaining(');
const Budget = new Function('LOOKUP_BUDGET_MS','IMAGE_BUDGET_MS','PROVIDER_BUDGET_MS','MIN_PROVIDER_BUDGET_MS',`return class { ${budgetBody} remaining(now,limit) { const elapsed=(now-this.started_)>>>0; return elapsed>=limit?0:limit-elapsed; } }`)(35000,12000,12000,3000);
const fallbackEmpty = block(read('src/artwork/artwork_cache.h'), 'bool empty() const')
  .replace(/(\w+)\.empty\(\)/g, 'this.$1.length === 0');
const searchBody = block(cpp, 'bool ArtworkCache::resolveAndDownloadAlbumArtwork(')
  .replace('const ArtworkRamWorkPriority priority;', '') // Tested by artwork_ram_priority.test.cjs.
  .replace('const AlbumSearchPolicy::Budget budget(searchStartedMs);', 'const budget = new Budget(searchStartedMs);')
  .replace('AlbumArtworkFallbacks fallbacks;', 'const fallbacks = { singles:[], sharedSingles:[], artistCollections:[], unverified:[], compilations:[], subtitleSingles:[], empty() ' + fallbackEmpty + ' };')
  .replace('AlbumArtworkSearch search;', 'const search = { musicBrainz:new Round(), itunesMiss:false, creditCovers:[] };')
  .replace(/const AlbumArtworkProvider providers\[\] = \{([\s\S]*?)\};/, 'const providers = [$1];')
  .replace(/AlbumArtworkProvider::/g, 'Provider.')
  .replace(/const char\* providerNames\[\] = \{([\s\S]*?)\};/, 'const providerNames = [$1];')
  .replace(/sizeof\(providers\) \/ sizeof\(providers\[0\]\)/g, 'providers.length')
  .replace(/sizeof\(providerNames\) \/ sizeof\(providerNames\[0\]\)/g, 'providerNames.length')
  .replace(/std::vector<String> candidates;/g, 'let candidates=[];')
  .replace(/const std::vector<String>\* fallbackStages\[\] = \{([\s\S]*?)\};/, (_m, list) => 'const fallbackStages = [' + list.replace(/&/g, '') + '];')
  .replace(/candidates = \*fallbackStages\[([^\]]+)\];/, 'candidates = [...fallbackStages[$1]];')
  .replace(/candidates.resize\(2\)/g, 'candidates.length = 2')
  .replace(/candidates.size\(\)/g, 'candidates.length')
  .replace('!search.creditCovers.empty()', 'search.creditCovers.length > 0')
  .replace(/!fallbacks\.(\w+)\.empty\(\)/g, 'fallbacks.$1.length > 0')
  .replace(/fallbacks\.(\w+)\.size\(\)/g, 'fallbacks.$1.length')
  .replace(/PlayerStateSnapshot current = PlayerState::instance\(\).snapshot\(\);/g, 'let current = player.snapshot();')
  .replace(/PlayerState::instance\(\).snapshot\(\)/g, 'player.snapshot()')
  .replace(/for \(const String& candidate : candidates\)/g, 'for (const candidate of candidates)')
  .replace(/min<uint32_t>/g, 'Math.min')
  .replace('static_cast<unsigned long>((remainingMs + 999) / 1000)', 'Math.ceil(remainingMs / 1000)')
  .replace(/static_cast<unsigned(?: long)?>\(([^)]+)\)/g, '$1')
  .replace(/&memoryUnavailable/g, 'memoryUnavailable')
  .replace(/const (?:unsigned long|uint32_t|size_t|bool) /g, 'const ')
  .replace(/\b(?:unsigned long|uint32_t|size_t|bool) /g, 'let ');
function runSearch({ initial503 = true, retryCover = false, earlyCover = false, single = false, cancel = false, elapsed = 0, providerAction, captureBudgets = false, pauseUntil = 0, trace = () => {} } = {}) {
  const calls = [], downloads = [], imageBudgets = [];
  let now = 0, title = { c_str: () => 'song' };
  const image = name => ({ name, c_str: () => name });
  const context = {
    Round, Budget, Provider: { MusicBrainz:'MB', Wikipedia:'wiki', ITunes:'iTunes', Deezer:'Deezer', ITunesAlternate:'alternate' },
    millis: () => now, ALBUM_ART_LOOKUP_BUDGET_MS:35000, ALBUM_ART_IMAGE_BUDGET_MS:12000,
    artist: { c_str: () => 'artist' }, title, key:'key', outPath:{ c_str: () => 'ready' }, albumArtTrace:trace, musicBrainzPause:{remaining:at=>Math.max(0,pauseUntil-at)},
    player: { snapshot: () => ({ playing:true, artist:context.artist, title }) },
    idlePrewarmCancellationRequested: () => false, lastDownloadStatus: () => ({ c_str: () => '' }),
    download: (candidate, _path, budget) => { downloads.push(candidate.name); imageBudgets.push(budget); return true; },
    resolveAlbumArtworkUrls: (_a, _t, provider, _deadline, fallbacks, search) => {
      calls.push(provider + (provider === 'MB' && search.musicBrainz.retrying() ? '-retry' : ''));
      if (providerAction) return providerAction({provider, deadline:_deadline, now, advance:ms=>now+=ms, image, fallbacks, search});
      if (provider === 'MB') {
        search.musicBrainz.requestStarted();
        if (search.musicBrainz.retrying()) return retryCover ? [image('retry-cover')] : [];
        if (initial503) search.musicBrainz.serviceUnavailable();
      }
      if (provider === 'iTunes') {
        if (single) fallbacks.singles.push(image('single'));
        if (earlyCover) return [image('own-album')];
      }
      if (provider === 'Deezer') { if (cancel) title = { c_str: () => 'new song' }; now = elapsed; }
      return [];
    }
  };
  const run = new Function(...Object.keys(context), searchBody);
  const result = run(...Object.values(context));
  return { result, calls, downloads, ...(captureBudgets ? { imageBudgets, elapsed:now } : {}) };
}
test('production search retries MusicBrainz after other providers and before saved fallback images', () => {
  assert.deepEqual(runSearch({ retryCover:true }), {
    result:true, calls:['MB','iTunes','Deezer','MB-retry'], downloads:['retry-cover']
  });
  assert.deepEqual(runSearch({ single:true }), {
    result:true, calls:['MB','iTunes','Deezer','MB-retry'], downloads:['single']
  });
});
test('an active MusicBrainz pause skips the retry stage and reports the time left', () => {
  const events=[];
  const paused = runSearch({single:true, elapsed:5000, pauseUntil:1200000, trace:(...args)=>events.push(args)});
  assert.deepEqual(paused.calls,['MB','iTunes','Deezer']);
  assert.deepEqual(paused.downloads,['single']);
  assert.ok(events.some(([line,time])=>line.includes('retry skipped') && time===1195));
  assert.ok(!events.some(([line])=>line.includes('one API request')));
  assert.deepEqual(runSearch({elapsed:1000,pauseUntil:1000,retryCover:true}).downloads,['retry-cover']);
});

test('credit recovery never displaces a previously working provider, album or fallback', () => {
  for (const winner of ['Deezer','alternate','wiki','singles','sharedSingles','artistCollections',
                        'unverified','compilations','subtitleSingles','credit']) {
    const result = runSearch({providerAction:({provider,search,image,fallbacks})=>{
      if(provider==='iTunes'){
        search.itunesMiss=true;
        search.creditCovers.push(image('credit'));
        if (Array.isArray(fallbacks[winner])) fallbacks[winner].push(image(winner));
      }
      return provider===winner?[image(provider)]:[];
    }});
    assert.deepEqual(result.downloads,[winner]);
    if(winner==='credit') assert.deepEqual(result.calls,['MB','iTunes','Deezer','alternate','wiki']);
  }
});

test('Wikipedia rescues a complete miss after both store searches with one image budget', () => {
  const result = runSearch({captureBudgets:true, providerAction:({provider,search,image,advance}) => {
    if (provider === 'iTunes') search.itunesMiss = true;
    advance(1800);
    return provider === 'wiki' ? [image('song-cover')] : [];
  }});
  assert.deepEqual(result.calls, ['MB','iTunes','Deezer','alternate','wiki']);
  assert.deepEqual(result.downloads, ['song-cover']);
  assert.deepEqual(result.imageBudgets, [12000]);
  assert.equal(result.result, true);
  assert.equal(runSearch({cancel:true}).calls.includes('wiki'), false);
});
test('a successful iTunes miss can be rescued after the deferred retry, with the full image window', () => {
  for (const kind of ['singles','compilations']) {
    const result = runSearch({captureBudgets:true, providerAction:({provider, search, advance, image, fallbacks}) => {
      if (provider === 'MB') {
        search.musicBrainz.requestStarted();
        search.musicBrainz.serviceUnavailable();
      }
      if (provider === 'iTunes') search.itunesMiss = true;
      if (provider === 'alternate') fallbacks[kind].push(image(kind));
      advance(2000);
      return [];
    }});
    assert.deepEqual(result.calls, ['MB','iTunes','Deezer','MB-retry','alternate']);
    assert.deepEqual(result.downloads, [kind]);
    assert.deepEqual(result.imageBudgets, [12000]);
  }
});
test('no extra store queries on service failure, an expired metadata budget or any known fallback', () => {
  for (const kind of ['error','budget','singles','sharedSingles','artistCollections','unverified','compilations','subtitleSingles']) {
    const result = runSearch({providerAction:({provider, search, advance, image, fallbacks}) => {
      if (provider === 'iTunes') search.itunesMiss = kind !== 'error';
      if (provider === 'Deezer') {
        if (kind === 'budget') advance(20500);
        else if (kind !== 'error') fallbacks[kind].push(image(kind));
      }
      return [];
    }});
    assert.deepEqual(result.calls, kind === 'error' ? ['MB','iTunes','Deezer','wiki'] : ['MB','iTunes','Deezer']);
    assert.deepEqual(result.downloads, ['error','budget'].includes(kind) ? [] : [kind]);
  }
});
// Run the firmware's URL construction and recording gate with the catalogue
// rows that matter for these misses. The ESP32 fixtures cover the raw labels.
const store = cpp.slice(cpp.indexOf('const bool alternate = provider == AlbumArtworkProvider::ITunesAlternate'),
  cpp.indexOf('bool ArtworkCache::resolveAndDownloadAlbumArtwork'));
const queryLoop = store.slice(store.indexOf('for (unsigned attempt'), store.indexOf('unsigned long requestStartedMs'))
  .replace('unsigned attempt', 'let attempt').replace(/(\d+)u/g, '$1')
  .replace('const char* store', 'let store').replace('String itunesUrl', 'let itunesUrl')
  .replace('word.empty()', '!word.length').replace('String(word.data(), word.size())','word')
  .replace('AlbumSearchPolicy::MIN_PROVIDER_BUDGET_MS','3000');
const storeQueries = new Function('artistQuery','titleQuery','word','alternate','cancelled','deadlineRemaining',
  'const queries=[], requestDeadlineMs=12000, idlePrewarmCancellationRequested=()=>false, albumArtTrace=()=>{}, encodeArtworkQuery=encodeURIComponent;' +
  queryLoop + 'queries.push(itunesUrl); } return queries;');
const quality = store.match(/const int quality = alternate[\s\S]+?;/)[0]
  .replace('const int ', 'const ').replace('&search.artistAliases','[]').replace('&evidence','{}');
const exactStore = new Function('exactTrackMatch','foundArtist','foundTitle','artist','lookupTitle','alternate=true',
  quality + 'return quality;').bind(null, require('./helpers/artwork_credit_match.cjs').exact);
test('storefront fallback retains the original query and verifies albums in the same storefront', () => {
  const artist = 'Jason%20McCoy', title = 'Dear%20Santa';
  const original = 'https://itunes.apple.com/search?term=Jason%20McCoy%20Dear%20Santa&entity=song&limit=16';
  const plan = (alternate, cancelled = () => false, remaining = () => 12000) =>
    storeQueries(artist, title, '', alternate, cancelled, remaining);
  assert.deepEqual(plan(false), [original]);
  assert.deepEqual(plan(true), [original + '&country=HU', original + '&country=CA']);
  let pass = 0;
  assert.deepEqual(plan(true, () => ++pass > 1), [original + '&country=HU']);
  assert.deepEqual(plan(true, () => false, () => 2999), []);
  assert.match(store, /lookup\?id=" \+ albumIds \+ "&entity=album" \+ store/);
  assert.match(store, /if \(!urls\.empty\(\) \|\| !fallbacks\.empty\(\)\) break;/);
  assert.match(store, /if \(itunesOk && doc\["results"\]\.is<JsonArray>\(\)\)/);
});
test('alternate iTunes results require both artist and recording, including on compilations', () => {
  const baddies = ['BADDIES ONLY', "You've Got The Love"];
  const christmas = ['Olivia Olson','All I Want For Christmas Is You'];
  const santa = ['Jason McCoy','Dear Santa'];
  assert.equal(exactStore(...baddies, ...baddies), 4);
  assert.equal(exactStore('Florence + The Machine', baddies[1], ...baddies), 0);
  assert.equal(exactStore(baddies[0], baddies[1] + ' (Extended Mix)', ...baddies), 0);
  const queries = storeQueries('Olivia%20Olson', encodeURIComponent(christmas[1]), 'Christmas', true, () => false, () => 12000);
  assert.equal(queries[0], 'https://itunes.apple.com/search?term=Olivia%20Olson%20Christmas&entity=song&limit=16');
  assert.equal(exactStore('Olivia Olson', 'All I Want for Christmas Is You', ...christmas), 4);
  assert.equal(exactStore('Olivia Olson', 'That Christmas Feeling', ...christmas), 0);
  assert.equal(exactStore('Michael Bublé', christmas[1], ...christmas), 0);
  assert.equal(exactStore(...santa, ...santa), 4);
  assert.equal(exactStore('Jason McCoy', 'Dear Santa (Live)', ...santa), 0);
  assert.equal(exactStore('Various Artists', 'Dear Santa', ...santa), 0);
});
test('a corroborated subtitled single can rescue a miss without replacing any successful search', () => {
  for (const winner of ['singles','sharedSingles','artistCollections','unverified','compilations','subtitleSingles']) {
    const result = runSearch({providerAction:({provider,image,fallbacks}) => {
      if (provider === 'iTunes') fallbacks.subtitleSingles.push(image('subtitleSingles'));
      if (provider === 'Deezer' && winner !== 'subtitleSingles') fallbacks[winner].push(image(winner));
      return [];
    }});
    assert.deepEqual(result.downloads, [winner]);
  }
});
test('a shared EP stays behind ordinary albums and singles, ahead of compilations', () => {
  for (const winner of ['album', 'single', 'shared']) {
    const result = runSearch({providerAction:({provider,image,fallbacks}) => {
      if (provider === 'iTunes') {
        fallbacks.sharedSingles.push(image('shared'));
        fallbacks.compilations.push(image('compilation'));
      }
      if (provider === 'Deezer') {
        if (winner === 'single') fallbacks.singles.push(image('single'));
        if (winner === 'album') return [image('album')];
      }
      return [];
    }});
    assert.deepEqual(result.downloads, [winner]);
  }
});
test('a downloaded own album stops the search and an ordinary miss does not repeat MusicBrainz', () => {
  assert.deepEqual(runSearch({ earlyCover:true }), {
    result:true, calls:['MB','iTunes'], downloads:['own-album']
  });
  assert.deepEqual(runSearch({ initial503:false }), {
    result:false, calls:['MB','iTunes','Deezer','wiki'], downloads:[]
  });
});
test('track change, total deadline and reserved fallback time prevent unnecessary retry', () => {
  assert.equal(runSearch({ cancel:true }).calls.includes('MB-retry'), false);
  assert.equal(runSearch({ elapsed:35000 }).calls.includes('MB-retry'), false);
  const reserved = runSearch({ single:true, elapsed:24000 });
  assert.equal(reserved.calls.includes('MB-retry'), false); assert.deepEqual(reserved.downloads, ['single']);
});

test('a slow first provider leaves another source and the FULL 12-second image window', () => {
  const result = runSearch({ captureBudgets:true, providerAction:({provider,deadline,now,advance,image}) => {
    assert.ok(deadline <= 23000);
    if (provider === 'MB') { assert.equal(deadline,23000); advance(12000); return []; }
    if (provider === 'iTunes') { advance(5000); return []; }
    assert.equal(provider,'Deezer'); assert.equal(deadline,23000);
    advance(6000); return [image('own-album')];
  }});
  assert.equal(result.result,true); assert.deepEqual(result.downloads,['own-album']);
  assert.deepEqual(result.imageBudgets,[12000]); assert.equal(result.elapsed,23000);
});
test('a provider that reaches its local deadline can still return an already verified candidate', () => {
  const result=runSearch({captureBudgets:true,providerAction:({deadline,now,advance,image})=>{
    advance(deadline-now); return [image('verified-before-deadline')];
  }});
  assert.equal(result.result,true); assert.deepEqual(result.calls,['MB']);
  assert.deepEqual(result.imageBudgets,[12000]);
});
test('metadata exhaustion skips remaining providers even without a stored fallback', () => {
  const result=runSearch({captureBudgets:true,providerAction:({deadline,now,advance})=>{
    advance(Math.min(deadline-now,12000)); return [];
  }});
  assert.equal(result.result,false); assert.deepEqual(result.calls,['MB','iTunes']);
  assert.equal(result.elapsed,23000); assert.deepEqual(result.downloads,[]);
});

test('the logged 11.5s MusicBrainz response still reaches its own album at recording 12', () => {
  const fixture=JSON.parse(read('tools/tests/fixtures/artwork-rob-n-raz.json'));
  let examined=0;
  const result=runSearch({captureBudgets:true,providerAction:({provider,deadline,now,advance,image})=>{
    assert.equal(provider,'MB');
    let clock=now+11500;advance(11500);const covers=[];
    for(const recording of fixture.recordings){
      if(clock>=deadline)break;
      ++examined;clock+=300;advance(300);
      if(recording.score<80)continue;
      for(const album of recording.albums) if(album.title==='Circus') covers.push(image(album.title));
    }
    return covers;
  }});
  assert.equal(examined,16);assert.equal(result.result,true);
  assert.deepEqual(result.downloads,['Circus']);assert.deepEqual(result.calls,['MB']);
  assert.deepEqual(result.imageBudgets,[12000]);
});
test('too little time for a new provider goes directly to the known fallback', () => {
  const result=runSearch({captureBudgets:true,providerAction:({provider,advance,fallbacks,image})=>{
    if(provider==='MB'){advance(12000);return [];}
    assert.equal(provider,'iTunes');advance(9500);fallbacks.unverified.push(image('known-cover'));return [];
  }});
  assert.equal(result.result,true);assert.deepEqual(result.calls,['MB','iTunes']);
  assert.deepEqual(result.downloads,['known-cover']);assert.deepEqual(result.imageBudgets,[12000]);
});

const {subtitle: structuredSubtitle} = require('./helpers/artwork_credit_match.cjs');
function subtitleMatch(foundArtist, foundTitle, wantedArtist='Shinedown', wantedTitle='Diamond Eyes') {
  return structuredSubtitle(foundArtist,foundTitle,wantedArtist,wantedTitle);
}

test('production title matching accepts Shinedown subtitle spelling and punctuation variants', () => {
  for (const title of ['Diamond Eyes (Boom-Lay Boom-Lay Boom)', 'Diamond Eyes (Boom‐Lay Boom‐Lay Boom)', 'Diamond Eyes (Boom-Lay...)']) {
    assert.equal(subtitleMatch('Shinedown', title), true, title);
  }
});
test('a standard store version after an optional subtitle is accepted only as a weak title match', () => {
  const match = title => subtitleMatch('ATC', title, 'ATC', 'Around the World');
  assert.equal(match('Around the World (La La La La La) [Radio Version]'), true);
  assert.equal(match('Around the World (La La La La La) (Radio Edit)'), true);
  for (const title of ['Around the World (La La La La La) [Live] [Radio Version]',
    'Around the World (La La Remix) [Radio Version]', 'Around the World (La La) [Extended Version]',
    'Around the World (La La) [Karaoke Version]', 'Around the World Part II [Radio Version]']) {
    assert.equal(match(title), false, title);
  }
});
test('live/demo/remix markers in later or nested groups, other artists and changed main titles stay rejected', () => {
  for (const title of ['Diamond Eyes (Boom-Lay Boom-Lay Boom) [Live from Washington State]',
    'Diamond Eyes (Boom (Live))', 'Diamond Eyes (Karaoke Version)', 'Diamond Eyes (Boom Remix)',
    'Diamond Eyes (Instrumental Demo 2003)', 'Diamond Eyes Theme', 'Diamond Eyes (Boom) Live', 'Diamond Eyes (Boom]']) {
    assert.equal(subtitleMatch('Shinedown', title), false, title);
  }
  assert.equal(subtitleMatch('Deftones', 'Diamond Eyes (Boom-Lay Boom-Lay Boom)'), false);
  assert.equal(subtitleMatch('Shinedown', 'Diamond Eyes (New)', 'Shinedown', 'Diamond Eyes (Old)'), false);
});
test('subtitle quality needs verified own-album evidence at every release provider', () => {
  const needsAlbum = new Function('quality', block(cpp, 'static bool artworkMatchNeedsVerifiedAlbum('));
  assert.equal(needsAlbum(1), true); assert.equal(needsAlbum(2), true);
  assert.equal(needsAlbum(3), false); assert.equal(needsAlbum(4), false);
  const kinds={Album:'Album',Single:'Single',ArtistCollection:'ArtistCollection',Unverified:'Unverified',Compilation:'Compilation'};
  const allows=new Function('AlbumArtworkKind','artworkMatchNeedsVerifiedAlbum','quality','kind',
    block(cpp,'static bool artworkMatchAllowsRelease(').replace(/AlbumArtworkKind::/g,'AlbumArtworkKind.')).bind(null,kinds,needsAlbum);
  for (const kind of Object.values(kinds)) assert.equal(allows(0, kind), false);
  for(const quality of [1,2]) for(const kind of Object.values(kinds))
    assert.equal(allows(quality,kind),kind==='Album',`${quality} / ${kind}`);
  assert.equal((cpp.match(/!artworkMatchAllowsRelease\([^)]*, (?:album\.)?kind\)/g)||[]).length,4);
  assert.match(cpp, /httpStatus\) \*httpStatus = response.status/);
});
