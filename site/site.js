"use strict";
const $ = id => document.getElementById(id);
const all = (what, where = document) => [...where.querySelectorAll(what)];
const still = matchMedia("(prefers-reduced-motion: reduce)");
const wait = ms => new Promise(done => setTimeout(done, ms));
const onTheme = [], onLeave = [];

// ---- Theme: the new one opens as a circle from the button.
$("theme").addEventListener("click", e => {
  const theme = root.dataset.theme === "light" ? "dark" : "light";
  const change = () => {
    root.dataset.theme = theme;
    try { localStorage.theme = theme; } catch {}
    onTheme.forEach(f => f());
  };
  if (!document.startViewTransition || still.matches) return change();
  const at = e.currentTarget.getBoundingClientRect(), x = at.x + at.width / 2, y = at.y + at.height / 2;
  const r = Math.hypot(Math.max(x, innerWidth - x), Math.max(y, innerHeight - y));
  document.startViewTransition(change).ready.then(() => root.animate(
    { clipPath: [`circle(0 at ${x}px ${y}px)`, `circle(${r}px at ${x}px ${y}px)`] },
    { duration: 520, easing: "cubic-bezier(.4,0,.2,1)", pseudoElement: "::view-transition-new(root)" })).catch(() => {});
});

// ---- Sections come in once.
const seen = new IntersectionObserver(list => list.forEach(e => {
  if (e.isIntersecting) { e.target.classList.add("in"); seen.unobserve(e.target); }
}), { rootMargin: "0px 0px -12% 0px" });

// ---- The eye in the footer looks at the pointer.
const eye = document.querySelector(".eye"), pupil = document.querySelector(".pupil");
addEventListener("pointermove", e => {
  const box = eye.getBoundingClientRect();
  if (box.bottom < 0 || box.top > innerHeight) return;
  const x = e.clientX - box.x - box.width / 2, y = e.clientY - box.y - box.height / 2, d = Math.hypot(x, y) || 1;
  const reach = Math.min(1, d / 260) * box.width;
  pupil.style.transform = `translate(${x / d * reach * .13}px, ${y / d * reach * .055}px)`;
}, { passive: true });

// ---- A picture that gives way to the next one.
function swap(box, name) {
  const now = box.querySelector("img:not(.out)"), src = `/img/popup/${root.dataset.theme}/${name}.webp`;
  box.dataset.name = name;
  if (now.getAttribute("src") === src) return;
  const next = new Image(now.width, now.height);
  next.alt = now.alt;
  next.src = src;
  next.decode().catch(() => {}).then(() => {
    if (box.dataset.name !== name || !next.src.includes(`/${root.dataset.theme}/`)) return;
    all("img", box).forEach(old => { old.classList.add("out"); setTimeout(() => old.remove(), 260); });
    next.className = "fresh";
    box.prepend(next);
  });
}

// Lays the marks over the given words, one for each line that they stand on.
function mark(marks, words) {
  if (!marks[0].offsetParent) return;
  const home = marks[0].offsetParent.getBoundingClientRect(), lines = [];
  for (const word of words) for (const r of word.getClientRects()) {
    const last = lines.at(-1);
    if (last && Math.abs(last.y - r.y) < 6) last.w = r.right - last.x; else lines.push({ x: r.x, y: r.y, w: r.width, h: r.height });
  }
  marks.forEach((m, i) => {
    const line = lines[i];
    m.style.opacity = line ? 1 : 0;
    if (line) Object.assign(m.style, { transform: `translate(${line.x - home.x}px, ${line.y - home.y}px)`, width: line.w + "px", height: line.h + "px" });
  });
}

