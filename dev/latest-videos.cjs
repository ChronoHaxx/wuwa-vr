// Writes the owner's newest YouTube videos into the site: latest-videos.json and their covers as local
// files, so a visitor's browser never contacts YouTube for them. Runs just before each deploy (pages.yml).
//
//   node dev/latest-videos.cjs --out site            normal run
//   node dev/latest-videos.cjs --out site --prune    refresh the committed list, and remove unused covers
//   --strict               exit 1 when the list could not be updated (normally a warning and exit 0)
//   --only "word|word"     only videos whose title or description has one of these words
//
// On any trouble the files already in the folder stay exactly as they are. Node 20 or newer, no packages.
const fs = require('node:fs'), path = require('node:path');

const CHANNEL = 'UCS96-ntaLcVQo437H8zwweQ';
const CHANNEL_URL = 'https://www.youtube.com/@chronohax';
const FEED = 'https://www.youtube.com/feeds/videos.xml?';
// The channel's feed holds only the newest 15 entries, mostly Shorts, so older normal videos fall out of it.
// YouTube also has a list of only the normal videos (UULF...) and only the Shorts (UUSH...). These two are
// not documented; if they ever go away, the channel's feed and the previous list fill in.
const FEEDS = [`${FEED}channel_id=${CHANNEL}`, `${FEED}playlist_id=UULF${CHANNEL.slice(2)}`, `${FEED}playlist_id=UUSH${CHANNEL.slice(2)}`];
const GROUPS = {videos: {kind: 'video', most: 4}, shorts: {kind: 'short', most: 8}};
// Best first. Shorts: the upright cover, an upright still, then wide covers with the Short in the middle.
const COVERS = {
  video: ['maxresdefault', 'hq720', 'hqdefault'],
  short: ['oardefault', 'oar2', 'oar1', 'maxresdefault', 'frame0', 'hqdefault']
};
const COVER_MAX = 150 * 1024, COVER_MIN = 3000; // smaller is a black or missing picture
const ID = /^[\w-]{11}$/;

const decode = text => text.replace(/&(?:#x([0-9a-f]{1,6})|#(\d{1,7})|(amp|lt|gt|quot|apos));/gi, (all, hex, dec, name) => {
  if (name) return {amp: '&', lt: '<', gt: '>', quot: '"', apos: "'"}[name.toLowerCase()];
  const code = parseInt(hex || dec, hex ? 16 : 10);
  return code > 0 && code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff) ? String.fromCodePoint(code) : '';
});

// "[3.7 SPOILERS] A title #Shorts #gaming" becomes {title: "A title", spoiler: "3.7"}. Always plain text.
function cleanTitle(raw) {
  // Without control characters and the invisible marks that reverse the direction of text.
  const plain = raw.replace(/[\u0000-\u001f\u007f-\u009f\u200e\u200f\u202a-\u202e\u2066-\u2069]/g, ' ').replace(/\s+/g, ' ').trim();
  const tag = /^[[(]([^\])]*\bspoilers?\b[^\])]*)[\])]\s*/i.exec(plain);
  const rest = tag ? plain.slice(tag[0].length) : plain;
  const title = rest.replace(/(?:(?:^|\s+)#(?=[^\s#]*\p{L})[^\s#]+)+$/u, '').replace(/[\s|]+$/, '') || rest || plain;
  return {title: [...title].slice(0, 200).join(''), ...(tag ? {spoiler: /\d+\.\d+/.exec(tag[1])?.[0] || true} : {})};
}

function parseFeed(xml) {
  if (!/^\uFEFF?\s*(?:<\?xml[^>]*>\s*)?<feed[\s>]/.test(xml)) throw Error('the answer is not a feed');
  if (!/<\/feed>\s*$/.test(xml)) throw Error('the feed is cut off');
  const entries = [];
  for (const [, entry] of xml.matchAll(/<entry>([\s\S]*?)<\/entry>/g)) {
    const text = tag => decode(new RegExp(`<${tag}>([^<]*)</${tag}>`).exec(entry)?.[1] ?? '').trim();
    const id = text('yt:videoId'), date = Date.parse(text('published')), raw = text('title');
    const link = decode(/<link rel="alternate" href="([^"]*)"/.exec(entry)?.[1] ?? '');
    if (!ID.test(id) || !raw || Number.isNaN(date) || text('yt:channelId') !== CHANNEL || !link.includes(id)) continue;
    entries.push({id, ...cleanTitle(raw), published: new Date(date).toISOString(), kind: link.includes('/shorts/') ? 'short' : 'video',
      about: `${raw} ${text('media:description')}`});
  }
  if (!entries.length) throw Error('the feed has no usable videos');
  return entries;
}

