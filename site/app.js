/**
 * app.js — the showcase page: one slate (slate3d.js) that the scroll position drives.
 *
 * The page's "scenes", top to bottom: the hero, the demo's chapters (made here from data/showcase.json), Explore.
 * The scene whose top has passed the middle of the reading area is the one the slate shows:
 *   hero      its title card, turned toward the copy
 *   chapter   that chapter's screens, one after another as the chapter scrolls by (its text is held in view meanwhile)
 *   explore   flat, on its Home screen, taking taps: a tile opens that app's walkthrough (also listed beside it)
 * tools/build-site.py writes data/showcase.json; its header says where each part comes from.
 *
 * The page is drawn as an e-ink panel (style.css): how far down the scroll is sets its front light's warmth.
 */
import { createSlate } from "./slate3d.js";

const $ = (id) => document.getElementById(id);
const clamp = (v, lo = 0, hi = 1) => Math.max(lo, Math.min(hi, v));
const esc = (s) => String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
const rich = (s) => esc(s).replace(/\*\*(.+?)\*\*/g, "<strong>$1</strong>");   // (the guide's **names of buttons**)

const HERO_POSE = { ry: -24, rx: 7, rz: 2.5, scale: 0.98 };   // (its screen toward the copy)
const FLAT_POSE = { ry: 0, rx: 0, rz: 0, scale: 1 };

/** The page's front light: cool at the top, amber at the bottom, in the 24 steps of a Kindle's warmth setting
 *  (--warm, 0..1: style.css mixes every colour by it). It needs none of the tour's data. */
function warmth() {
  const root = document.documentElement;
  let level = -1;
  let queued = false;
  function set() {
    queued = false;
    const p = clamp(window.scrollY / Math.max(1, root.scrollHeight - window.innerHeight));
    const t = clamp((p - 0.06) / 0.86);                      // (the hero stays cool; full warmth just before the end)
    const next = Math.round(t * t * (3 - 2 * t) * 24);
    if (next === level) return;
    level = next;
    root.style.setProperty("--warm", (level / 24).toFixed(4));
  }
  const ask = () => { if (!queued) { queued = true; requestAnimationFrame(set); } };
  window.addEventListener("scroll", ask, { passive: true });
  window.addEventListener("resize", ask);
  set();
}