function home(try_) {
  // ---- The text at the top.
  const popup = $("popup"), said = $("said"), english = $("english"), key = $("sentence"), bar = document.querySelector("#langs .bar");
  const cursor = document.querySelector(".cursor"), marks = all(".text > .mark");
  let sample = document.querySelector(".sample:not([hidden])"), word, held = false, locked = false, touring = false;

  function look(to) {
    word = to;
    all(".on", sample).forEach(part => part.classList.remove("on"));
    let left = +word.dataset.n;
    const parts = [];
    for (let part = word; part && left > 0; part = part.nextElementSibling) {
      if (part.tagName !== "BR") { part.classList.add("on"); parts.push(part); left -= part.textContent.length; }
    }
    mark(marks, parts);
    swap(popup, word.dataset.p);
    said.textContent = word.dataset.alt;
  }

  function translate() {
    const show = held || locked;
    key.classList.toggle("down", show);
    key.setAttribute("aria-pressed", show);
    if (show && english.dataset.of !== sample.id) {
      const text = document.createElement("p"), title = document.createElement("i"), by = document.createElement("small");
      title.textContent = "Translation";
      by.textContent = `${sample.dataset.model}, offline, not edited`;
      text.append(title, sample.dataset.en, by);
      english.firstElementChild.replaceChildren(text);
      english.dataset.of = sample.id;
    }
    english.classList.toggle("open", show);
  }

  function underline() {
    const on = bar.parentElement.querySelector("[aria-pressed=true]");
    bar.style.transform = `translate(${on.offsetLeft}px, ${on.offsetTop}px) scaleX(${on.offsetWidth / 100})`;
  }

  function change(language) {
    sample.hidden = true;
    sample = $(language);
    sample.hidden = false;
    all("#langs button").forEach(b => b.setAttribute("aria-pressed", b.dataset.for === language));
    underline();
    look(sample.querySelector("[data-first]"));
    translate();
    preload();
  }

  // The other popups of a language load once the page has nothing better to do.
  const preload = () => setTimeout(() => all("button", sample).forEach(b => { new Image().src = `/img/popup/${root.dataset.theme}/${b.dataset.p}.webp`; }), 400);

  const mine = () => { if (touring) { touring = false; cursor.classList.remove("on"); if (!locked) { held = false; translate(); } } };
  all(".sample button").forEach(b => {
    for (const event of ["pointerenter", "focus", "click"]) b.addEventListener(event, () => { mine(); look(b); });
  });
  all("#langs button").forEach(b => b.addEventListener("click", () => { mine(); change(b.dataset.for); }));
  key.addEventListener("click", () => { mine(); locked = !locked; held = false; translate(); });

  // Some browsers hide the Shift key from pages. The pointer still tells.
  const shift = down => { if (down !== held && !touring) { held = down; translate(); } };
  addEventListener("keydown", e => { if (e.key === "Shift" && !e.repeat) { mine(); shift(true); } });
  addEventListener("keyup", e => { if (e.key === "Shift") shift(false); });
  addEventListener("pointermove", e => { if (e.isTrusted) shift(e.shiftKey); }, { passive: true });
  addEventListener("blur", () => shift(false));
  document.querySelector(".desk").addEventListener("pointermove", mine, { passive: true });
  onLeave.push(mine);

  // ---- Until the visitor points, a pointer shows how it goes: some words, then the sentence.
  async function glide(to) {
    const home = cursor.offsetParent.getBoundingClientRect(), r = to.getClientRects()[0];
    const x = r.x - home.x + r.width * .55, y = r.y - home.y + r.height * .62;
    const from = cursor.at ?? { x: home.width * .8, y: home.height * .9 }, far = Math.hypot(x - from.x, y - from.y);
    const time = { duration: 380 + Math.min(620, far * 1.5), fill: "forwards" };
    cursor.at = { x, y };
    // The two directions ease apart, so the way is a curve.
    cursor.animate({ transform: [`translateX(${from.x}px)`, `translateX(${x}px)`] }, { ...time, easing: "cubic-bezier(.45,.05,.2,1)" });
    cursor.firstElementChild.animate({ transform: [`translateY(${from.y}px)`, `translateY(${y}px)`] }, { ...time, easing: "cubic-bezier(.3,0,.1,1)" });
    await wait(time.duration * .82);
  }
  async function tour() {
    touring = true;
    const words = all("button", sample), step = Math.max(1, Math.floor(words.length / 4));
    cursor.classList.add("on");
    for (const to of words.filter((_, i) => i % step === 0).slice(0, 5)) {
      if (!touring) return;
      await glide(to);
      if (!touring) return;
      look(to);
      await wait(1500);
    }
    if (!touring) return;
    held = true; translate();
    await wait(4200);
    if (!touring) return;
    held = false; translate();
    mine();
  }
  new IntersectionObserver((list, me) => {
    if (list[0].isIntersecting && !still.matches) { me.disconnect(); setTimeout(() => { if (try_.isConnected && !word.matches(":hover")) tour(); }, 1300); }
  }, { threshold: .6 }).observe(try_);

  const again = () => { underline(); mark(marks, all(".on", sample)); };
  addEventListener("resize", again);
  document.fonts.ready.then(again);
  onTheme.push(() => { swap(popup, word.dataset.p); preload(); });
  change(sample.id);

  // ---- The recordings: one plays, then the next.
  const stage = $("stage"), clips = all("video", stage), tabs = all("button[data-clip]", stage), pause = $("pause");
  let clip = clips[0], near = false, stopped = still.matches;
  const file = v => "themes" in v.dataset ? `${v.dataset.clip}-${root.dataset.theme}` : v.dataset.clip;
  // The picture in the page shows a popup, for a visitor who sees no motion. Others get the first frame.
  const poster = v => { v.poster = `/media/${file(v)}${still.matches ? "" : "-start"}.webp`; };
  clips.forEach(poster);
  const load = v => {
    const name = file(v);
    if (v.dataset.has === name) return;
    v.dataset.has = name;
    poster(v);
    v.replaceChildren(...[["webm", "video/webm"], ["mp4", "video/mp4"]].map(([end, type]) => Object.assign(document.createElement("source"), { src: `/media/${name}.${end}`, type })));
    v.load();
  };
  let drawing = false;
  const progress = () => {
    drawing = near && !stopped;
    if (!drawing) return;
    if (clip.duration) tabs[clips.indexOf(clip)].lastElementChild.style.transform = `scaleX(${clip.currentTime / clip.duration})`;
    requestAnimationFrame(progress);
  };
  const run = () => {
    if (!drawing) progress();
    stage.classList.toggle("stopped", stopped);
    pause.setAttribute("aria-label", stopped ? "Play" : "Pause");
    clips.forEach(v => { if (v !== clip || stopped || !near) v.pause(); });
    if (near && !stopped) { load(clip); clip.play().catch(() => {}); }
  };
  const show = name => {
    clip = clips.find(v => v.dataset.clip === name);
    clips.forEach(v => v.classList.toggle("on", v === clip));
    tabs.forEach(t => { t.setAttribute("aria-pressed", t.dataset.clip === name); t.lastElementChild.style.transform = ""; });
    load(clip);
    if (clip.readyState) clip.currentTime = 0;
    run();
  };
  tabs.forEach(t => t.addEventListener("click", () => { stopped = false; show(t.dataset.clip); }));
  clips.forEach((v, i) => v.addEventListener("ended", () => show(clips[(i + 1) % clips.length].dataset.clip)));
  pause.addEventListener("click", () => { stopped = !stopped; run(); });
  new IntersectionObserver(list => { near = list[0].isIntersecting; run(); }, { threshold: .35 }).observe(stage);
  onTheme.push(() => { clips.forEach(v => { if (v.dataset.has) load(v); else poster(v); }); run(); });

  // ---- The wheel and the flashcard.
  const make = $("make"), fewer = $("fewer"), more = $("more"), letters = all(".line b"), wheel = $("wheel"), rat = document.querySelector(".rat i"), line = [make.querySelector(".mark")];
  let length = 3;
  const turn = to => {
    length = to;
    rat.style.transform = `translateY(${11 - (length - 1) * 5.5}px)`;
    letters.forEach((b, i) => b.classList.toggle("on", i < length));
    mark(line, letters.slice(0, length));
    swap(wheel, `wheel-${length - 1}`);
    fewer.disabled = length === 1;
    more.disabled = length === 3;
    make.classList.toggle("whole", length === 3);
  };
  const deal = () => {
    turn(3);
    make.classList.remove("dealt");
    void make.offsetWidth;
    make.classList.add("dealt");
  };
  let busy = false;
  const hands = f => () => { busy = false; f(); };
  fewer.addEventListener("click", hands(() => turn(Math.max(1, length - 1))));
  more.addEventListener("click", hands(() => turn(Math.min(3, length + 1))));
  $("plus").addEventListener("click", hands(deal));
  addEventListener("resize", () => mark(line, letters.slice(0, length)));
  document.fonts.ready.then(() => mark(line, letters.slice(0, length)));
  onTheme.push(() => swap(wheel, `wheel-${length - 1}`));
  if (still.matches) { turn(3); make.classList.add("dealt"); }
  else {
    turn(1);
    new IntersectionObserver(async (list, me) => {
      if (!list[0].isIntersecting) return;
      me.disconnect();
      busy = true;
      for (const to of [2, 3]) { await wait(1300); if (!busy) return; turn(to); }
      await wait(1300);
      if (busy) deal();
    }, { threshold: .5 }).observe(make);
  }

  // ---- The download for this computer.
  const os = /android|iphone|ipad/i.test(navigator.userAgent) ? "" : /win/i.test(navigator.platform) ? "windows" : /mac/i.test(navigator.platform) ? "macos" : /linux/i.test(navigator.platform) ? "linux" : "";
  const here = os && document.querySelector(`[data-os=${os}]`);
  if (here) {
    here.classList.add("here");
    $("get").href = here.querySelector(".button").href;
    $("get").textContent = `Download for ${{ windows: "Windows", linux: "Linux", macos: "macOS" }[os]}`;
  }
}

