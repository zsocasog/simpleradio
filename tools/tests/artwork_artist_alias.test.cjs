const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const titlePolicy = require('./helpers/artwork_title_policy.cjs');
const cpp = fs.readFileSync(path.join(__dirname, '../../src/artwork/artwork_cache.cpp'), 'utf8');
const jsonHeader = fs.readFileSync(path.join(__dirname, '../../src/artwork/artwork_json.h'), 'utf8');
function block(marker) {
  const at = cpp.indexOf(marker); assert.ok(at >= 0, marker);
  const start = cpp.indexOf('{', at); let depth = 0;
  for (let i = start; i < cpp.length; ++i) {
    if (cpp[i] === '{') ++depth;
    if (cpp[i] === '}' && --depth === 0) return cpp.slice(start, i + 1);
  }
  throw new Error(marker);
}
function strings(code) {
  return code.replace(/\(\*verifiedAliases\)/g, 'verifiedAliases').replace(/\*verifiedAliases/g, 'verifiedAliases')
    .replace(/->/g, '.').replace(/\.length\(\)|\.size\(\)/g, '.length')
    .replace(/([\w.]+)\.empty\(\)/g, '($1.length === 0)')
    .replace(/\.c_str\(\)/g, '').replace(/\.push_back\(/g, '.push(')
    .replace(/static_cast<(?:int|unsigned)>\(([^)]+)\)/g, '$1')
    .replace(/\b(\w+)\.trim\(\);/g, '$1 = $1.trim();')
    .replace('value.replace(separator, ",");', 'value = value.split(separator).join(",");')
    .replace('value.replace(" + ", " & ");', 'value = value.split(" + ").join(" & ");')
    .replace('credit.remove(0, 4);', 'credit = credit.substring(4);')
    .replace(/auto (\w+) = \[&?\]\(([^)]*)\)/g, 'const $1 = ($2) =>')
    .replace(/std::vector<String>& |const String& |const String |String& |String |JsonArray |JsonObject /g, '')
    .replace(/\bconst (?:bool|int|size_t) /g, 'const ').replace(/\b(?:bool|int|size_t) /g, 'let ')
    .replace(/for \(const (\w+) : ([^)]+)\)/g, 'for (const $1 of $2)')
    .replace(/for \((\w+) : ([^)]+)\)/g, 'for (const $1 of $2)');
}
const {normalizeArtworkText, artistsMatch, exact:joinedExact, creditTitle:creditTitleMatch} = require('./helpers/artwork_credit_match.cjs');
const mbid = '408b2a33-d229-46a5-a361-0667bc616e34';
const fixture = { id: mbid, name: 'ATC', aliases: [
  { name: 'A Touch of Class', type: null }, { name: 'A.T.C', type: null },
  { name: 'Unrelated Band', type: 'Search hint' }
] };
const isCompilationArtist = value => ['various artists', 'various', 'v/a'].includes(value.toLowerCase());
const isMusicBrainzMbid = value => /^[\da-f]{8}(-[\da-f]{4}){3}-[\da-f]{12}$/i.test(value);
const aliasCode = strings(block('auto loadArtistAliases =')
  .replace(/AlbumArtworkProvider::/g, 'AlbumArtworkProvider.')
  .replace('ArtworkPhaseTrace phase("artist-alias-verification");', '')
  .replace('JsonDocument identity(doc.allocator());', 'const identity = {};')
  .replace('identity["id"].as<String>()', '(identity.id || "")')
  .replace('identity["aliases"].as<JsonArray>()', '(identity.aliases || [])')
  .replace(/&identity/g, 'identity')
  .replace(/\b(?:const )?String (\w+) =/g, 'let $1 =')
  .replace(/\bJsonArray (\w+) =/g, 'const $1 =')
  .replace(/(identity|alias)\["(\w+)"\] \| ""/g, '($1["$2"] || "")'));
