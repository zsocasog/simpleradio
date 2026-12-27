const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const read = file => fs.readFileSync(path.resolve(__dirname, '../..', file), 'utf8');
const js = read('data/ui.js');
const functions = js.slice(js.indexOf('  function splitPlayerCredit('), js.indexOf('  function buildPlayer('));
const caption = new Function(functions + '\nreturn playerCaption;')();

test('display-only guest credits preserve song versions and ordinary words', () => {
  const expected = {title:'Morning After Dark', artist:'Nelly Furtado', guest:'feat. Timbaland, Soshy'};
  for (const suffix of [' feat. Timbaland, Soshy', ' [Featuring Timbaland, Soshy]', ' (FT. Timbaland, Soshy)']) {
    assert.deepEqual(caption('Morning After Dark' + suffix, 'Nelly Furtado'), expected);
    assert.deepEqual(caption('Morning After Dark', 'Nelly Furtado' + suffix), expected);
  }
  for (const title of ["STAR WALKIN' (League of Legends Worlds Anthem)",'Stay With Me','Song (feat. Guest','Defeat Them','Song feat.']) {
    assert.deepEqual(caption(title,'Artist'), {title,artist:'Artist',guest:''});
  }
  for (const [title, main] of [['Song (feat. Artist) [Radio Edit]','Song [Radio Edit]'],
      ['Song ft. Artist - Acoustic Version','Song - Acoustic Version'], ['Stay With Me feat. Artist','Stay With Me']]) {
    assert.deepEqual(caption(title,'Band'),{title:main,artist:'Band',guest:'feat. Artist'});
  }
});

test('player title adjusts once at overflow and recovers at a wider size or a new track', () => {
  const h = {textContent:'Long Song', clientWidth:242, scrollHeight:150, style:{removeProperty(){delete this.fontSize;}}};
  const fit = new Function('id','getComputedStyle',functions + '\nreturn fitPlayerTitle;')(
    () => h, () => ({lineHeight:'50px', fontSize:'44px'}));
  fit(); assert.equal(h.style.fontSize, '37px');
  h.clientWidth=480; h.scrollHeight=100; fit(); assert.equal(h.style.fontSize, undefined);
  h.clientWidth=200; h.scrollHeight=500; fit(); assert.equal(h.style.fontSize, '37px');
  h.textContent='Song'; h.scrollHeight=50; fit(); assert.equal(h.style.fontSize, undefined);
  const css = read('data/ui.css');
  for (const rule of css.matchAll(/\.(player-metadata h1|player-artist|player-guest)\s*\{([^}]+)\}/g))
    assert.doesNotMatch(rule[2], /line-clamp|ellipsis|overflow:\s*hidden|nowrap/);
});

test('caption scrolling is confined to the active player and suspended under overlays and during slides', () => {
  const cpp = read('src/display/display.cpp');
  const body = cpp.match(/void Display::renderTextFooterFrame\(\) (\{[^]*?\n\})/)[1];
  const tick = body.indexOf('tickPlayerCaption(');
  assert.match(cpp,/static bool levelFeedbackActive\(\) \{[^]*?return footerVolume.active \|\| playerLight.motion.active/);
  for(const guard of ['levelFeedbackActive()','playerSlide.running','playerLayout.active()',
      'stationPickerActive','idleGuardBlanked','idleClockActive'])
    assert.ok(body.slice(0,tick).includes(guard), guard);
  assert.ok(tick >= 0 && tick < body.indexOf('playerLayout.position != 0'));
  assert.match(cpp, /captionScroll\[growth != 0\]\.restart\(now\)/);
  assert.match(cpp, /StationPickerPolicy::textOffset\(now - scroll.started, strip.travel, COMPACT_LCD\)/);
});