// {type, width, height} of a complete JPEG or WebP picture, or null.
function picture(b) {
  if (b.length > 100 && b.readUInt16BE(0) === 0xffd8 && b.subarray(-64).includes(Buffer.from([0xff, 0xd9]))) {
    for (let i = 2; i + 9 < b.length && b[i] === 0xff;) {
      const marker = b[i + 1];
      if (marker >= 0xc0 && marker <= 0xcf && ![0xc4, 0xc8, 0xcc].includes(marker)) return {type: 'jpg', width: b.readUInt16BE(i + 7), height: b.readUInt16BE(i + 5)};
      i += 2 + b.readUInt16BE(i + 2);
    }
  } else if (b.length > 100 && b.toString('latin1', 0, 4) === 'RIFF' && b.toString('latin1', 8, 12) === 'WEBP' && b.readUInt32LE(4) + 8 <= b.length) {
    const form = b.toString('latin1', 12, 16);
    if (form === 'VP8 ') return {type: 'webp', width: b.readUInt16LE(26) & 0x3fff, height: b.readUInt16LE(28) & 0x3fff};
    if (form === 'VP8L') { const bits = b.readUInt32LE(21); return {type: 'webp', width: (bits & 0x3fff) + 1, height: (bits >>> 14 & 0x3fff) + 1}; }
    if (form === 'VP8X') return {type: 'webp', width: b.readUIntLE(24, 3) + 1, height: b.readUIntLE(27, 3) + 1};
  }
  return null;
}
const usable = bytes => { const p = picture(bytes); return p && p.width >= 200 && p.height >= 200 && bytes.length >= COVER_MIN ? p : null; };

