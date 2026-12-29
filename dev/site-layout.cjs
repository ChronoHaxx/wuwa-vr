// Original website layout. MIT; see LICENSE.md for the scope.
// One header/footer for every page: the home builder writes it into new pages,
// and refreshChrome() swaps it into pages that other generators maintain.
const fs = require('node:fs'), path = require('node:path');
const root = path.resolve(__dirname, '..');
const escape = s => String(s).replace(/[&<>"']/g, c => ({'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[c]));
const languages = [['en', 'English'], ['zh-Hans', '简体中文'], ['ja', '日本語'], ['ko', '한국어'], ['es', 'Español'],
  ['pt-BR', 'Português (Brasil)'], ['fr', 'Français'], ['de', 'Deutsch'], ['ru', 'Русский'], ['ar', 'العربية']];
const rtl = code => code === 'ar';
const status = () => JSON.parse(fs.readFileSync(path.join(root, 'dev/site-status.json'), 'utf8'));
const repo = 'https://github.com/ChronoHaxx/wuwa-vr';
const installerUrl = () => `${repo}/releases/download/${status().tag}/${status().installer}`;
// English chrome; localized home pages pass their own labels.
const english = {
  skip: 'Skip to content', nav: 'Site', home: 'Home', guide: 'Guide', capture: 'Capture', feedback: 'Feedback',
  install: 'Install', features: 'Features', faq: 'FAQ', download: 'Download', language: 'Language',
  tagline: 'Free, unofficial fan project. Not affiliated with Kuro Games.', explore: 'Explore', project: 'Project',
  languages: 'All languages', code: 'Code & contribute', releases: 'Releases', risk: 'Account risk & disclaimer',
  license: 'License scope', support: 'Optional support', credits: 'Credits', privacy: 'Privacy',
  mit: 'Original independent website and guide work: MIT. Upstream components keep their own terms.'
};
const globe = '<svg class="icon" viewBox="0 0 24 24" width="18" height="18" aria-hidden="true"><circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3c2.5 2.6 3.8 5.6 3.8 9s-1.3 6.4-3.8 9c-2.5-2.6-3.8-5.6-3.8-9S9.5 5.6 12 3z"/></svg>';
// href(code) gives each language's page; the current one is marked for assistive tech.
function languageMenu({lang = 'en', prefix = '', label = english.language, href} = {}) {
  const target = href || (code => `${prefix}l/${code}.html`);
  const current = (languages.find(([code]) => code === lang) || languages[0])[1];
  return `<details class="lang-menu"><summary aria-label="${escape(label)}: ${escape(current)}">${globe}<span>${escape(current)}</span></summary>` +
    `<nav aria-label="${escape(label)}"><ul>${languages.map(([code, name]) => `<li><a href="${target(code)}" lang="${code}" hreflang="${code}" dir="${rtl(code) ? 'rtl' : 'ltr'}" data-language="${code}"${code === lang ? ' aria-current="page"' : ''}>${escape(name)}</a></li>`).join('')}</ul></nav></details>`;
}
// Kept for older generators: a plain list of language links.
function languageLinks(prefix = '') {
  return `<nav class="language-list" aria-label="Languages">${languages.map(([code, name]) => `<a href="${prefix}l/${code}.html" lang="${code}" hreflang="${code}" dir="${rtl(code) ? 'rtl' : 'ltr'}" data-language="${code}">${escape(name)}</a>`).join('')}</nav>`;
}
// overlay: the home page's header, the same markup in white on top of its video. current: this page's own
// href in the menu, marked for assistive tech and underlined.
function header({lang = 'en', prefix = '', labels = {}, links, languageHref, overlay = false, current} = {}) {
  const t = {...english, ...labels};
  const items = links || [[`${prefix}index.html`, t.home], [`${prefix}guide.html`, t.guide], [`${prefix}record.html`, t.capture], [`${prefix}feedback.html`, t.feedback]];
  return `<header class="site-header${overlay ? ' over' : ''}"><div class="wrap header-row">` +
    `<a class="brand" href="${homePage(lang, prefix)}" lang="en" dir="ltr"><img src="${prefix}media/icon-64.png" width="34" height="34" alt=""><span>WuWa VR</span></a>` +
    `<nav class="site-nav" aria-label="${escape(t.nav)}">${items.map(([href, label]) => `<a href="${href}"${href === current ? ' aria-current="page"' : ''}>${escape(label)}</a>`).join('')}</nav>` +
    `<div class="header-actions">${languageMenu({lang, prefix, label: t.language, href: languageHref})}` +
    `<a class="button primary header-download" href="${installerUrl()}">${escape(t.download)}</a></div></div></header>`;
}
// The reader's own language where that page exists in it: home, guide, feedback and privacy.
const homePage = (lang, prefix) => lang === 'en' ? `${prefix}index.html` : `${prefix}l/${lang}.html`;
const translated = (name, lang, prefix) => lang === 'en' ? `${prefix}${name}.html` : `${prefix}l/${lang}-${name}.html`;
// Two quiet rows of links: pages for players, then the project itself.
function footer({prefix = '', labels = {}, lang = 'en'} = {}) {
  const t = {...english, ...labels};
  const link = (href, label) => `<a href="${href}">${escape(label)}</a>`;
  return `<footer class="site-footer"><div class="wrap">` +
    `<p class="footer-about">${escape(t.tagline)}</p>` +
    `<nav aria-label="${escape(t.explore)}">${link(translated('guide', lang, prefix), t.guide)}${link(prefix + 'record.html', lang === 'en' ? 'Record your own clips' : t.capture)}${link(translated('feedback', lang, prefix), t.feedback)}${link(prefix + 'languages.html', t.languages)}</nav>` +
    `<nav aria-label="${escape(t.project)}">${link(prefix + 'risk.html', t.risk)}${link(prefix + 'credits.html', t.credits)}${link(translated('privacy', lang, prefix), t.privacy)}${link(prefix + 'license.html', t.license)}${link(prefix + 'support.html', t.support)}${link(prefix + 'developers.html', t.code)}<a data-project-link="code" hidden rel="noopener noreferrer">GitHub</a><a data-project-link="releases" hidden rel="noopener noreferrer">${escape(t.releases)}</a></nav>` +
    `<p class="footer-note">${escape(t.mit)}</p></div></footer>`;
}
// Abby in a VR headset (fan art, see LICENSE.md): the visor crop at 32 px, the head at 64.
const icons = prefix => `<link rel="icon" href="${prefix}media/icon-32.png" sizes="32x32" type="image/png"><link rel="icon" href="${prefix}media/icon-64.png" sizes="64x64" type="image/png"><link rel="apple-touch-icon" href="${prefix}media/icon-180.png">`;
// The browser's own bar takes the page colour; the home page passes the ink of its video instead.
const pageColor = '#eef4f5';
function head({lang = 'en', title, description, prefix = '', extra = '', theme = pageColor}) {
  return `<head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><meta name="description" content="${escape(description)}"><meta name="theme-color" content="${theme}"><title>${escape(title)}</title>${icons(prefix)}<link rel="stylesheet" href="${prefix}style.css"><script src="${prefix}config.js" defer></script><script src="${prefix}app.js" defer></script>${extra}</head>`;
}
function shell(title, description, body, {lang = 'en', dir = 'ltr', prefix = '', labels = {}, current} = {}) {
  return `<!doctype html><html lang="${lang}" dir="${dir}">${head({lang, title: `${title} — WuWa VR`, description, prefix})}<body><a class="skip" href="#main">${escape({...english, ...labels}.skip)}</a>${header({lang, prefix, labels, current})}<main class="wrap page" id="main">${body}</main>${footer({prefix, labels, lang})}</body></html>\n`;
}
// Swap the shared chrome into English pages kept by other generators, leaving their bodies alone.
function refreshChrome(site, files) {
  let changed = 0;
  for (const file of files) {
    const full = path.join(site, file), html = fs.readFileSync(full, 'utf8');
    const prefix = file.includes('/') ? '../' : '';
    const next = html
      .replace(/<header class="(?:header wrap|site-header)"[\s\S]*?<\/header>/, () => header({prefix, current: file}))
      .replace(/<footer class="(?:footer wrap|site-footer)"[\s\S]*?<\/footer>/, () => footer({prefix}))
      .replace(/<main class="wrap" id="main">/, '<main class="wrap page" id="main">')
      .replace(/<meta name="theme-color" content="[^"]*">/, () => `<meta name="theme-color" content="${pageColor}">`)
      .replace(/<link rel="icon" href="[^"]*mark\.svg" type="image\/svg\+xml">/, () => icons(prefix));
    if (!/<header class="site-header"/.test(next) || !/<footer class="site-footer"/.test(next)) throw Error('Missing page chrome: ' + file);
    if (next !== html) { fs.writeFileSync(full, next); changed++; }
  }
  return changed;
}
module.exports = {shell, head, header, footer, escape, languageLinks, languageMenu, languages, rtl, refreshChrome, english, installerUrl, repo, status};
