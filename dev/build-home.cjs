// Original site tooling, MIT. Builds the home page in ten languages, the
// language index and the capture guide from dev/i18n/home/<code>.json, then
// refreshes the shared header/footer and metadata on the other public pages.
// Node standard library only: node dev/build-home.cjs
const fs = require('node:fs'), path = require('node:path'), assert = require('node:assert/strict');
const L = require('./site-layout.cjs'), {report} = require('./site-report.cjs'), latest = require('../site/latest.js');
const esc = L.escape, root = path.resolve(__dirname, '..'), site = path.join(root, 'site');
const status = L.status(), codes = L.languages.map(([code]) => code);
const releaseUrl = `${L.repo}/releases/tag/${status.tag}`, asset = name => `${L.repo}/releases/download/${status.tag}/${name}`;
const baseUrl = 'https://chronohaxx.github.io/wuwa-vr/';
const fill = (text, values = {}) => text.replace(/\{(\w+)\}/g, (match, key) => key in values ? values[key] : match);
const vars = {app: status.appVersion, game: status.game, previous: status.previousTag.replace(/^beta-/, '').replace(/-/g, '.')};
// The newest videos (dev/latest-videos.cjs writes the list; site/latest.js refreshes it in the browser).
const newest = JSON.parse(fs.readFileSync(path.join(site, 'latest-videos.json'), 'utf8'));
const channel = 'https://www.youtube.com/@chronohax';
// The footage under the hero, in the order of the captions in inside.clips: [file, place on the page, width, height].
const clips = [['place-lily', 'p-full', 1920, 1080], ['place-anna', 'p-left', 1024, 576], ['place-hsin', 'p-tall', 900, 1124], ['place-swordflight', 'p-right', 1600, 900], ['place-bridge', 'p-left2', 1600, 900]];
// Each language's own player guide (dev/build-guide.cjs).
const guide = (code, prefix) => code === 'en' ? `${prefix}guide.html` : `${prefix}l/${code}-guide.html`;

// Every locale must have exactly the English shape, as text (never markup).
function load(code) {
  const home = JSON.parse(fs.readFileSync(path.join(__dirname, 'i18n/home', code + '.json'), 'utf8'));
  const strings = require(path.join(site, 'languages', code + '.js'));
  return {code, dir: L.rtl(code) ? 'rtl' : 'ltr', name: L.languages.find(([c]) => c === code)[1], ...home, strings};
}
function shape(value, reference, where) {
  if (Array.isArray(reference)) {
    assert(Array.isArray(value) && value.length === reference.length, 'Wrong list length: ' + where);
    reference.forEach((item, i) => shape(value[i], item, `${where}[${i}]`));
  } else if (reference && typeof reference === 'object') {
    assert.deepEqual(Object.keys(value || {}).sort(), Object.keys(reference).sort(), 'Wrong keys: ' + where);
    for (const key of Object.keys(reference)) shape(value[key], reference[key], `${where}.${key}`);
  } else {
    assert.equal(typeof value, 'string', 'Not text: ' + where);
    assert(!/[<>]/.test(value), 'Markup in translation: ' + where);
  }
}
const locales = codes.map(load), en = locales[0];
const copy = ({strings, code, dir, name, ...text}) => text;
for (const t of locales) shape(copy(t), copy(en), t.code);

const kbd = combo => `<bdi dir="ltr">${combo.split(' + ').map(k => `<kbd>${esc(k)}</kbd>`).join(' + ')}</bdi>`;
const imageSize = file => { const b = fs.readFileSync(path.join(site, file)); assert.equal(b.toString('ascii', 0, 4), 'RIFF', file);
  // VP8L/VP8/VP8X headers; ffmpeg's libwebp output is VP8 or VP8X.
  const kind = b.toString('ascii', 12, 16);
  if (kind === 'VP8X') return {width: 1 + b.readUIntLE(24, 3), height: 1 + b.readUIntLE(27, 3)};
  if (kind === 'VP8 ') return {width: b.readUInt16LE(26) & 0x3fff, height: b.readUInt16LE(28) & 0x3fff};
  if (kind === 'VP8L') { const bits = b.readUInt32LE(21); return {width: 1 + (bits & 0x3fff), height: 1 + ((bits >> 14) & 0x3fff)}; }
  throw Error('Unknown WebP: ' + file); };

