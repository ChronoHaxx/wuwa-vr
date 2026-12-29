// Offline checks for latest-videos.cjs and latest.js: node test-latest-videos.cjs
// Uses saved copies of the three feeds (test-data/, 29 Dec 2026) and a made-up internet; nothing is downloaded.
const fs = require('node:fs'), os = require('node:os'), path = require('node:path'), assert = require('node:assert/strict');
const {spawnSync} = require('node:child_process');
const near = name => [path.join(__dirname, name), path.join(__dirname, '../site', name)].find(fs.existsSync);
const {update, parseFeed, cleanTitle, picture} = require('./latest-videos.cjs'), latest = require(near('latest.js'));
const data = name => fs.readFileSync(path.join(__dirname, 'test-data', name), 'utf8');
const FEEDS = {channel: data('feed-channel.xml'), videos: data('feed-videos.xml'), shorts: data('feed-shorts.xml')};
const CHANNEL = 'UCS96-ntaLcVQo437H8zwweQ';

// The smallest thing with a real JPEG or WebP header of the given size.
function jpeg(width, height, bytes = 5000) {
  const b = Buffer.alloc(bytes, 1);
  Buffer.from([0xff, 0xd8, 0xff, 0xc0, 0, 17, 8]).copy(b);
  b.writeUInt16BE(height, 7); b.writeUInt16BE(width, 9); b.writeUInt16BE(0xffd9, bytes - 2);
  return b;
}
function webp(width, height, bytes = 5000) {
  const b = Buffer.alloc(bytes, 1);
  b.write('RIFF', 0, 'latin1'); b.writeUInt32LE(bytes - 8, 4); b.write('WEBPVP8 ', 8, 'latin1');
  b.writeUInt16LE(width, 26); b.writeUInt16LE(height, 28);
  return b;
}
const entry = ({id, title = 'A video', published = '2026-12-30T10:00:00+00:00', short = false, channel = CHANNEL}) =>
  `<entry><yt:videoId>${id}</yt:videoId><yt:channelId>${channel}</yt:channelId><title>${title}</title>` +
  `<link rel="alternate" href="https://www.youtube.com/${short ? 'shorts/' : 'watch?v='}${id}"/><published>${published}</published></entry>`;
const feed = (...entries) => `<?xml version="1.0" encoding="UTF-8"?>\n<feed xmlns="x">${entries.join('\n')}</feed>\n`;
const empty = feed(), html = '<!DOCTYPE html><html><body>Before you continue to YouTube</body></html>', cut = FEEDS.channel.slice(0, 9000);

// feeds: one text for all three, or {channel, videos, shorts}; an Error is thrown, a number is a status.
function internet({feeds = FEEDS, image = () => jpeg(1280, 720)} = {}) {
  const asked = [];
  const reply = body => {
    if (body instanceof Error) throw body;
    return typeof body === 'number' ? new Response('', {status: body}) : new Response(body, {status: 200});
  };
  const fetch = async (url, {signal}) => {
    asked.push(url);
    assert(/^https:\/\/(www\.youtube\.com\/feeds\/|i\.ytimg\.com\/vi)/.test(url), 'unexpected address ' + url);
    if (url.includes('/feeds/')) {
      const which = url.includes('channel_id') ? 'channel' : url.includes('=UULF') ? 'videos' : 'shorts';
      const body = feeds && typeof feeds === 'object' && !(feeds instanceof Error) ? feeds[which] : feeds;
      if (body === 'hang') return new Promise((_, fail) => signal.addEventListener('abort', () => fail(signal.reason)));
      return reply(body);
    }
    return reply(image(url));
  };
  return {fetch, asked};
}
const temporary = [];
function site(withList = true) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'latest-videos-'));
  temporary.push(dir);
  if (withList) {
    fs.mkdirSync(path.join(dir, 'media/latest'), {recursive: true});
    fs.writeFileSync(path.join(dir, 'media/latest/oldoldold01.jpg'), jpeg(1280, 720));
    fs.writeFileSync(path.join(dir, 'latest-videos.json'), JSON.stringify({updated: '2026-01-01T00:00:00Z', channel: 'x',
      videos: [{id: 'oldoldold01', title: 'The old one', published: '2026-01-01T00:00:00Z', kind: 'video', cover: 'media/latest/oldoldold01.jpg', width: 1280, height: 720}], shorts: []}));
  }
  return dir;
}
const snapshot = dir => fs.readdirSync(dir, {recursive: true, withFileTypes: true}).filter(f => f.isFile())
  .map(f => path.join(f.parentPath ?? f.path, f.name)).sort().map(f => [path.relative(dir, f), fs.readFileSync(f).toString('base64')]);
