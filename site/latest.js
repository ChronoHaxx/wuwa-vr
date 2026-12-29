"use strict";
// The newest videos on the page. Reads latest-videos.json from this same site (written at deploy time by
// dev/latest-videos.cjs) and fills the containers <ul data-latest="videos"> and <ul data-latest="shorts">.
// Nothing here contacts YouTube: the covers are local files and every card is a plain link.
// In Node, require() gives render(json), which writes the same cards as an HTML string for the build.
//
// Optional on a container: data-spoiler-label="spoilers {version}" (the translated note).
// The cards arrive after the page has loaded, so the page's player script must listen on the document:
//   document.addEventListener("click", event => {
//     const link = event.target.closest("[data-youtube-open]"), box = link?.closest("[data-youtube]"); ...
// After filling, a "latest-videos" event is sent on the document.
const WuWaLatest = (() => {
  const GROUPS = {videos: "video", shorts: "short"};
  const LABEL = "spoilers {version}";

  // Only entries that look exactly right are used, whatever the file says.
  function clean(json) {
    const good = kind => v => v && typeof v === "object" && v.kind === kind
      && typeof v.id === "string" && /^[\w-]{11}$/.test(v.id)
      && typeof v.title === "string" && v.title.trim() !== ""
      && typeof v.cover === "string" && /^media\/latest\/[\w-]{11}\.(?:jpg|webp)$/.test(v.cover)
      && Number.isInteger(v.width) && v.width > 0 && Number.isInteger(v.height) && v.height > 0;
    return Object.fromEntries(Object.entries(GROUPS).map(([name, kind]) =>
      [name, Array.isArray(json?.[name]) ? json[name].filter(good(kind)) : []]));
  }
  const watchUrl = v => v.kind === "short" ? `https://www.youtube.com/shorts/${v.id}` : `https://www.youtube.com/watch?v=${v.id}`;
  function note(v, label = LABEL) {
    if (!v.spoiler) return "";
    const version = typeof v.spoiler === "string" && /^\d+\.\d+$/.test(v.spoiler) ? v.spoiler : "";
    return label.replace("{version}", () => version).replace(/\s*[(（]\s*[)）]/, "").replace(/\s+/g, " ").trim();
  }

  // One description of a card, [tag, attributes, children]; toHtml and toDom both build from it.
  function card(v, {base = "", label} = {}) {
    const text = note(v, label);
    return ["li", {class: `latest-card latest-${v.kind}`, "data-youtube": v.id, "data-youtube-title": v.title, ...(text ? {"data-spoiler": ""} : {})}, [
      ["a", {class: "latest-link", href: watchUrl(v), "data-youtube-open": "", rel: "noopener noreferrer"}, [
        ["span", {class: "latest-cover"}, [
          ["img", {src: base + v.cover, width: v.width, height: v.height, loading: "lazy", decoding: "async", alt: ""}, []]]],
        " ", ["bdi", {class: "latest-title", lang: "en"}, [v.title]],
        ...(text ? [" ", ["span", {class: "latest-note"}, [text]]] : [])
      ]]
    ]];
  }
  const escape = text => String(text).replace(/[&<>"']/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"})[c]);
  function toHtml(node) {
    if (typeof node === "string") return escape(node);
    const [tag, attributes, children] = node;
    const open = `<${tag}${Object.entries(attributes).map(([name, value]) => ` ${name}="${escape(value)}"`).join("")}>`;
    return tag === "img" ? open : `${open}${children.map(toHtml).join("")}</${tag}>`;
  }
  function toDom(node, doc) {
    if (typeof node === "string") return doc.createTextNode(node);
    const [tag, attributes, children] = node, element = doc.createElement(tag);
    for (const [name, value] of Object.entries(attributes)) element.setAttribute(name, String(value));
    element.append(...children.map(child => toDom(child, doc)));
    return element;
  }

  // For the build: {videos: "<li>...", shorts: "<li>..."}. base is "../" for the pages in l/.
  function render(json, options = {}) {
    return Object.fromEntries(Object.entries(clean(json)).map(([name, list]) => [name, list.map(v => toHtml(card(v, options))).join("\n")]));
  }

  // For the browser. An empty group, a playing video or a card in use is left alone.
  function fill(json, doc, base = "") {
    const lists = clean(json);
    let filled = 0;
    for (const box of doc.querySelectorAll("[data-latest]")) {
      const list = Object.hasOwn(lists, box.dataset.latest) ? lists[box.dataset.latest] : [];
      if (!list.length || box.querySelector("iframe") || box.contains(doc.activeElement)) continue;
      const key = (id, title) => `${id} ${title}`;
      const now = [...box.querySelectorAll("[data-youtube]")].map(el => key(el.dataset.youtube, el.dataset.youtubeTitle)).join("\n");
      if (now === list.map(v => key(v.id, v.title)).join("\n")) continue;
      box.replaceChildren(...list.map(v => toDom(card(v, {base, label: box.dataset.spoilerLabel}), doc)));
      filled++;
    }
    return filled;
  }
  return {render, fill, clean};
})();

if (typeof document === "undefined") module.exports = WuWaLatest;
else (async () => {
  // Paths start from this script's own folder, so the pages in l/ need nothing special.
  const base = new URL(".", document.currentScript.src).href;
  try {
    const response = await fetch(new URL("latest-videos.json", base), {cache: "no-cache"});
    if (!response.ok) return;
    const json = await response.json();
    if (document.readyState === "loading") await new Promise(done => document.addEventListener("DOMContentLoaded", done, {once: true}));
    if (WuWaLatest.fill(json, document, base)) document.dispatchEvent(new CustomEvent("latest-videos"));
  } catch { /* the list written into the page stays */ }
})();