function alternates() {
  return codes.map(code => `<link rel="alternate" hreflang="${code}" href="${code === 'en' ? baseUrl : `${baseUrl}l/${code}.html`}">`).join('') +
    `<link rel="alternate" hreflang="x-default" href="${baseUrl}">`;
}
function home(t, prefix) {
  const english = t.english, toEnglish = label => esc(label) + (english ? `<span class="en-note">${esc(english)}</span>` : '');
  const languageHref = code => code === 'en' ? `${prefix}index.html` : `${prefix}l/${code}.html`;
  const labels = t.chrome, book = guide(t.code, prefix), tell = feedbackPage(t.code, prefix), risk = prefix + 'risk.html';
  const links = [['#watch', t.nav.videos], ['#start', t.nav.start], ['#faq', t.nav.questions], [book, t.nav.guide]];
  const download = `<a class="button primary big" href="${asset(status.installer)}">${esc(t.hero.download)}</a>`;
  const suggest = t.code === 'en' ? `<p class="language-suggest" id="language-suggest" hidden data-options="${esc(JSON.stringify(Object.fromEntries(locales.filter(l => l.code !== 'en').map(l => [l.code, [l.chrome.suggest, `l/${l.code}.html`]]))))}"></p>` : '';
  // The hero is a window into the headset picture, which is larger than the window: the pointer looks around in it (site/home.js).
  const hero = `<section class="look" id="look" aria-label="${esc(t.hero.film)}"><div class="world" id="world" dir="ltr"><video id="world-video" muted loop playsinline preload="none" poster="${prefix}media/hero.webp" width="2048" height="2048" aria-hidden="true" tabindex="-1" data-clip="${prefix}media/hero" data-small="${prefix}media/hero-small.mp4" data-poster="${prefix}media/hero-small.webp"></video></div>
<div class="hello">${suggest}<h1>${esc(t.hero.title)}</h1><p class="lede">${esc(t.hero.lede)}</p><div id="release-download">${download}</div>
<p class="fine">${esc(fill(t.hero.fine, vars))} <a href="${risk}" hreflang="en">${toEnglish(t.risk.link)}</a></p></div>
<div class="finder" id="finder" aria-hidden="true"><span class="finder-hint" data-touch="${esc(t.hero.touch)}">${esc(t.hero.mouse)}</span><span class="finder-map" dir="ltr"><i></i></span></div>
<button class="film-pause" id="film-pause" type="button" hidden data-play="${esc(t.hero.play)}" data-pause="${esc(t.hero.pause)}">${esc(t.hero.pause)}</button></section>`;
  assert.equal(t.inside.clips.length, clips.length, 'One caption for each clip: ' + t.code);
  const inside = `<section class="places" id="inside" aria-labelledby="inside-title"><div class="intro"><h2 id="inside-title">${esc(t.inside.title)}</h2><p>${esc(t.inside.text)}</p></div>
${clips.map(([file, place, width, height], i) => `<figure class="${place}"><video muted loop playsinline preload="none" poster="${prefix}media/${file}.webp" width="${width}" height="${height}" data-clip="${prefix}media/${file}" aria-label="${esc(t.inside.clips[i])}"></video><figcaption>${esc(t.inside.clips[i])}</figcaption></figure>`).join('\n')}</section>`;
  const cards = latest.render(newest, {base: prefix, label: t.videos.spoilers}), list = name => `data-latest="${name}" data-spoiler-label="${esc(t.videos.spoilers)}"`;
  const videos = `<section class="videos" id="watch" aria-labelledby="watch-title"><div class="intro"><h2 id="watch-title">${esc(t.videos.title)}</h2><p>${esc(t.videos.text)}</p></div>
<ul class="long" ${list('videos')}>${cards.videos}</ul>
<ul class="shorts" ${list('shorts')} tabindex="0" aria-label="${esc(t.videos.shorts)}">${cards.shorts}</ul>
<p class="more"><a href="${channel}" rel="noopener noreferrer">${esc(t.videos.all)}</a></p></section>`;
  const shot = `media/launcher/${t.code}-ready.webp`, size = imageSize(shot);
  const start = `<section class="start" id="start" aria-labelledby="start-title"><div class="start-copy"><h2 id="start-title">${esc(t.start.title)}</h2>
<ol class="launcher-steps">${t.start.steps.map(step => `<li><h3>${esc(step.name)}</h3><p>${esc(step.text)}</p></li>`).join('')}</ol><p>${esc(t.start.need)}</p>${download}
<details class="other-downloads"><summary>${esc(t.start.other)}</summary><p><a href="${asset('WuWa-VR-Launcher.zip')}">${esc(t.hero.portable)}</a><a href="${releaseUrl}">${esc(t.hero.notes)}</a><a href="${L.repo}/releases/tag/${status.previousTag}">${esc(fill(t.hero.previous, vars))}</a></p></details></div>
<figure class="app-shot"><img src="${prefix}${shot}" width="${size.width}" height="${size.height}" loading="lazy" decoding="async" alt="${esc(t.start.shot)}"><figcaption>${esc(t.start.caption)}</figcaption></figure></section>`;
  const combos = [`${kbd('L3')} ${esc(t.first.held)}`, kbd('L3 + View'), kbd('L3 + R3')];
  const first = `<section class="side first" id="controls" aria-labelledby="controls-title"><h2 id="controls-title">${esc(t.first.title)}</h2><div><dl>${combos.map((combo, i) => `<div><dt>${combo}</dt><dd>${esc(t.first.items[i])}</dd></div>`).join('')}</dl>
<p>${esc(t.first.sticks)} <a href="${book}#controls">${esc(t.first.all)}</a></p></div></section>`;
  // Answers may end in links; their pages, by question. "What doesn't work yet?" comes from the known limits.
  const more = {0: [[risk, true]], 5: [[book + '#recovery'], [tell]]};
  const answer = ({q, a, links: names}, i) => { assert.equal(names.length, (more[i] || []).length, `Links of question ${i + 1}: ${t.code}`);
    return `<details><summary>${esc(q)}</summary><p>${esc(fill(a, vars))}${names.map((name, n) => ` <a href="${more[i][n][0]}"${more[i][n][1] ? ' hreflang="en"' : ''}>${more[i][n][1] ? toEnglish(name) : esc(name)}</a>`).join('')}</p></details>`; };
  const questions = t.faq.items.map(answer);
  questions.splice(questions.length - 1, 0, `<details id="limits"><summary>${esc(t.limits.title)}</summary><ul>${t.limits.items.map(item => `<li>${esc(item)}</li>`).join('')}</ul><p><a href="${book}#recovery">${esc(t.limits.recovery)}</a></p></details>`);
  const faq = `<section class="side questions" id="faq" aria-labelledby="faq-title"><h2 id="faq-title">${esc(t.faq.title)}</h2><div class="faq">${questions.join('\n')}</div></section>`;
  const thanks = `<section class="side thanks" id="credits" aria-labelledby="credits-title"><h2 id="credits-title">${esc(t.thanks.title)}</h2><div><p>${esc(t.thanks.text)}</p><p class="link-row"><a href="${prefix}credits.html" hreflang="en">${toEnglish(t.thanks.credits)}</a><a href="${L.repo}">${esc(t.thanks.code)}</a><a href="${prefix}support.html" hreflang="en">${esc(t.thanks.support)}</a></p></div></section>`;
  const body = `<a class="skip" href="#main">${esc(labels.skip)}</a>${L.header({lang: t.code, prefix, labels, links, languageHref, overlay: true})}<main id="main" class="home" data-home="${t.code}">${hero}\n${inside}\n${videos}\n${start}\n${first}\n${faq}\n${thanks}</main>${L.footer({prefix, labels, lang: t.code})}`;
  const extra = `<link rel="stylesheet" href="${prefix}home.css"><link rel="preload" as="image" href="${prefix}media/hero.webp" media="(min-width:761px)"><link rel="preload" as="image" href="${prefix}media/hero-small.webp" media="(max-width:760px)"><script src="${prefix}home.js" defer></script><script src="${prefix}latest.js" defer></script>`;
  return `<!doctype html><html lang="${t.code}" dir="${t.dir}">${L.head({lang: t.code, title: t.meta.title, description: t.meta.description, prefix, theme: '#10292f', extra: extra + alternates()})}<body class="is-home">${body}</body></html>\n`;
}
// The feedback form in each language: feedback.html (English, dev/build-community.cjs) and l/<code>-feedback.html.
const feedbackPage = (code, prefix) => code === 'en' ? `${prefix}feedback.html` : `${prefix}l/${code}-feedback.html`;
function feedback(t) {
  const prefix = '../', s = t.strings, labels = t.chrome;
  const current = feedbackPage(t.code, prefix), links = [[`${prefix}l/${t.code}.html`, labels.home], [guide(t.code, prefix), labels.guide], [prefix + 'record.html', labels.capture], [current, labels.feedback]];
  const body = `<a class="skip" href="#main">${esc(labels.skip)}</a>${L.header({lang: t.code, prefix, labels, links, current, languageHref: code => feedbackPage(code, prefix)})}<main class="wrap page" id="main"><h1>${esc(s.feedback)}</h1><section id="feedback">${report(s)}</section></main>${L.footer({prefix, labels, lang: t.code})}`;
  return `<!doctype html><html lang="${t.code}" dir="${t.dir}">${L.head({lang: t.code, title: `${s.feedback} — WuWa VR`, description: t.meta.description, prefix})}<body>${body}</body></html>\n`;
}
// What the site counts and the opt-out switch (docs/TRACKING-PLAN.md): privacy.html and l/<code>-privacy.html.
const privacyPage = (code, prefix) => code === 'en' ? `${prefix}privacy.html` : `${prefix}l/${code}-privacy.html`;
function privacy(t) {
  const prefix = t.code === 'en' ? '' : '../', p = t.privacy, labels = t.chrome;
  const links = [[t.code === 'en' ? 'index.html' : `${prefix}l/${t.code}.html`, labels.home], [guide(t.code, prefix), labels.guide],
    [prefix + 'record.html', labels.capture], [feedbackPage(t.code, prefix), labels.feedback]];
  const part = (id, title, text) => `<section id="${id}"><h2>${esc(title)}</h2><p>${esc(text)}</p>`;
  const body = `<a class="skip" href="#main">${esc(labels.skip)}</a>${L.header({lang: t.code, prefix, labels, links, current: privacyPage(t.code, prefix), languageHref: code => privacyPage(code, prefix)})}` +
    `<main class="wrap page" id="main"><h1>${esc(p.title)}</h1><p class="intro">${esc(p.intro)}</p><div class="guide-content">` +
    `${part('counted', p.countedTitle, p.counted)}</section>${part('how', p.howTitle, p.how)}</section>${part('never', p.notDoneTitle, p.notDone)}</section>` +
    `${part('choice', p.choiceTitle, p.choice)}<p class="opt-out"><button id="analytics-switch" class="button" type="button" hidden aria-pressed="false" data-off="${esc(p.switchOff)}" data-on="${esc(p.switchOn)}">${esc(p.switchOff)}</button> ` +
    `<span id="analytics-state" role="status" hidden data-on="${esc(p.stateOn)}" data-off="${esc(p.stateOff)}" data-signal="${esc(p.stateSignal)}"></span></p><noscript><p class="small">${esc(p.noScript)}</p></noscript></section>` +
    `${part('downloads', p.downloadsTitle, p.downloads)}</section>${part('app', p.appTitle, p.app)}</section>${part('stored', p.storedTitle, p.stored)}</section>${part('other-sites', p.otherTitle, p.other)}</section>` +
    `<p>${esc(p.questions)} <a href="${L.repo}/issues">${esc(p.issueLink)}</a></p></div></main>${L.footer({prefix, labels, lang: t.code})}`;
  return `<!doctype html><html lang="${t.code}" dir="${t.dir}">${L.head({lang: t.code, title: `${p.title} — WuWa VR`, description: p.description, prefix})}<body>${body}</body></html>\n`;
}
function languagesPage() {
  const t = en.languagesPage;
  const cards = locales.map(l => `<a class="language-card" href="${l.code === 'en' ? 'index.html' : `l/${l.code}.html`}" lang="${l.code}" hreflang="${l.code}" dir="${l.dir}" data-language="${l.code}"><strong>${esc(l.name)}</strong><span>${esc(l.hero.title)}</span></a>`).join('');
  return L.shell(t.title, t.intro, `<h1>${esc(t.title)}</h1><p class="intro">${esc(t.intro)}</p><div class="language-grid">${cards}</div><p><a href="feedback.html?kind=language">${esc(t.request)}</a></p>`);
}
// English capture guide for first-person showcase footage.
function recordPage() {
  const step = (n, title, body) => `<section id="${['before', 'first-person', 'clean', 'sharper', 'record', 'export'][n]}"><h2>${title}</h2>${body}</section>`;
  const body = `<h1>Record first-person clips</h1>
<p class="intro">Show what WuWa VR feels like: your character's hands, outfit and idle animation at full scale. This guide uses the tools that ship with WuWa VR; no extra capture software is needed for the basic route.</p>
<div class="guide-content">
${step(0, 'Before you start', `<ul><li>Install and launch through the WuWa VR app as usual. See <a href="guide.html#start">the player guide</a>.</li><li>The built-in recorder captures the game's two eye views from <strong>SteamVR</strong> or the bundled <strong>OpenXR Simulator</strong>, not the desktop. With SteamVR it can also record the game's sound and a microphone. VDXR is not supported.</li><li>Recording costs performance. Close other heavy apps, and expect a lower frame rate than normal play.</li><li>A recording runs until you stop it or the game closes. A new file begins every 30 minutes.</li></ul>`)}
${step(1, 'Get into first person', `<p>Press ${kbd('L3 + View')} to enter first person. In the WuWa VR menu (${kbd('L3 + R3')}), open <strong>Camera</strong> and set <strong>Your body</strong> to <strong>Hide head</strong> so the body stays visible.</p><p>If the view clips into the body, raise or lower it with ${kbd('L3 + Y')} / ${kbd('L3 + X')}. For a livelier idle shot, ${kbd('L3 + D-pad Down')} toggles full animation follow. It moves the view with the character's head, so it is more intense; keep takes short or sit down.</p>`)}
${step(2, 'Clean up the frame', `<ul><li>Close the WuWa VR menu with ${kbd('L3 + R3')}.</li><li>If you pinned the controls card, unpin it with ${kbd('L3 + Menu')}.</li><li>Hide the game UI with ${kbd('L3 + B')}. Press it again to bring the UI back.</li><li>Optional: <strong>Record → Hide player IDs</strong> (on by default) hides your UID. Still review clips for names before sharing.</li></ul><p>Then stand still and let the idle animation play. Move your head slowly: look at your hands, then down at the outfit, then out at the scenery.</p>`)}
${step(3, 'Make it sharper (optional)', `<p>In the WuWa VR menu, <strong>Views → Render resolution</strong> goes up to 120 %. For more, open <strong>HUD → More settings → All settings (classic UEVR menu)</strong>, then <strong>OpenXR Options → Resolution Scale</strong>, and raise it above 1.0 (try 1.3–1.5). The game renders more pixels per eye and the recording looks cleaner, at a GPU cost. Lower it again if the frame rate drops. If nothing changes, restart the game.</p><p>Raising in-game graphics quality helps too. Lighting and far detail already match between the eyes.</p>`)}
${step(4, 'Record', `<ol><li>With the game running, open <strong>Troubleshooting → More options</strong> in the WuWa VR app and select <strong>Developer tools</strong>. The advanced launcher opens in your browser. (The WuWa VR menu's <strong>Record</strong> page can start a recording too.)</li><li>Under <strong>Record gameplay</strong>, set <strong>Purpose</strong> to <strong>Content creation: clean video only</strong>.</li><li>Pick <strong>Resolution per eye: 1280 px</strong>. Use <strong>30 fps</strong> to start; try 45 or 60 only if your PC has headroom. The recorder cannot add frames the game never rendered.</li><li>Select <strong>Start recording</strong>, return to the game and play. Select <strong>Stop recording</strong> when done, then <strong>Open recordings</strong>.</li></ol><p class="small">Simulator capture: keep the simulator preview open with both eyes side by side and full render off. Its video resolution is limited by the preview window size.</p>`)}
${step(5, 'Export one eye', `<p>The recorder saves <code>clean-sbs.mp4</code>, a side-by-side stereo video. For a normal flat video, keep one eye. <code>replay.html</code> in the same folder can save single-eye stills. To crop the video with <a href="https://ffmpeg.org/">FFmpeg</a>, run this in PowerShell from the recording folder:</p><pre><code>ffmpeg -i clean-sbs.mp4 -vf "crop=iw/2:ih:0:0" -c:v libx264 -crf 18 -preset slow left-eye.mp4</code></pre><p>Need more than 1280 px? Open SteamVR's <strong>Display VR View</strong>, show one eye, maximize the window and record it with OBS. That captures the mirror at your monitor's resolution, including any resolution scale you set.</p>`)}
<aside class="notice"><p>Share what you make. A clip of first-person idle animation in your favourite outfit is a great way to show people the mod. Please credit WuWa VR and keep the account-risk notice in mind when posting gameplay.</p></aside>
</div>`;
  return L.shell('Record first-person clips', 'Capture clean first-person WuWa VR clips: first person, a clean frame, sharper rendering, the built-in recorder and one-eye export.', body, {current: 'record.html'});
}

fs.mkdirSync(path.join(site, 'l'), {recursive: true});
for (const t of locales) {
  if (t.code === 'en') fs.writeFileSync(path.join(site, 'index.html'), home(t, ''));
  fs.writeFileSync(path.join(site, 'l', t.code + '.html'), home(t, '../'));
  if (t.code !== 'en') fs.writeFileSync(path.join(site, 'l', t.code + '-feedback.html'), feedback(t));
  fs.writeFileSync(path.join(site, privacyPage(t.code, '')), privacy(t));
}
fs.writeFileSync(path.join(site, 'languages.html'), languagesPage());
fs.writeFileSync(path.join(site, 'record.html'), recordPage());
// Then the player guide and reference, the shared chrome on hand-kept pages, metadata,
// and last the lean README and docs pointers, which name these pages.
module.exports = {locales, ready: (async () => {
  const pages = await require('./build-guide.cjs').build();
  const kept = ['credits.html', 'developers.html', 'feedback.html', 'license.html', 'risk.html', 'support.html', 'testing.html', 'understanding.html'];
  const changed = L.refreshChrome(site, kept);
  require('./site-metadata.cjs').apply(site);
  const readme = require('./build-readme.cjs').build();
  console.log(`Built ${locales.length} home pages, ${pages} guide and reference pages, languages and capture guide; refreshed chrome on ${changed} pages; wrote ${readme}.`);
})().catch(error => { console.error(error); process.exitCode = 1; throw error; })};