function aliasHarness({ response = fixture, ok = true, deferred = false, ambiguous = false, id = mbid,
                        provider = 'iTunes', cancelled = false, expired = false } = {}) {
  const search = { artistMbid: id, artistAliases: [], artistIdentityAmbiguous: ambiguous, artistAliasLookupAttempted: false,
    musicBrainz: { canRequest: () => !deferred, retrying: () => false } };
  let calls = 0;
  const deps = { search, provider, AlbumArtworkProvider: { MusicBrainz: 'MB' }, artist: 'ATC', deadlineMs: 123,
    isMusicBrainzMbid, isCompilationArtist, artworkArtistsMatch: artistsMatch, normalizeArtworkText,
    cancelled: () => cancelled, deadlineReached: () => expired, albumArtTrace() {},
    addUniqueArtworkCandidate: (list, name) => { if (name && !list.includes(name)) list.push(name); },
    fetchMusicBrainz: (url, identity) => {
      ++calls; assert.ok(url.endsWith('/artist/' + mbid + '?fmt=json&inc=aliases'));
      Object.assign(identity, response); return ok;
    }
  };
  const load = new Function(...Object.keys(deps), aliasCode).bind(null, ...Object.values(deps));
  return { search, load, get calls() { return calls; } };
}
test('production artist matcher uses confirmed aliases and still requires every requested duet participant', () => {
  assert.equal(artistsMatch('A Touch of Class', 'ATC'), false);
  const aliases = ['atc', 'a touch of class'];
  assert.equal(artistsMatch('A Touch of Class', 'ATC', aliases), true);
  assert.equal(artistsMatch('A Touch of Class & Guest', 'ATC & Guest', aliases), true);
  assert.equal(artistsMatch('A Touch of Class', 'ATC & Guest', aliases), false);
  assert.equal(artistsMatch('The Weeknd', 'Tebay', aliases), false);
  assert.equal(artistsMatch('ATC Tribute', 'ATC', aliases), false);
  assert.equal(artistsMatch('Artist and Band', 'AB', ['ab', 'artist and band']), true);
  assert.equal(artistsMatch('Mariah Carey & Luther Vandross', 'Luther Vandross, Mariah Carey'), true);
});
test('production identity lookup keeps canonical and real aliases, excludes search hints, and runs once per song', () => {
  const h = aliasHarness(); h.load(); h.load();
  assert.equal(h.calls, 1);
  assert.deepEqual(h.search.artistAliases, ['atc', 'a touch of class', 'a t c']);
  assert.equal(artistsMatch('Unrelated Band', 'ATC', h.search.artistAliases), false);
});
test('missing proof, ambiguous identities, 503, cancellation and deadline skip the identity request', () => {
  for (const options of [{ id: '' }, { ambiguous: true }, { deferred: true }, { cancelled: true },
    { expired: true }, { provider: 'MB' }]) {
    const h = aliasHarness(options); h.load(); assert.equal(h.calls, 0, JSON.stringify(options));
    assert.deepEqual(h.search.artistAliases, []);
  }
});
test('failed or mismatched identity cannot turn another performer into the requested artist', () => {
  for (const options of [{ ok: false }, { response: { ...fixture, id: 'another-id' } },
    { response: { ...fixture, name: 'Other Artist', aliases: [] } },
    { response: { ...fixture, name: 'Various Artists' } },
    { response: { ...fixture, name: 'Other Artist', aliases: [{ name: 'ATC', type: 'Search hint' }] } }]) {
    const h = aliasHarness(options); h.load(); assert.deepEqual(h.search.artistAliases, []);
  }
});
test('aliases are bounded and long artist names do not expand the per-song storage', () => {
  const h = aliasHarness({ response: { ...fixture, aliases: [
    { name: 'x'.repeat(97), type: null }, ...Array.from({ length: 40 }, (_, i) => ({ name: 'Alias ' + i, type: null }))
  ] } });
  h.load(); assert.equal(h.search.artistAliases.length, 8);
  assert.ok(h.search.artistAliases.every(name => name.length <= 96));
});
test('production track matching consults identity only for a matching title and then reuses the proof', () => {
  const h = aliasHarness();
  const fullTitle = 'Around the World (La La La La La) [Radio Version]';
  const titleQuality = (artist, title, aliases=null) => artistsMatch(artist, 'ATC', aliases) && title === fullTitle ? 1 : 0;
  const match = new Function('search', 'artworkArtistsMatch', 'titleQuality', 'loadArtistAliases',
    'albumArtTrace', 'artist', 'lookupTitle', 'parse', 'foundArtist', 'foundTitle',
    strings(block('auto matchQuality =')).replaceAll('&search.artistAliases', 'search.artistAliases').replace('ArtworkTrackParts::parse','parse'))
    .bind(null, h.search, artistsMatch, titleQuality, h.load, () => {}, 'ATC', fullTitle, require('./helpers/artwork_track_parts.cjs').parse);
  assert.equal(match('A Touch of Class', 'Another Song'), 0); assert.equal(h.calls, 0);
  assert.equal(match('A Touch of Class', fullTitle), 1); assert.equal(h.calls, 1);
  assert.equal(match('A Touch of Class', fullTitle), 1); assert.equal(h.calls, 1);
  assert.equal(match('Unrelated Band', fullTitle), 0);
  assert.equal(match('ATC Tribute', fullTitle), 0);
});