async function update({out, only = '', prune = false, fetch = globalThis.fetch, log = console.log, now = () => new Date(),
  timeout = 10000, pause = 2000, limit = 100000}) {
  if (!out || !fs.existsSync(out)) throw Error(`there is no folder "${out ?? ''}" (give it with --out)`);
  const end = Date.now() + limit, jsonPath = path.join(out, 'latest-videos.json'), covers = path.join(out, 'media', 'latest');

  // A missing page (404) is an answer; everything else is tried again, within the time for the whole run.
  async function get(url, tries = 3) {
    for (let attempt = 1; ; attempt++) {
      const stop = new AbortController(), left = Math.min(timeout, end - Date.now());
      const timer = setTimeout(() => stop.abort(Error('no answer in time')), Math.max(left, 0));
      try {
        if (left <= 0) throw Error('out of time');
        const response = await fetch(url, {signal: stop.signal});
        if (response.ok) return Buffer.from(await response.arrayBuffer());
        const wrong = Error(`status ${response.status}`);
        wrong.missing = response.status === 404;
        throw wrong;
      } catch (error) {
        // YouTube's feeds sometimes answer 404 for a moment, so only a picture's 404 is final.
        if (attempt >= tries || end <= Date.now() || (error.missing && !url.startsWith(FEED))) throw error;
        await new Promise(done => setTimeout(done, pause * attempt));
      } finally { clearTimeout(timer); }
    }
  }

  const previous = {videos: [], shorts: []};
  try {
    const old = JSON.parse(fs.readFileSync(jsonPath, 'utf8'));
    for (const [name, {kind}] of Object.entries(GROUPS))
      previous[name] = old[name].filter(v => v?.kind === kind && ID.test(v.id) && typeof v.title === 'string' && v.title && !Number.isNaN(Date.parse(v.published)));
  } catch { /* no list yet, or not a readable one */ }

  const answers = await Promise.allSettled(FEEDS.map(async url => parseFeed((await get(url)).toString('utf8'))));
  const failed = answers.filter(a => a.status === 'rejected').map(a => a.reason.message);
  if (failed.length === FEEDS.length) throw Error(`no feed could be read: ${failed[0]}`);
  const words = only ? new RegExp(only, 'iu') : null;
  const found = [...new Map(answers.flatMap(a => a.value ?? []).map(v => [v.id, v])).values()].filter(v => !words || words.test(v.about));

  const lists = {}, notes = [];
  for (const [name, {kind, most}] of Object.entries(GROUPS)) {
    const list = found.filter(v => v.kind === kind);
    // With a feed missing the list could be short, so the previous one fills it up.
    if (failed.length || !list.length) list.push(...previous[name].filter(old => !found.some(v => v.id === old.id)));
    // A second upload of the same video, "(3D, no commentary)", is left out next to the first.
    const titles = new Set(list.map(v => v.title));
    lists[name] = list.filter(v => { const main = v.title.replace(/,? no commentary\b/i, ''); return main === v.title || !titles.has(main); })
      .sort((a, b) => Date.parse(b.published) - Date.parse(a.published)).slice(0, most);
  }
  if (failed.length) notes.push(`${failed.length} of ${FEEDS.length} feeds could not be read (${failed[0]}); the others and the previous list were used`);
  if (!lists.videos.length && !lists.shorts.length) throw Error('no videos are left to show');

  // All covers first, in memory: nothing is written until everything is there.
  async function cover({id, kind}) {
    let last = 'no usable picture';
    for (const name of COVERS[kind]) {
      // The same picture as WebP is smaller, for when the JPEG is over the limit.
      for (const url of [`https://i.ytimg.com/vi/${id}/${name}.jpg`, `https://i.ytimg.com/vi_webp/${id}/${name}.webp`]) {
        let bytes;
        try { bytes = await get(url, 2); } catch (error) { last = error.message; break; }
        const size = usable(bytes);
        if (!size) { last = `${name} is not a usable picture`; break; }
        if (bytes.length <= COVER_MAX) return {bytes, ...size};
        last = `${name} is too big`;
      }
    }
    for (const type of ['jpg', 'webp']) {
      try {
        const bytes = fs.readFileSync(path.join(covers, `${id}.${type}`)), size = usable(bytes);
        if (size) { notes.push(`the cover of ${id} could not be loaded (${last}); the one from before stays`); return {bytes, ...size}; }
      } catch { /* not there */ }
    }
    throw Error(`no cover for ${id}: ${last}`);
  }
  const files = new Map();
  const result = {updated: now().toISOString(), channel: CHANNEL_URL};
  for (const [name, list] of Object.entries(lists)) {
    result[name] = await Promise.all(list.map(async v => {
      const {bytes, type, width, height} = await cover(v);
      files.set(`${v.id}.${type}`, bytes);
      return {id: v.id, title: v.title, ...(v.spoiler ? {spoiler: v.spoiler} : {}), published: v.published, kind: v.kind, cover: `media/latest/${v.id}.${type}`, width, height};
    }));
  }

  // Each file is written beside its place and then renamed, the list last, so no half-written state is ever seen.
  fs.mkdirSync(covers, {recursive: true});
  const write = (file, data) => {
    const half = `${file}.${process.pid}.tmp`;
    try { fs.writeFileSync(half, data); fs.renameSync(half, file); } finally { fs.rmSync(half, {force: true}); }
  };
  for (const [name, bytes] of files) write(path.join(covers, name), bytes);
  write(jsonPath, JSON.stringify(result, null, 2) + '\n');
  // Not in a deploy: the list written into the page may still use an older cover.
  if (prune) for (const name of fs.readdirSync(covers)) if (/^[\w-]{11}\.(?:jpg|webp)$/.test(name) && !files.has(name)) fs.rmSync(path.join(covers, name));

  for (const name of Object.keys(GROUPS)) {
    log(`Newest ${name}: ${result[name].length}`);
    for (const v of result[name]) log(`  ${v.published.slice(0, 10)} ${v.id} ${JSON.stringify(v.title).replaceAll('##[', '# #[')}`);
  }
  return {result, notes};
}

async function main(args) {
  const strict = args.includes('--strict');
  const warn = text => console.log(`${process.env.GITHUB_ACTIONS ? '::warning title=Latest videos::' : 'Warning: '}${String(text).replaceAll('%', '%25').replace(/[\r\n]+/g, ' ')}`);
  let updated = false;
  try {
    const {values} = require('node:util').parseArgs({args, options: {out: {type: 'string'}, only: {type: 'string'}, prune: {type: 'boolean'}, strict: {type: 'boolean'}}});
    const {notes} = await update(values);
    updated = true;
    notes.forEach(warn);
  } catch (error) {
    warn(`the list of newest videos was not updated, the files already there stay: ${error?.message || error}`);
  }
  // pages.yml skips a timed deploy when nothing new could be read, so the live list never goes back to an older one.
  if (process.env.GITHUB_OUTPUT) try { fs.appendFileSync(process.env.GITHUB_OUTPUT, `updated=${updated}\n`); } catch { /* not on GitHub */ }
  process.exitCode = strict && !updated ? 1 : 0;
}

module.exports = {update, parseFeed, cleanTitle, picture, decode};
if (require.main === module) main(process.argv.slice(2));