const run = (out, net, more = {}) => update({out, fetch: net.fetch, log: () => {}, pause: 1, timeout: 50, ...more});
async function kept(net, expected, more) {
  const dir = site(), before = snapshot(dir);
  await assert.rejects(run(dir, net, more), expected);
  assert.deepEqual(snapshot(dir), before, 'the files of before must stay exactly as they were');
}

const tests = {
  'saved feeds: newest first, 4 videos and 8 Shorts, covers on disk': async () => {
    const dir = site(false), net = internet(), {result, notes} = await run(dir, net);
    assert.deepEqual(result.videos.map(v => v.id), ['DqYi-y8VS6E', '3nn-Au5w9ds', 'QkO7uGlnqf4', 'PgdYiWAUSy0']);
    assert.equal(result.shorts.length, 8);
    assert.equal(result.shorts[0].id, 'ZnLd8jURLbw');
    for (const list of [result.videos, result.shorts]) assert.deepEqual(list.map(v => v.published), list.map(v => v.published).sort().reverse());
    assert.deepEqual(JSON.parse(fs.readFileSync(path.join(dir, 'latest-videos.json'), 'utf8')), result);
    for (const v of [...result.videos, ...result.shorts]) assert(fs.existsSync(path.join(dir, v.cover)), v.cover);
    assert.equal(snapshot(dir).length, 13, 'no half-written files are left');
    assert.deepEqual(notes, []);
    assert(!result.videos.some(v => /no commentary/.test(v.title)), 'the second upload without commentary is left out');
  },
  'a video that goes live later is first on the next run': async () => {
    const dir = site(false);
    await run(dir, internet());
    const later = FEEDS.channel.replace('<entry>', entry({id: 'newnewnew01', title: 'Just live'}) + '<entry>');
    const {result} = await run(dir, internet({feeds: {...FEEDS, channel: later}}));
    assert.equal(result.videos[0].id, 'newnewnew01');
    assert.equal(result.videos.length, 4);
  },
  'titles: hashtags, spoiler marks, entities, control characters': () => {
    assert.deepEqual(cleanTitle('[3.7 SPOILERS] Hsin: what I want most 🏮 #Shorts  #gaming #vr'), {title: 'Hsin: what I want most 🏮', spoiler: '3.7'});
    assert.deepEqual(cleanTitle('[Spoilers] The end'), {title: 'The end', spoiler: true});
    assert.deepEqual(cleanTitle('(4.0 story spoilers) The end | #vr'), {title: 'The end', spoiler: '4.0'});
    assert.deepEqual(cleanTitle('Try #2 of the jump #原神 #ゲーム'), {title: 'Try #2 of the jump'});
    assert.deepEqual(cleanTitle('We are #1'), {title: 'We are #1'});
    assert.deepEqual(cleanTitle('#shorts #vr'), {title: '#shorts #vr'});
    assert.deepEqual(cleanTitle('No spoilers in here'), {title: 'No spoilers in here'});
    assert.deepEqual(cleanTitle('a\u202Eb\u0000c\nd'), {title: 'a b c d'});
    assert.equal(cleanTitle('Family 👨‍👩‍👧 emoji').title, 'Family 👨‍👩‍👧 emoji');
  },
  'a title with script, quotes and emoji stays plain text everywhere': async () => {
    const nasty = '&lt;script&gt;alert(&quot;1&quot;)&lt;/script&gt; &amp;lt; it&#39;s 🍎', plain = '<script>alert("1")</script> &lt; it\'s 🍎';
    const {result} = await run(site(false), internet({feeds: feed(entry({id: 'nastynasty1', title: nasty}))}));
    assert.equal(result.videos[0].title, plain);
    const written = latest.render(result).videos;
    assert(!/<script/i.test(written) && written.includes('&lt;script&gt;alert(&quot;1&quot;)&lt;/script&gt; &amp;lt; it&#39;s 🍎'));
  },
  'entries with a bad id, date or another channel are skipped': () => {
    const good = entry({id: 'goodgood_-1', short: true});
    const list = parseFeed(feed(entry({id: '../../../x1'}), entry({id: 'short'}), entry({id: 'baddate0001', published: 'soon'}),
      entry({id: 'otherother1', channel: 'UCother'}), entry({id: 'notitle0001', title: ''}), good));
    assert.deepEqual(list.map(v => [v.id, v.kind]), [['goodgood_-1', 'short']]);
  },
  'empty feed: files stay': () => kept(internet({feeds: empty}), /no usable videos/),
  'HTML page instead of a feed: files stay': () => kept(internet({feeds: html}), /not a feed/),
  'cut-off feed: files stay': () => kept(internet({feeds: cut}), /cut off/),
  'error status and no network: files stay': async () => {
    await kept(internet({feeds: 500}), /status 500/);
    await kept(internet({feeds: 404}), /status 404/);
    await kept(internet({feeds: Error('getaddrinfo ENOTFOUND')}), /ENOTFOUND/);
  },
  'a feed that never answers: gives up in time, files stay': async () => {
    const start = Date.now();
    await kept(internet({feeds: 'hang'}), /no feed could be read: no answer in time/, {timeout: 40, limit: 200});
    assert(Date.now() - start < 2000);
  },
  'only one of the three feeds fails: the others and the old list are used': async () => {
    const {result, notes} = await run(site(), internet({feeds: {channel: FEEDS.channel, videos: 404, shorts: FEEDS.shorts}}));
    assert.deepEqual(result.videos.map(v => v.id), ['DqYi-y8VS6E', 'oldoldold01']);
    assert.equal(result.shorts.length, 8);
    assert.match(notes.join(), /1 of 3 feeds/);
  },
  'no normal video in any feed: the old one stays instead of an empty list': async () => {
    const {result} = await run(site(), internet({feeds: feed(entry({id: 'shortshort1', short: true}))}));
    assert.deepEqual([result.videos[0].id, result.shorts[0].id], ['oldoldold01', 'shortshort1']);
  },
  'a brief failure is tried again': async () => {
    let calls = 0;
    const net = internet(), fetch = (url, options) => url.includes('/feeds/') && calls++ < 3 ? Promise.resolve(new Response('', {status: 503})) : net.fetch(url, options);
    const {notes} = await run(site(false), {fetch});
    assert.deepEqual(notes, []);
  },
  'covers cannot be loaded: files stay, nothing half-written': async () => {
    await kept(internet({image: () => 404}), /no cover for/);
    await kept(internet({image: () => html}), /no cover for/);
    await kept(internet({image: url => url.includes('R7SXFkOYcoA') ? Error('reset') : jpeg(1280, 720)}), /no cover for R7SXFkOYcoA/);
  },
  'covers cannot be loaded but are there from before: they are used': async () => {
    const dir = site(false);
    await run(dir, internet());
    const {result, notes} = await run(dir, internet({image: () => 500}));
    assert.equal(result.videos.length + result.shorts.length, 12);
    assert.equal(notes.length, 12);
  },
  'cover choice: hqdefault as the last step, upright for Shorts, WebP when the JPEG is too big': async () => {
    const image = url => {
      if (url.includes('DqYi-y8VS6E')) return url.includes('hqdefault') ? jpeg(480, 360) : 404;
      if (url.includes('3nn-Au5w9ds')) return url.endsWith('.webp') ? webp(1280, 720) : jpeg(1280, 720, 300000);
      if (url.includes('ZnLd8jURLbw')) return url.includes('oar2') ? jpeg(1080, 1920) : 404;
      return url.includes('oardefault') ? jpeg(1080, 1920) : jpeg(1280, 720);
    };
    const {result} = await run(site(false), internet({image})), get = id => [...result.videos, ...result.shorts].find(v => v.id === id);
    const show = id => (({cover, width, height}) => [cover, width, height])(get(id));
    assert.deepEqual(show('DqYi-y8VS6E'), ['media/latest/DqYi-y8VS6E.jpg', 480, 360]);
    assert.deepEqual(show('3nn-Au5w9ds'), ['media/latest/3nn-Au5w9ds.webp', 1280, 720]);
    assert.deepEqual(show('ZnLd8jURLbw'), ['media/latest/ZnLd8jURLbw.jpg', 1080, 1920]);
    assert.equal(picture(jpeg(1280, 720).subarray(0, 4000)), null, 'a cut-off picture is not used');
  },
  'unused covers stay in a deploy and go with --prune': async () => {
    const dir = site(), old = path.join(dir, 'media/latest/oldoldold01.jpg');
    await run(dir, internet());
    assert(fs.existsSync(old));
    await run(dir, internet(), {prune: true});
    assert(!fs.existsSync(old));
  },
  '--only keeps videos about the given words': async () => {
    const mixed = feed(entry({id: 'othergame01', title: 'Another game'}), entry({id: 'thisgame001', title: 'WuWa in VR'}));
    const {result} = await run(site(false), internet({feeds: mixed}), {only: 'wuthering|wuwa'});
    assert.deepEqual([...result.videos, ...result.shorts].map(v => v.id), ['thisgame001']);
  },
  'command line: exit codes, warning and the answer for pages.yml': () => {
    const dir = site(false), stub = path.join(dir, 'stub.cjs'), answer = path.join(dir, 'answer');
    const start = (body, out, ...more) => {
      fs.writeFileSync(stub, `globalThis.fetch = async () => new Response(${JSON.stringify(body)}, {status: 200}); const wait = setTimeout; globalThis.setTimeout = (f, ms) => wait(f, ms / 100);`);
      fs.writeFileSync(answer, '');
      const {GITHUB_ACTIONS, ...env} = process.env;
      const {status, stdout} = spawnSync(process.execPath, ['--require', stub, path.join(__dirname, 'latest-videos.cjs'), '--out', out, ...more],
        {encoding: 'utf8', env: {...env, GITHUB_OUTPUT: answer}});
      return {status, stdout, answer: fs.readFileSync(answer, 'utf8').trim()};
    };
    const out = site(), before = snapshot(out);
    const plain = start(html, out), strict = start(html, out, '--strict');
    assert.equal(plain.status, 0);
    assert.match(plain.stdout, /^Warning: the list of newest videos was not updated.*not a feed/);
    assert.equal(plain.answer, 'updated=false');
    assert.equal(strict.status, 1);
    assert.deepEqual(snapshot(out), before);
    assert.equal(start(html, out, '--nonsense').status, 0);
    assert.equal(start(html, path.join(out, 'missing')).status, 0);
  },
  'render: links, notes, escaping, and wrong entries are dropped': () => {
    const v = {id: 'abcdefghij1', title: 'A "quoted" title', kind: 'short', cover: 'media/latest/abcdefghij1.jpg', width: 1080, height: 1920, spoiler: '3.7'};
    const out = latest.render({videos: [{...v, kind: 'video', spoiler: undefined}], shorts: [v]}, {base: '../'});
    assert(out.videos.includes('href="https://www.youtube.com/watch?v=abcdefghij1"') && !out.videos.includes('latest-note'));
    assert(out.shorts.includes('href="https://www.youtube.com/shorts/abcdefghij1"') && out.shorts.includes('>spoilers 3.7</span>'));
    assert(out.shorts.includes('src="../media/latest/abcdefghij1.jpg"') && out.shorts.includes('data-youtube-title="A &quot;quoted&quot; title"'));
    assert(latest.render({shorts: [v]}, {label: 'Achtung, Spoiler zu {version}'}).shorts.includes('Achtung, Spoiler zu 3.7'));
    for (const bad of [{id: 'x'}, {title: ''}, {title: 5}, {cover: 'https://i.ytimg.com/x.jpg'}, {cover: 'media/latest/../../x.jpg'}, {width: '1'}, {kind: 'video'}])
      assert.equal(latest.render({shorts: [{...v, ...bad}]}).shorts, '', JSON.stringify(bad));
    for (const nothing of [null, {}, {videos: 'x', shorts: 3}, []]) assert.deepEqual(latest.render(nothing), {videos: '', shorts: ''});
    assert(!/[\u2013\u2014]/.test(fs.readFileSync(near('latest.js'), 'utf8')));
  }
};

(async () => {
  let failed = 0;
  process.exitCode = 1; // until every test has really finished
  for (const [name, test] of Object.entries(tests)) {
    try { await test(); console.log('ok    ' + name); }
    catch (error) { failed++; console.log('FAIL  ' + name + '\n' + error.stack); }
  }
  for (const dir of temporary) fs.rmSync(dir, {recursive: true, force: true});
  console.log(`${Object.keys(tests).length - failed} of ${Object.keys(tests).length} passed`);
  process.exitCode = failed ? 1 : 0;
})();