test('feature titles remain eligible for alias proof but acceptance rechecks the real guest',()=>{
  const h=aliasHarness();
  const wanted='Song feat. Guest';
  const {exact,query}=require('./helpers/artwork_credit_match.cjs');
  const parse=require('./helpers/artwork_track_parts.cjs').parse;
  const quality=(artist,title,aliases=null)=>exact(artist,title,'ATC',wanted,false,false,aliases)?4:0;
  const code=strings(block('auto matchQuality =')).replaceAll('&search.artistAliases','search.artistAliases').replace('ArtworkTrackParts::parse','parse');
  const match=new Function('search','artworkArtistsMatch','titleQuality','loadArtistAliases','albumArtTrace','artist','lookupTitle','parse','normalizeArtworkText','albumTitleForSearch','foundArtist','foundTitle',code)
    .bind(null,h.search,artistsMatch,quality,h.load,()=>{},'ATC',wanted,parse,normalizeArtworkText,query);
  assert.equal(match('A Touch of Class & Guest','Unrelated Song'),0);assert.equal(h.calls,0);
  assert.equal(match('A Touch of Class & Guest','Song'),4);assert.equal(h.calls,1);
  assert.equal(match('A Touch of Class & Wrong Guest','Song'),0);assert.equal(h.calls,1);
});
test('identity proof comes from a matching credit and conflicting IDs disable alias expansion', () => {
  const code = strings(block('auto rememberArtistIdentity =')
    .replace(/\bconst String (\w+) =/g, 'const $1 =')
    .replace(/credit\["artist"\]\["id"\] \| ""/g, '(credit.artist.id || "")')
    .replace(/credit\["artist"\]\["name"\] \| ""/g, '(credit.artist.name || "")')
    .replace(/credit\["name"\] \| ""/g, '(credit.name || "")')
    .replace('search.artistAliases.clear();', 'search.artistAliases.length = 0;'));
  const search = { artistMbid: '', artistIdentityAmbiguous: false, artistAliases: [] };
  const remember = new Function('search', 'artist', 'artworkArtistsMatch', 'isMusicBrainzMbid', 'albumArtTrace', 'credits', code)
    .bind(null, search, 'ATC', artistsMatch, isMusicBrainzMbid, () => {});
  remember([{ name: 'Other Artist', artist: { id: mbid, name: 'Other Artist' } }]);
  assert.equal(search.artistMbid, '');
  remember([{ name: 'ATC', artist: { id: mbid, name: 'ATC' } }]);
  assert.equal(search.artistMbid, mbid);
  remember([{ name: 'ATC', artist: { id: '11111111-2222-3333-4444-555555555555', name: 'ATC' } }]);
  assert.equal(search.artistMbid, ''); assert.equal(search.artistIdentityAmbiguous, true);
  remember([{ name: 'ATC', artist: { id: mbid, name: 'ATC' } }]);
  assert.equal(search.artistMbid, '');
});
test('MusicBrainz JSON filtering retains the same-ID alias evidence without unrelated artist metadata', () => {
  const schema = JSON.parse(jsonHeader.match(/R"json\(([\s\S]*?)\)json"/)[1]);
  assert.equal(schema.id, true); assert.equal(schema.name, true);
  assert.deepEqual(schema.aliases, [{ name: true, type: true }]);
  assert.equal(schema.recordings[0]['artist-credit'], true);
  assert.equal('relations' in schema, false);
});