async function main() {
  const demo = $("demo");
  let data;
  try {
    const res = await fetch("data/showcase.json");
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    data = await res.json();
  } catch (err) {
    demo.insertAdjacentHTML("beforeend",
      `<p class="notice">The tour's data didn't load (${esc(err.message)}). Serve this folder over HTTP (for example <code>python3 -m http.server</code> in <code>site/</code>) and reload.</p>`);
    return;
  }

  const slateCol = $("slate-col");
  const slate = createSlate({ scene: $("slate-scene"), slate: $("slate"), img: $("slate-img"), flash: $("slate-flash") });
  const pill = $("stage-pill");
  const label = $("stage-label");
  const narrow = window.matchMedia("(max-width: 899px)");
  const still = window.matchMedia("(prefers-reduced-motion: reduce)");
  const chapters = data.demo_chapters;

  // ---- 1. The demo's chapters ----
  chapters.forEach((ch, i) => {
    const el = document.createElement("article");
    el.className = "chapter scene";
    el.dataset.scene = ch.id;
    el.style.setProperty("--n", ch.frames.length);
    el.innerHTML = `
      <div class="chapter-body">
        <div class="chapter-num"><b>${String(i + 1).padStart(2, "0")}</b><p class="eyebrow">${esc(ch.eyebrow)}</p></div>
        <h2>${esc(ch.title).replace(/-/g, "\u2011")}</h2>
        <p class="chapter-text">${esc(ch.body)}</p>
        <div class="chapter-frames" role="group" aria-label="This chapter's screens"></div>
      </div>`;
    const chips = el.querySelector(".chapter-frames");
    ch.frames.forEach((f, fi) => {
      const b = document.createElement("button");
      b.className = "frame-chip";
      b.textContent = f.label;
      b.addEventListener("click", () => goToFrame(i, fi));
      chips.appendChild(b);
    });
    demo.appendChild(el);
  });

  const scenes = [...document.querySelectorAll(".scene")];   // hero, the chapters, explore
  const LAST = scenes.length - 1;
  const sceneName = (i) => (i === 0 ? "Start" : i === LAST ? "The apps" : `${i}. ${chapters[i - 1].eyebrow.toLowerCase()}`);

  const rail = $("stage-rail");
  scenes.forEach((_, i) => {
    const li = document.createElement("li");
    li.innerHTML = `<button class="rail-btn" title="${esc(sceneName(i))}" aria-label="Go to: ${esc(sceneName(i))}"></button>`;
    li.firstChild.addEventListener("click", () => goToScene(i));
    rail.appendChild(li);
  });
  const railBtns = [...rail.querySelectorAll(".rail-btn")];

  // ---- 2. Where the scroll is: the scene, and the chapter's screen ----
  const barH = () => document.querySelector(".topbar").offsetHeight;
  /** The line (px from the viewport's top) a scene's top passes to become the one shown: the middle of where the copy reads. */
  function anchor() {
    const top = narrow.matches ? barH() + slateCol.offsetHeight : barH();
    return top + (window.innerHeight - top) * (narrow.matches ? 0.45 : 0.5);
  }
  /** How far a chapter's screens have run, 0..1: its last screen holds while its text scrolls away. */
  const frameSpan = (rect) => Math.max(1, rect.height - window.innerHeight * 0.3);

  function scrollToY(y) {
    window.scrollTo({ top: Math.max(0, y), behavior: still.matches ? "auto" : "smooth" });
  }
  function goToFrame(ci, fi) {
    const r = scenes[ci + 1].getBoundingClientRect();
    scrollToY(window.scrollY + r.top + ((fi + 0.5) / chapters[ci].frames.length) * frameSpan(r) - anchor());
  }
  function goToScene(i) {
    if (i === 0) scrollToY(0);
    else if (i === LAST) scrollToY(window.scrollY + scenes[i].getBoundingClientRect().top - anchor() + 40);
    else goToFrame(i - 1, 0);
  }

  let active = -1;        // the scene shown
  let shownKey = "";      // what the slate's screen was last asked for: "hero", "CHAPTER:FRAME", "explore"
  let live = false;       // beside Explore: the slate's screen takes taps

  function setCaption(tag, text) {
    pill.textContent = tag;
    label.textContent = text;
  }

  function update() {
    const a = anchor();
    let idx = 0;
    scenes.forEach((el, i) => { if (el.getBoundingClientRect().top <= a) idx = i; });
    const changed = idx !== active;
    if (changed) {
      active = idx;
      scenes.forEach((el, i) => el.classList.toggle("active", i === idx));
      railBtns.forEach((b, i) => {
        b.classList.toggle("active", i === idx);
        b.classList.toggle("done", i < idx);
        if (i === idx) b.setAttribute("aria-current", "step"); else b.removeAttribute("aria-current");
      });
    }
    const amp = narrow.matches ? 0.55 : 1;   // (less of a turn where the slate is small)

    if (idx === LAST) {
      slate.setPose(FLAT_POSE);
      if (!live) setLive(true);
    } else {
      if (live) setLive(false);
      if (idx === 0) {
        const t = clamp(window.scrollY / Math.max(1, scenes[0].offsetHeight));
        slate.setPose({ ry: (HERO_POSE.ry + 9 * t) * amp, rx: (HERO_POSE.rx - 3 * t) * amp, rz: HERO_POSE.rz * amp, scale: HERO_POSE.scale + 0.02 * t });
        if (shownKey !== "hero") {
          slate.setScreen(data.hero.src, { refresh: shownKey ? "full" : "none", alt: `CyberSlate: ${data.hero.label}` });
          shownKey = "hero";
          setCaption("CS-01", data.hero.label);
          slate.preload([chapters[0].frames[0]?.src]);
        }
      } else {
        const ci = idx - 1;
        const ch = chapters[ci];
        const r = scenes[idx].getBoundingClientRect();
        const p = clamp((a - r.top) / frameSpan(r));
        const n = ch.frames.length;
        const fi = Math.min(n - 1, Math.floor(p * n));
        slate.setPose({ ry: (ch.pose.ry + (0.5 - p) * 7) * amp, rx: ch.pose.rx * amp, rz: ch.pose.rz * amp, scale: ch.pose.scale });
        const key = `${ci}:${fi}`;
        if (key !== shownKey && ch.frames[fi]) {
          const sameChapter = shownKey.startsWith(`${ci}:`);
          slate.setScreen(ch.frames[fi].src, { refresh: sameChapter ? "fast" : "full", alt: `${ch.title} ${ch.frames[fi].label}` });
          shownKey = key;
          setCaption(String(ci + 1).padStart(2, "0"), n > 1 ? `${ch.frames[fi].label} · ${fi + 1}/${n}` : ch.frames[fi].label);
          scenes[idx].querySelectorAll(".frame-chip").forEach((c, i) => {
            c.classList.toggle("active", i === fi);
            c.setAttribute("aria-pressed", i === fi ? "true" : "false");
          });
          slate.preload([ch.frames[fi + 1]?.src, chapters[ci + 1]?.frames[0]?.src, ci === chapters.length - 1 ? data.home_pages[0].image : null]);
        }
      }
    }

    // the top bar's link for where you are
    const installTop = $("install").getBoundingClientRect().top;
    const where = installTop <= a ? "install" : idx === LAST ? "explore" : idx > 0 ? "demo" : "";
    document.querySelectorAll(".nav a[data-nav]").forEach((l) => l.classList.toggle("current", l.dataset.nav === where));
  }

  let queued = false;
  function onScroll() {
    if (queued) return;
    queued = true;
    requestAnimationFrame(() => { queued = false; update(); });
  }

  // ---- 3. Explore: the Home screen's tiles, and an app's walkthrough ----
  const homeHot = $("home-hotspots");
  const walkHot = $("walk-hotspots");
  const panelHome = $("panel-home");
  const panelWalk = $("panel-walk");
  const pageBtns = [...document.querySelectorAll("#home-page-controls .seg-btn[data-page]")];
  const appIndex = $("app-index");

  let homePage = 0;       // the Home page the slate shows (0, 1)
  let openId = null;      // the app whose walkthrough is open
  let step = 0;           // … and its screen
  let builtPage = -1;     // the page the tiles' buttons were last made for
  let hinted = false;     // the tiles have shown once that they take taps

  /** A rectangle given in % of the screen, as % of the button B (also in % of the screen) it is drawn inside. */
  const within = (r, b) => `left:${((r.x - b.x) / b.w) * 100}%;top:${((r.y - b.y) / b.h) * 100}%;width:${(r.w / b.w) * 100}%;height:${(r.h / b.h) * 100}%`;
  const grow = (r, d) => ({ x: r.x - d, y: r.y - d * 0.74, w: r.w + 2 * d, h: r.h + 2 * d * 0.74 });   // (D% of the width, all round)
  const place = (b, r) => Object.assign(b.style, { left: `${r.x}%`, top: `${r.y}%`, width: `${r.w}%`, height: `${r.h}%` });

  /** The tile pressed: its shape inverted for a moment (the Kindle's own tap highlight), then what the tap does. */
  function press(btn, then) {
    if (still.matches) return then();
    btn.classList.add("pressed");
    setTimeout(() => { btn.classList.remove("pressed"); then(); }, 140);
  }

  function buildHomeHotspots() {
    const pg = data.home_pages[homePage];
    homeHot.innerHTML = "";
    pg.tiles.forEach((t, n) => {
      const b = document.createElement("button");
      b.className = "tile-hot";
      b.dataset.app = t.id;
      b.style.setProperty("--n", n);
      place(b, t);
      b.setAttribute("aria-label", `Open ${t.name}`);
      b.innerHTML = `<span class="hot-shape" style="${within(t.icon, t)};border-radius:24%"></span>
        <span class="hot-ring" style="${within(grow(t.icon, 1.1), t)};border-radius:27%"></span>`;
      b.addEventListener("click", () => press(b, () => openApp(t.id)));
      homeHot.appendChild(b);
    });

    const st = data.home.status;
    const cc = document.createElement("button");
    cc.className = "status-hot";
    place(cc, st);
    cc.setAttribute("aria-label", "Open the control center");
    cc.innerHTML = `<span class="hot-shape" style="inset:0;border-radius:11% / 26%"></span><span class="hot-ring" style="inset:-3% -1.5%;border-radius:12% / 27%"></span>`;
    cc.addEventListener("click", () => press(cc, () => openApp("control-center")));
    homeHot.appendChild(cc);

    const dots = document.createElement("button");
    dots.className = "dots-hot";
    place(dots, data.home.dots);
    dots.setAttribute("aria-label", "The other Home page");
    dots.innerHTML = `<span class="hot-ring" style="inset:18% 8%;border-radius:999px"></span>`;
    dots.addEventListener("click", () => setHomePage((homePage + 1) % data.home_pages.length));
    homeHot.appendChild(dots);
    builtPage = homePage;
  }

  /** Everything Explore shows, from the state above: the panels, the slate's buttons, and (beside Explore) its screen. */
  function render(refresh = "full") {
    const app = openId ? data.apps[openId] : null;
    panelHome.hidden = !!app;
    panelWalk.hidden = !app;
    homeHot.hidden = !!app;
    walkHot.hidden = !app;

    if (!app) {
      const pg = data.home_pages[homePage];
      if (builtPage !== homePage) buildHomeHotspots();
      pageBtns.forEach((b) => {
        const on = Number(b.dataset.page) === homePage;
        b.classList.toggle("active", on);
        b.setAttribute("aria-pressed", on ? "true" : "false");
      });
      if (live) {
        slate.setScreen(pg.image, { refresh, alt: `CyberSlate's Home screen, page ${pg.page}: ${pg.label}` });
        setCaption("Home", `Page ${pg.page} · ${pg.label}`);
        slate.preload([data.home_pages[1 - homePage]?.image]);
      }
      return;
    }

    const n = app.steps.length;
    const st = app.steps[step];
    if (live) {
      slate.setScreen(st.image, { refresh, alt: `${app.name}: ${st.title}` });
      setCaption(app.name, n > 1 ? `${st.title} · ${step + 1}/${n}` : st.title);
      slate.preload([app.steps[step + 1]?.image, app.steps[step - 1]?.image]);
    }
    $("walk-category").textContent = app.category;
    $("walk-name").textContent = app.name;
    $("walk-tagline").textContent = app.tagline;
    $("walk-step-counter").textContent = `${st.group ? st.group + " · " : ""}Screen ${step + 1} of ${n}`;
    $("walk-step-title").textContent = st.title;
    $("walk-step-summary").innerHTML = rich(st.summary || (st.bullets.length ? "" : app.intro));
    $("walk-step-bullets").innerHTML = st.bullets.map((b) => `<li>${rich(b)}</li>`).join("");
    $("walk-step-more").innerHTML = rich(st.more || "");
    for (const id of ["walk-prev-btn", "walk-prev-hot"]) $(id).disabled = step === 0;
    for (const id of ["walk-next-btn", "walk-next-hot"]) $(id).disabled = step === n - 1;

    const contents = $("walk-contents");
    if (contents.dataset.app !== app.id) {       // (made once an app: its screens, under their guide page's name)
      contents.dataset.app = app.id;
      contents.innerHTML = "";
      contents.hidden = n < 2;
      let list = null, group = null;
      app.steps.forEach((s, i) => {
        if (!list || s.group !== group) {
          group = s.group;
          const g = document.createElement("div");
          g.className = "contents-group";
          g.innerHTML = `${group ? `<div class="contents-head">${esc(group)}</div>` : ""}<div class="contents-list"></div>`;
          contents.appendChild(g);
          list = g.lastChild;
        }
        const c = document.createElement("button");
        c.className = "contents-chip";
        c.innerHTML = `<i>${i + 1}</i>${esc(s.title)}`;
        c.addEventListener("click", () => setStep(i));
        list.appendChild(c);
      });
    }
    contents.querySelectorAll(".contents-chip").forEach((c, i) => {
      c.classList.toggle("active", i === step);
      if (i === step) c.setAttribute("aria-current", "step"); else c.removeAttribute("aria-current");
    });
  }

  function setLive(on) {
    live = on;
    slateCol.classList.toggle("is-live", on);
    if (!on) return;
    shownKey = "explore";
    render("full");
    if (!hinted && !openId) {          // (once: a ring runs over the tiles, so a finger knows they take taps)
      hinted = true;
      homeHot.classList.add("hint");
      setTimeout(() => homeHot.classList.remove("hint"), 2600);
    }
  }

  /** Explore brought to where its slate takes taps (a card can be tapped while the last chapter still has the slate),
   *  and an opened walkthrough's top into view (its card may have been far down the list). */
  function bringExplore(instant = false) {
    const top = narrow.matches ? barH() + slateCol.offsetHeight : barH();
    const r = $("explore").getBoundingClientRect();
    const w = panelWalk.hidden ? null : panelWalk.getBoundingClientRect();
    let y = null;
    if (r.top > anchor()) y = window.scrollY + r.top - top + 2;
    else if (w && (w.top < top || w.top > window.innerHeight - 160)) y = window.scrollY + w.top - top - 20;
    if (y === null) return;
    if (instant) window.scrollTo({ top: Math.max(0, y), behavior: "instant" }); else scrollToY(y);
  }

  function setHomePage(p) {
    if (p === homePage && !openId) return;
    const wasOpen = !!openId;
    openId = null;
    homePage = p;
    if (wasOpen && location.hash.startsWith("#app=")) history.replaceState(null, "", "#explore");
    render("full");
  }
  function openApp(id, { instant = false } = {}) {
    const app = data.apps[id];
    if (!app || !app.steps.length) return;
    const page = data.home_pages.findIndex((pg) => pg.tiles.some((t) => t.id === id));
    if (page >= 0) homePage = page;       // (closing it comes back to the page its tile is on)
    openId = id;
    step = 0;
    render("full");
    history.replaceState(null, "", `#app=${encodeURIComponent(id)}`);
    bringExplore(instant);
    if (!instant) $("walk-name").focus({ preventScroll: true });
  }
  function closeApp() {
    if (!openId) return;
    openId = null;
    if (location.hash.startsWith("#app=")) history.replaceState(null, "", "#explore");
    render("full");
  }
  function setStep(i) {
    const app = data.apps[openId];
    if (!app) return;
    const next = clamp(i, 0, app.steps.length - 1);
    if (next === step) return;
    step = next;
    render("fast");
  }

  // the list of apps, as Home has them: page 1, page 2, then what has no tile
  const tiled = new Set(data.home_pages.flatMap((pg) => pg.tiles.map((t) => t.id)));
  const groups = [
    ...data.home_pages.map((pg, i) => ({ title: `Page ${pg.page} · ${pg.label}`, outline: i > 0, ids: pg.tiles.map((t) => t.id) })),
    { title: "Everywhere", outline: false, ids: Object.keys(data.apps).filter((id) => !tiled.has(id)) },
  ];
  groups.forEach((g) => {
    const ids = g.ids.filter((id) => data.apps[id]?.steps.length);
    if (!ids.length) return;
    const sec = document.createElement("section");
    sec.className = "app-group" + (g.outline ? " outline" : "");
    sec.innerHTML = `<h3 class="app-group-head">${esc(g.title)}</h3><div class="app-list"></div>`;
    ids.forEach((id) => {
      const app = data.apps[id];
      const b = document.createElement("button");
      b.className = "app-card";
      b.innerHTML = `<span class="app-card-top"><span class="app-card-name">${esc(app.name)}</span>
        <span class="app-card-count">${app.steps.length} screen${app.steps.length > 1 ? "s" : ""}</span></span>
        <span class="app-card-line">${esc(app.tagline)}</span>`;
      b.addEventListener("click", () => openApp(id));
      // (the pointer over a card rings its tile on the slate, when that page is up)
      const lit = (on) => homeHot.querySelector(`[data-app="${id}"]`)?.classList.toggle("lit", on);
      b.addEventListener("pointerenter", () => lit(true));
      b.addEventListener("pointerleave", () => lit(false));
      b.addEventListener("focus", () => lit(true));
      b.addEventListener("blur", () => lit(false));
      sec.lastChild.appendChild(b);
    });
    appIndex.appendChild(sec);
  });

  pageBtns.forEach((b) => b.addEventListener("click", () => setHomePage(Number(b.dataset.page))));
  $("open-cc-btn").addEventListener("click", () => openApp("control-center"));
  $("panel-back-btn").addEventListener("click", closeApp);
  $("walk-back-hot").addEventListener("click", closeApp);
  $("walk-prev-btn").addEventListener("click", () => setStep(step - 1));
  $("walk-next-btn").addEventListener("click", () => setStep(step + 1));
  $("walk-prev-hot").addEventListener("click", () => setStep(step - 1));
  $("walk-next-hot").addEventListener("click", () => setStep(step + 1));

  window.addEventListener("keydown", (e) => {
    if (!live || !openId || e.metaKey || e.ctrlKey || e.altKey) return;
    if (e.key === "Escape") closeApp();
    else if (e.key === "ArrowLeft") setStep(step - 1);
    else if (e.key === "ArrowRight") setStep(step + 1);
    else return;
    e.preventDefault();
  });

  // a sideways swipe on the slate's screen: Home's other page, an app's next or previous screen
  const screen = $("slate-screen");
  let down = null;
  let swiped = false;
  screen.addEventListener("pointerdown", (e) => { down = { x: e.clientX, y: e.clientY }; swiped = false; });
  screen.addEventListener("pointerup", (e) => {
    if (!down || !live) return;
    const dx = e.clientX - down.x, dy = e.clientY - down.y;
    down = null;
    if (Math.abs(dx) < 36 || Math.abs(dx) < 2 * Math.abs(dy)) return;
    swiped = true;
    if (openId) setStep(step + (dx < 0 ? 1 : -1));
    else setHomePage(clamp(homePage + (dx < 0 ? 1 : -1), 0, data.home_pages.length - 1));
  });
  screen.addEventListener("click", (e) => {       // (a swipe isn't also a tap on what was under it)
    if (swiped) { e.stopPropagation(); e.preventDefault(); swiped = false; }
  }, true);

  const copyBtn = $("copy-prompt-btn");
  copyBtn.addEventListener("click", async () => {
    try {
      await navigator.clipboard.writeText($("agent-prompt").textContent);
      copyBtn.textContent = "Copied";
    } catch {
      copyBtn.textContent = "Select & copy";
    }
    setTimeout(() => (copyBtn.textContent = "Copy"), 1800);
  });

  // ---- 4. Start: where the address says (#app=ID, or a section: the chapters above weren't there when it loaded) ----
  render("none");
  function followHash(instant) {
    const deep = location.hash.match(/^#app=([^&]+)/);
    let id = null;
    try { id = deep && decodeURIComponent(deep[1]); } catch { /* (a broken %-escape: no app) */ }
    if (id && data.apps[id]?.steps.length) {
      if (id !== openId) openApp(id, { instant });
      return true;
    }
    return false;
  }
  if (!followHash(true) && location.hash.length > 1) document.getElementById(location.hash.slice(1))?.scrollIntoView({ behavior: "instant" });
  window.addEventListener("hashchange", () => followHash(false));

  window.addEventListener("scroll", onScroll, { passive: true });
  window.addEventListener("resize", onScroll);
  narrow.addEventListener?.("change", onScroll);
  update();
  document.documentElement.classList.add("ready");
}

warmth();
main();