function begin(main) {
  all(".rise", main).forEach(part => seen.observe(part));
  const hero = main.querySelector("#try");
  if (hero) home(hero);
}
begin(document.querySelector("main"));

// ---- The pages change in place: a page load shows an empty window for a moment, and that looks like a flash.
const pages = new Map([[location.pathname, Promise.resolve({ main: document.querySelector("main"), title: document.title })]]);
const page = path => {
  if (!pages.has(path)) pages.set(path, fetch(path).then(async answer => {
    if (!answer.ok) throw new Error(answer.status);
    const there = new DOMParser().parseFromString(await answer.text(), "text/html");
    return { main: document.adoptNode(there.querySelector("main")), title: there.title, fresh: true };
  }).catch(error => { pages.delete(path); throw error; }));
  return pages.get(path);
};
let asked = 0;
async function go(url, back) {
  const turn = ++asked, now = document.querySelector("main"), to = await page(url.pathname);
  if (turn !== asked) return;
  history.scrollRestoration = "manual";
  if (!back) { history.replaceState({ y: scrollY }, ""); history.pushState(null, "", url); }
  const other = to.main !== now;
  if (other) {
    onLeave.forEach(f => f());
    now.replaceWith(to.main);
    document.title = to.title;
    if (to.fresh) { to.fresh = false; begin(to.main); }
    // For who reads by ear or by key: on from the top of the new page.
    to.main.tabIndex = -1;
    to.main.focus({ preventScroll: true });
    document.fonts.ready.then(() => dispatchEvent(new Event("resize")));
  }
  const behavior = other || back ? "instant" : "auto", part = url.hash && $(url.hash.slice(1));
  if (back?.y === undefined && part) part.scrollIntoView({ behavior }); else scrollTo({ top: back?.y ?? 0, behavior });
}
const inside = e => {
  const link = e.target.closest?.("a[href]"), url = link && new URL(link.href);
  return url && url.origin === location.origin && url.pathname.endsWith("/") ? url : null;
};
addEventListener("pointerover", e => { const url = inside(e); if (url) page(url.pathname).catch(() => {}); }, { passive: true });
addEventListener("click", e => {
  const url = inside(e);
  if (!url || e.defaultPrevented || e.button || e.ctrlKey || e.metaKey || e.shiftKey || e.altKey) return;
  e.preventDefault();
  go(url).catch(() => { location.href = url; });
});
addEventListener("popstate", e => go(new URL(location), e.state ?? {}).catch(() => location.reload()));