test('Mike and the duplicated The matches the +, & and and credits from every provider', () => {
  const names = ['Mike and the The Mechanics', 'Mike + the Mechanics', 'Mike & the Mechanics', 'Mike and the Mechanics'];
  for (const found of names) for (const wanted of names) {
    assert.equal(artistsMatch(found, wanted), true, `${found} / ${wanted}`);
  }
});

test('joiner normalization still requires all duet members and rejects tribute or karaoke artists', () => {
  for (const found of ['Mike + the Mechanics + Paul Carrack', 'Machine Mouse', 'White Knight Instrumental',
    'Ameritz Karaoke Band', 'Pop Music Workshop', 'Mike + the Mechanics Tribute']) {
    assert.equal(artistsMatch(found, 'Mike and the The Mechanics'), false, found);
  }
  assert.equal(artistsMatch('Simon + Garfunkel', 'Simon & Garfunkel'), true);
  assert.equal(artistsMatch('Simon + Garfunkel', 'Simon & Paul Simon'), false);
});

test('actual repeated band names and non-standalone plus signs are not rewritten as metadata mistakes', () => {
  assert.equal(artistsMatch('The The', 'The The'), true);
  assert.equal(artistsMatch('The The', 'The'), false);
  assert.equal(artistsMatch('Duran Duran', 'Duran'), false);
  assert.equal(artistsMatch('Johnny Marr & The The', 'Johnny Marr and The The'), true);
  assert.equal(artistsMatch('R+R', 'R & R'), false);
  assert.equal(artistsMatch('+44', '+44'), true);
});

test('compact plus is an alternative spelling only with the complete matching artist name', () => {
  const song = 'Gonna Make You Sweat (Everybody Dance Now)';
  const artist = 'C+C Music Factory';
  for (const other of ['C & C Music Factory', 'C&C Music Factory', 'C + C Music Factory', 'c and c music factory']) {
    assert.equal(artistsMatch(artist, other), true, other);
    assert.equal(artistsMatch(other, artist), true, other);
    assert.equal(joinedExact(artist, song, other, song), true, other);
    assert.equal(joinedExact(artist, song + ' [feat. Freedom Williams]', other, song), true, other);
    assert.equal(joinedExact(artist, song + ' [Radio Mix]', other, song), false);
    assert.equal(joinedExact(artist, song + ' (Live)', other, song), false);
    assert.equal(joinedExact(artist, song + ' [feat. Another Singer]', other, song + ' feat. Freedom Williams'), false);
  }
  for (const other of ['C', 'C Music Factory', 'C & C Tribute', 'C & C Music Factory Tribute',
      'C & D Music Factory', 'C & C Music Factory & Guest', 'D & C Music Factory']) {
    assert.equal(artistsMatch(artist, other), false, other);
    assert.equal(artistsMatch(other, artist), false, other);
  }
  assert.equal(artistsMatch('Simon+Garfunkel', 'Simon & Garfunkel'), true);
  assert.equal(artistsMatch('C++ Orchestra', 'C & Orchestra'), false);
  assert.equal(artistsMatch('Band+44', 'Band & 44'), false);
  assert.equal(joinedExact('+44', 'When Your Heart Stops Beating', '+44', 'When Your Heart Stops Beating'), true);
});

