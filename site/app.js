/**
 * app.js — the showcase page: one slate (slate3d.js) that the scroll position drives.
 *
 * The page's "scenes", top to bottom: the hero, the demo's chapters (made here from data/showcase.json), Explore.
 * Each is a screenful the scroll settles on (settle(), below). The scene whose top has passed the middle of the
 * reading area is the one the slate shows, and it flies there (to the copy's other side when the chapter says so):
 *   hero      its title card, turned toward the copy
 *   chapter   that chapter's screens, played one after another as if the app were running: where a finger goes for
 *             the next one is shown on the slate (a frame's "next": a tap, a swipe, the power button) and done for
 *             you after a few seconds; a tap anywhere on the screen does it now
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

const DWELL = 2600;          // ms a screen of the demo stays before the next
const DWELL_HINT = 3600;     // … when a finger is showing what to do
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
    el.className = "chapter scene" + (ch.pose.ry > 0 ? " slate-left" : "");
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

  // ---- 2. Where the scroll is: the scene the slate is beside ----
  const journey = $("journey");
  const stageFoot = document.querySelector(".stage-foot");
  const hint = $("stage-hint");
  const finger = $("slate-finger");
  const playBtn = $("stage-play");
  const barH = () => document.querySelector(".topbar").offsetHeight;
  /** Where a scene's top settles (px from the viewport's top): under the bar, and under the pinned slate on a narrow screen. */
  const restTop = () => (narrow.matches ? barH() + slateCol.offsetHeight : barH());
  /** The line a scene's top passes to become the one shown: the middle of where the copy reads. */
  function anchor() {
    const top = restTop();
    return top + (window.innerHeight - top) * (narrow.matches ? 0.45 : 0.5);
  }
  /** How far the slate and a chapter's copy go to change places (style.css: .slate-col.left, .chapter.slate-left). */
  function measure() {
    const gap = parseFloat(getComputedStyle(journey).columnGap) || 0;
    journey.style.setProperty("--slate-shift", `${-(document.querySelector(".copy-col").offsetWidth + gap)}px`);
    journey.style.setProperty("--copy-shift", `${slateCol.offsetWidth + gap}px`);
  }
  const slateLeft = (i) => i > 0 && i < LAST && chapters[i - 1].pose.ry > 0;

  function scrollToY(y) {
    window.scrollTo({ top: Math.max(0, y), behavior: still.matches ? "auto" : "smooth" });
  }
  function goToScene(i) {
    scrollToY(i === 0 ? 0 : window.scrollY + scenes[i].getBoundingClientRect().top - restTop());
  }

  let active = -1;        // the scene shown
  let shownKey = "";      // what the slate's screen was last asked for: "hero", "CHAPTER:FRAME", "explore"
  let live = false;       // beside Explore: the slate's screen takes taps

  function setCaption(tag, text) {
    pill.textContent = tag;
    label.textContent = text;
  }

  // ---- 2a. A chapter playing: its screens one after another, and the finger that leads from each to the next ----
  const demoState = {
    ci: -1,           // the chapter playing (-1: none)
    fi: 0,            // … and its screen
    gen: 0,           // (goes up whenever what plays changes: a gesture that ends after that does nothing)
    timer: 0,         // the next screen's
    showTimer: 0,     // the first screen's, held back until a flight has the slate's back to us
    paused: false,    // the pause button: screens change only by a tap
    want: null,       // { ci, fi, until }: a screen asked for in a chapter the scroll is on its way to
  };
  const wait = (ms) => new Promise((ok) => setTimeout(ok, ms));

  /** The finger where FRAME's "next" starts (a swipe's keeps running along its path), and the words under the slate. */
  function setHint(next, more) {
    finger.className = "finger";
    hint.textContent = next ? next.how : more ? "Tap the screen for the next" : "";
    hint.classList.toggle("quiet", !next);
    stageFoot.classList.toggle("has-hint", !!next);
    if (!next) return;
    const [x0, y0, x1 = x0, y1 = y0] = next.swipe || next.tap || next.press;
    Object.assign(finger.style, { left: `${x0}%`, top: `${y0}%` });
    for (const [k, v] of [["--x0", x0], ["--y0", y0], ["--x1", x1], ["--y1", y1]]) finger.style.setProperty(k, `${v}%`);
    void finger.offsetWidth;      // (the animation from its start)
    finger.classList.add(next.swipe ? "swipe" : next.press ? "press" : "tap");
  }

  /** The gesture done: a swipe runs its path once, a tap or the button goes down. AT: where a tap landed (% of the
   *  screen) on a screen with nothing to show, which gets its own mark. */
  async function playGesture(next, at) {
    if (still.matches) return;
    if (next?.swipe) {
      finger.className = "finger swipe";
      void finger.offsetWidth;
      finger.classList.add("go");
      await wait(600);
    } else if (next || at) {
      if (!next) Object.assign(finger.style, { left: `${at[0]}%`, top: `${at[1]}%` });
      finger.className = "finger down";
      await wait(next ? 260 : 150);
    }
  }

  function showFrame(ci, fi, refresh) {
    const ch = chapters[ci];
    const f = ch.frames[fi];
    const n = ch.frames.length;
    slate.setScreen(f.src, { refresh, alt: `${ch.title} ${f.label}` });
    shownKey = `${ci}:${fi}`;
    setCaption(String(ci + 1).padStart(2, "0"), n > 1 ? `${f.label} · ${fi + 1}/${n}` : f.label);
    setHint(f.next, n > 1);
    scenes[ci + 1].querySelectorAll(".frame-chip").forEach((c, i) => {
      c.classList.toggle("active", i === fi);
      c.setAttribute("aria-pressed", i === fi ? "true" : "false");
    });
    slate.preload([ch.frames[(fi + 1) % n].src]);
  }

  /** The next screen in a while, unless paused, hidden, or asked to keep still. */
  function schedule() {
    clearTimeout(demoState.timer);
    if (demoState.ci < 0 || demoState.paused || still.matches || document.hidden) return;
    const f = chapters[demoState.ci].frames[demoState.fi];
    if (chapters[demoState.ci].frames.length > 1) demoState.timer = setTimeout(() => advance(), f.next ? DWELL_HINT : DWELL);
  }

  /** On to the chapter's next screen (after its last, its first): the gesture, then the screen. */
  async function advance(at = null) {
    const d = demoState;
    if (d.ci < 0) return;
    clearTimeout(d.timer);
    const gen = ++d.gen;
    const ch = chapters[d.ci];
    const f = ch.frames[d.fi];
    await playGesture(f.next, at);
    if (gen !== d.gen) return;
    d.fi = (d.fi + 1) % ch.frames.length;
    showFrame(d.ci, d.fi, d.fi === 0 || f.next?.swipe || f.next?.press ? "full" : "fast");
    schedule();
  }

  function leaveDemo() {
    const d = demoState;
    clearTimeout(d.timer);
    clearTimeout(d.showTimer);
    d.ci = -1;
    d.gen++;
    slateCol.classList.remove("is-demo");
    setHint(null, false);
  }

  /** The slate arrives beside chapter CI. FLIPPED: it is turning right round on the way, so its first screen is
   *  put up while its back is to us. */
  function enterChapter(ci, flipped) {
    leaveDemo();
    const d = demoState;
    d.ci = ci;
    const w = d.want;
    d.fi = w?.ci === ci && performance.now() < w.until ? w.fi : 0;
    if (w?.ci === ci) d.want = null;
    slateCol.classList.add("is-demo");
    slate.preload([chapters[ci].frames[d.fi].src]);
    const show = () => { showFrame(ci, d.fi, flipped ? "none" : "full"); schedule(); };
    if (flipped && !still.matches) d.showTimer = setTimeout(show, 430); else show();
  }

  /** A chapter's screen, from its chips: now when the slate is beside that chapter, else once the scroll gets there. */
  function goToFrame(ci, fi) {
    const d = demoState;
    if (d.ci !== ci) {
      d.want = { ci, fi, until: performance.now() + 5000 };
      goToScene(ci + 1);
      return;
    }
    clearTimeout(d.timer);
    clearTimeout(d.showTimer);
    d.gen++;
    d.fi = fi;
    showFrame(ci, fi, "fast");
    schedule();
  }

  $("demo-next-hot").addEventListener("click", (e) => {
    const r = e.currentTarget;
    // (a key press has no place; offsetX/Y are the button's own, however the slate is turned)
    advance(e.detail ? [(e.offsetX / r.offsetWidth) * 100, (e.offsetY / r.offsetHeight) * 100] : null);
  });
  playBtn.addEventListener("click", () => {
    demoState.paused = !demoState.paused;
    playBtn.setAttribute("aria-pressed", demoState.paused ? "true" : "false");
    playBtn.setAttribute("aria-label", demoState.paused ? "Play the demo" : "Pause the demo");
    schedule();
  });
  document.addEventListener("visibilitychange", schedule);

  function update() {
    const a = anchor();
    let idx = 0;
    scenes.forEach((el, i) => { if (el.getBoundingClientRect().top <= a) idx = i; });
    const changed = idx !== active;
    let flipped = false;      // the slate changes sides for this scene, turning right round on the way
    if (changed) {
      const left = slateLeft(idx);
      flipped = active >= 0 && !narrow.matches && left !== slateCol.classList.contains("left");
      slateCol.classList.toggle("left", left);
      if (active >= 0) slate.fly?.({   // (?.: a cached slate3d.js from before it could fly)
        spin: flipped ? (left ? -1 : 1) : 0 });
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
      if (changed) leaveDemo();
      slate.setPose(FLAT_POSE);
      if (!live) setLive(true);
    } else {
      if (live) setLive(false);
      if (idx === 0) {
        if (changed) leaveDemo();
        const t = clamp(window.scrollY / Math.max(1, scenes[0].offsetHeight));
        slate.setPose({ ry: (HERO_POSE.ry + 9 * t) * amp, rx: (HERO_POSE.rx - 3 * t) * amp, rz: HERO_POSE.rz * amp, scale: HERO_POSE.scale + 0.02 * t });
        if (shownKey !== "hero") {
          slate.setScreen(data.hero.src, { refresh: shownKey ? "full" : "none", alt: `CyberSlate: ${data.hero.label}` });
          shownKey = "hero";
          setCaption("CS-01", data.hero.label);
          slate.preload([chapters[0].frames[0]?.src]);
        }
      } else {
        const ch = chapters[idx - 1];
        slate.setPose({ ry: ch.pose.ry * amp, rx: ch.pose.rx * amp, rz: ch.pose.rz * amp, scale: ch.pose.scale });
        if (changed) {
          enterChapter(idx - 1, flipped);
          slate.preload([chapters[idx]?.frames[0]?.src, idx === chapters.length ? data.home_pages[0].image : null]);
        }
      }
    }

    // the top bar's link for where you are
    const installTop = $("install").getBoundingClientRect().top;
    const where = installTop <= a ? "install" : idx === LAST ? "explore" : idx > 0 ? "demo" : "";
    document.querySelectorAll(".nav a[data-nav]").forEach((l) => l.classList.toggle("current", l.dataset.nav === where));
  }

  let queued = false;
  let lastY = window.scrollY;
  let goingDown = true;
  let settleTimer = 0;
  let touching = false;
  let restedAt = window.scrollY;      // where the scroll last came to rest
  function onScroll() {
    if (window.scrollY !== lastY) goingDown = window.scrollY > lastY;
    lastY = window.scrollY;
    clearTimeout(settleTimer);
    settleTimer = setTimeout(settle, 150);
    if (queued) return;
    queued = true;
    requestAnimationFrame(() => { queued = false; update(); });
  }

  // ---- 2b. The scroll settles on a scene: let go between two, and it goes on to the one you were heading for ----
  /** Where each scene's top is at rest, as a scroll position. */
  const restYs = () => scenes.map((el) => Math.round(window.scrollY + el.getBoundingClientRect().top - restTop()));
  function settle() {
    if (still.matches || touching) return;       // (a finger still down: its lift asks again)
    const ys = restYs();
    const y = window.scrollY;
    const from = restedAt;
    restedAt = y;
    if (y >= ys[LAST] - 2) return;                // Explore and below scroll freely
    const room = window.innerHeight - restTop();
    let i = 0;
    while (i < LAST - 1 && y >= ys[i + 1]) i++;
    const end = Math.max(ys[i], ys[i + 1] - room);   // (a scene taller than the window scrolls freely to its end)
    if (y <= end + 2) return;
    const part = (y - end) / (ys[i + 1] - end);       // how far over the edge between scene i and the next
    // from one of the two: a tenth of the way is enough to go on; from farther off (a long flick): the nearer
    const beside = from >= ys[i] - 2 && from <= ys[i + 1] + 2;
    const next = !beside ? part > 0.5 : goingDown ? part > 0.1 : part > 0.9;
    const to = next ? ys[i + 1] : end;
    restedAt = to;
    if (Math.abs(to - y) > 2) scrollToY(to);
  }
  window.addEventListener("touchstart", () => { touching = true; }, { passive: true });
  for (const ev of ["touchend", "touchcancel"]) {
    window.addEventListener(ev, (e) => {
      touching = e.touches.length > 0;
      if (!touching) { clearTimeout(settleTimer); settleTimer = setTimeout(settle, 150); }
    }, { passive: true });
  }
  // the keys that scroll go a scene at a time while the scenes are screenfuls (a small step would only settle back)
  window.addEventListener("keydown", (e) => {
    if (still.matches || e.metaKey || e.ctrlKey || e.altKey || e.defaultPrevented) return;
    const t = e.target;
    if (t instanceof Element && t.closest("input, textarea, select, [contenteditable]")) return;
    const down = e.key === "ArrowDown" || e.key === "PageDown" || (e.key === " " && !e.shiftKey && !t.closest?.("button, a"));
    const up = e.key === "ArrowUp" || e.key === "PageUp" || (e.key === " " && e.shiftKey && !t.closest?.("button, a"));
    if (!down && !up) return;
    const ys = restYs();
    const y = window.scrollY;
    if (y > ys[LAST] + 2) return;                                     // inside Explore and below: the browser's own
    const room = window.innerHeight - restTop();
    const endOf = (k) => Math.max(ys[k], ys[k + 1] - room);           // (a scene taller than the window scrolls to here)
    let i = 0;
    while (i < LAST && y >= ys[i + 1] - 2) i++;
    let to;
    if (down) {
      if (i >= LAST || y < endOf(i) - 2) return;
      to = ys[i + 1];
    } else if (y > ys[i] + 2) {
      if (i >= LAST || y <= endOf(i) + 2) return;
      to = endOf(i);
    } else {
      if (i === 0) return;
      to = endOf(i - 1);
    }
    e.preventDefault();
    scrollToY(to);
  });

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
  window.addEventListener("resize", () => { measure(); onScroll(); });   // (… and settles again)
  narrow.addEventListener?.("change", onScroll);
  measure();
  update();
  document.documentElement.classList.add("ready");
}

warmth();
main();
