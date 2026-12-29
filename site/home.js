"use strict";
// The home page only: look around in the hero, and play each clip only while it is on screen. MIT.
(() => {
  const look = document.getElementById("look"); if (!look) return;
  const world = document.getElementById("world"), film = document.getElementById("world-video"),
    finder = document.getElementById("finder"), pause = document.getElementById("film-pause");
  const still = matchMedia("(prefers-reduced-motion: reduce)"), small = innerWidth <= 760;

  // The headset picture is larger than the window; the pointer turns your head in it. On a big
  // screen it is enlarged less, so the picture's own pixels (PIXELS across) stay sharp.
  const PIXELS = 2048, clamp = v => Math.max(-1, Math.min(1, v));
  let w = 0, h = 0, side = 0, turning = false, seen = false;
  let aim = {x: 0, y: look.clientWidth > look.clientHeight ? -.42 : 0}, now = {...aim};
  const draw = () => {
    const mx = (side - w) / 2, my = (side - h) / 2, set = (el, name, value) => el.style.setProperty(name, value);
    set(world, "--x", -now.x * mx + "px"); set(world, "--y", -now.y * my + "px");
    set(finder, "--fx", (mx + now.x * mx) / side * 100 + "%"); set(finder, "--fy", (my + now.y * my) / side * 100 + "%");
  };
  const measure = () => {
    w = look.clientWidth; h = look.clientHeight;
    const long = Math.max(w, h); side = long * Math.min(1.3, Math.max(1.1, PIXELS / (long * devicePixelRatio)));
    world.style.setProperty("--s", side + "px");
    finder.style.setProperty("--fw", w / side * 100 + "%"); finder.style.setProperty("--fh", h / side * 100 + "%");
    draw();
  };
  const turn = () => {
    now.x += (aim.x - now.x) * .07; now.y += (aim.y - now.y) * .07;
    turning = Math.abs(aim.x - now.x) + Math.abs(aim.y - now.y) >= .0008;
    if (!turning) now = {...aim};
    draw(); if (turning) requestAnimationFrame(turn);
  };
  const lookAt = (x, y) => {
    aim = {x: clamp(x), y: clamp(y)};
    if (still.matches) { now = {...aim}; draw(); }
    else if (!turning) { turning = true; requestAnimationFrame(turn); }
    if (!seen) { seen = true; setTimeout(() => look.classList.add("looked"), 1600); } // then the hint fades
  };
  let drag = null; // Touch: swipe sideways to look; up and down still scrolls the page.
  look.addEventListener("pointerdown", e => { if (e.pointerType !== "mouse") drag = {id: e.pointerId, x: e.clientX, from: aim.x}; });
  look.addEventListener("pointermove", e => {
    const box = look.getBoundingClientRect();
    if (e.pointerType === "mouse") lookAt((e.clientX - box.left) / w * 2 - 1, ((e.clientY - box.top) / h * 2 - 1) * .8);
    else if (drag?.id === e.pointerId) lookAt(drag.from - (e.clientX - drag.x) / ((side - w) / 2), aim.y);
  });
  for (const end of ["pointerup", "pointercancel"]) look.addEventListener(end, e => { if (drag?.id === e.pointerId) drag = null; });
  if (matchMedia("(hover: none)").matches) { const hint = finder.querySelector(".finder-hint"); hint.textContent = hint.dataset.touch; }
  addEventListener("resize", measure); measure();

  // Footage: silent loops. Reduced-motion and data-saver visitors start with stills and can press play.
  if (small) { film.poster = film.dataset.poster; film.dataset.src = film.dataset.small; }
  const clips = [film, ...document.querySelectorAll("video[data-clip]")].filter((c, i, all) => all.indexOf(c) === i), visible = new Set();
  const av1 = film.canPlayType('video/mp4; codecs="av01.0.12M.08"') === "probably";
  let stopped = still.matches || navigator.connection?.saveData === true;
  const play = clip => {
    if (!clip.src) { // AV1 is sharper for its size; a browser that fails on it gets the H.264 copy.
      const plain = clip.dataset.src || clip.dataset.clip + ".mp4", sharp = av1 && !clip.dataset.src;
      if (sharp) clip.addEventListener("error", () => { clip.src = plain; follow(clip); }, {once: true});
      clip.src = sharp ? clip.dataset.clip + ".av1.mp4" : plain;
    }
    clip.play().catch(() => { /* the still stays */ });
  };
  const follow = clip => { if (visible.has(clip) && !stopped && !document.hidden) play(clip); else if (!clip.paused) clip.pause(); };
  const label = () => { pause.textContent = stopped ? pause.dataset.play : pause.dataset.pause; };
  pause.hidden = false; label();
  pause.addEventListener("click", () => { stopped = !stopped; label(); clips.forEach(follow); });
  document.addEventListener("visibilitychange", () => clips.forEach(follow));
  const watch = new IntersectionObserver(entries => entries.forEach(({target, isIntersecting}) => {
    if (isIntersecting) visible.add(target); else visible.delete(target);
    follow(target);
  }), {threshold: .25});
  const begin = () => clips.forEach(clip => watch.observe(clip));
  if (document.readyState === "complete") begin(); else addEventListener("load", begin, {once: true});

  // A link to #limits opens that answer.
  const open = () => { const item = /^#[\w-]+$/.test(location.hash) && document.querySelector(location.hash); if (item instanceof HTMLDetailsElement) item.open = true; };
  addEventListener("hashchange", open); open();
})();