test('same-ID aliases remain available when the canonical name itself has a plus credit', () => {
  const aliases = ['abc', 'a b'];
  assert.equal(artistsMatch('A + B', 'ABC', aliases), true);
  assert.equal(artistsMatch('A + B', 'ABC'), false);
  assert.equal(artistsMatch('A + B Tribute', 'ABC', aliases), false);
});

test('loaded aliases cannot turn a matching corrected Mike credit into a mismatch', () => {
  assert.equal(artistsMatch('Mike + The Mechanics', 'Mike and the The Mechanics', ['mike the mechanics']), true);
});

test('the supplied Mike track is accepted while acoustic, cover and numbered remaster recordings remain rejected', () => {
  const wanted = 'Mike and the The Mechanics', title = 'Another Cup Of Coffee';
  for (const artist of ['Mike & the Mechanics', 'Mike + The Mechanics']) {
    assert.equal(joinedExact(artist, 'Another Cup of Coffee', wanted, title, false, false), true);
    for (const suffix of [' (Acoustic)', ' (acoustic version)', ' (2005 Remaster)', ' (Live)', ' (Remix)', ' (Karaoke Version)']) {
      assert.equal(joinedExact(artist, title + suffix, wanted, title, false, false), false, suffix);
    }
  }
  assert.equal(joinedExact('Machine Mouse', title + ' (Mike and the Mechanics Cover)', wanted, title, false, false), false);
  assert.equal(joinedExact('Mike + The Mechanics', 'Poor Boy Down', wanted, title, false, false), false);
});

test('Ofenbach vs. and versus credits accept the original single and still require requested participants', () => {
  for (const found of ['Ofenbach vs. Nick Waterhouse', 'Ofenbach versus Nick Waterhouse', 'Ofenbach & Nick Waterhouse']) {
    assert.equal(artistsMatch(found, 'Ofenbach'), true);
    assert.equal(artistsMatch(found, 'Ofenbach feat. Nick Waterhouse'), true);
    assert.equal(joinedExact(found, 'Katchi', 'Ofenbach', 'Katchi feat. Nick Waterhouse', false, false), true);
    assert.equal(artistsMatch(found, 'Ofenbach & Another Guest'), false);
  }
  assert.equal(artistsMatch('Nick Waterhouse', 'Ofenbach'), false);
  assert.equal(artistsMatch('Ofenbach Tribute', 'Ofenbach'), false);
  assert.equal(joinedExact('Ofenbach & Nick Waterhouse', 'Katchi feat Nick Waterhouse Remix', 'Ofenbach', 'Katchi', false, false), false);
  assert.equal(joinedExact('Ofenbach & Nick Waterhouse', 'Katchi feat Nick Waterhouse Radio Edit', 'Ofenbach', 'Katchi', false, false), true);
});

test('the iTunes Katchi artist-credit title is a strong match while wrong guests, remixes and covers are rejected', () => {
  const found = 'Ofenbach & Nick Waterhouse', wanted = 'Ofenbach', title = 'Katchi feat. Nick Waterhouse';
  assert.equal(creditTitleMatch(found, 'Katchi (Ofenbach vs. Nick Waterhouse)', wanted, title), true);
  for (const suffix of ['Remix', 'Live', 'Acoustic', '2017 Remaster', 'Karaoke', 'Extended Mix']) {
    assert.equal(creditTitleMatch(found, 'Katchi (Ofenbach vs. Nick Waterhouse ' + suffix + ')', wanted, title), false);
    assert.equal(creditTitleMatch(found, 'Katchi (Ofenbach vs. Nick Waterhouse)', wanted, title + ' ' + suffix), false);
  }
  assert.equal(creditTitleMatch(found, 'Katchi (Ofenbach vs. Nick Waterhouse)', wanted, 'Katchi feat. Another Guest'), false);
  assert.equal(creditTitleMatch('James Major', 'Katchi (Ofenbach vs. Nick Waterhouse)', wanted, title), false);
  assert.equal(creditTitleMatch(found, 'Different Song (Ofenbach vs. Nick Waterhouse)', wanted, title), false);
});
