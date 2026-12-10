/**
 * slate3d.js — the page's one Kindle: plain elements turned in 3D by CSS (no WebGL, no library, nothing fetched).
 *
 * The slate is a face (the bezel, with the screen in it) over a stack of slices that make its thickness; its screen is
 * an <img>, so the screenshots stay sharp and the buttons laid over them (app.js) keep working at any angle.
 *
 *   const slate = createSlate({ scene, slate, img, flash });
 *   slate.setPose({ ry, rx, rz, scale })      degrees; eased toward, a frame at a time, and at rest when it gets there
 *   slate.setScreen(src, { refresh, alt })    refresh: "full" (black, white, the picture: a new place), "fast" (a grey
 *                                             blink: the next screen of the same place), "none"
 *   slate.fly({ spin })                       a flight, over whatever the pose does meanwhile: it lifts off, banks and
 *                                             lands; spin -1 | 1 turns it once right round on the way (to the left,
 *                                             to the right), 0 is a hop
 *   slate.preload([src, …])
 *
 * With prefers-reduced-motion the slate lies flat, doesn't fly, and its screen changes without a flash.
 */

const SLICES = 14;

export function createSlate({ scene, slate, img, flash }) {
  const still = window.matchMedia("(prefers-reduced-motion: reduce)");

  // the body: slices from just behind the face (--i near 0) to the back (--i: 1)
  const body = document.createDocumentFragment();
  for (let i = SLICES; i >= 1; i--) {
    const s = document.createElement("div");
    s.className = "slate-edge";
    s.style.setProperty("--i", (i / SLICES).toFixed(3));
    body.appendChild(s);
  }
  slate.prepend(body);

  const cur = { ry: 0, rx: 0, rz: 0, scale: 1 };
  const tgt = { ...cur };
  let raf = 0;
  let last = 0;
  let hop = null;         // a flight under way: { t0, dur, spin, lift (px) }

  /** The pose, and over it the flight at H (0..1 of its time): up and down again, a bank, and SPIN turns. */
  function apply(h = 0, spin = 0, lift = 0) {
    const arc = Math.sin(Math.PI * h);                 // (0 → 1 → 0: how far off the ground)
    const ease = h * h * (3 - 2 * h);
    const ry = cur.ry + spin * 360 * ease;
    const rx = cur.rx + arc * (spin ? 10 : 6);
    const rz = cur.rz + (spin ? -spin * 9 * arc : 5 * Math.sin(2 * Math.PI * h) * (1 - h));
    const scale = cur.scale * (1 + arc * (spin ? 0.07 : 0.035));
    slate.style.transform =
      `translateY(${(-arc * lift).toFixed(1)}px) rotateX(${rx.toFixed(2)}deg) rotateY(${ry.toFixed(2)}deg) rotateZ(${rz.toFixed(2)}deg) scale(${scale.toFixed(4)})`;
    scene.style.setProperty("--ry", cur.ry.toFixed(1));
    scene.style.setProperty("--lift", arc.toFixed(3));
  }

  function tick(now) {
    const dt = Math.min(64, now - (last || now - 16));
    last = now;
    const k = 1 - Math.exp(-dt / 130);
    let far = 0;
    for (const key of ["ry", "rx", "rz", "scale"]) {
      const d = tgt[key] - cur[key];
      cur[key] += d * k;
      far = Math.max(far, Math.abs(d) * (key === "scale" ? 100 : 1));
    }
    let h = 0;
    const flight = hop;
    if (hop) {
      hop.t0 ||= now;
      h = Math.min(1, (now - hop.t0) / hop.dur);
      if (h >= 1) { hop = null; h = 0; }
    }
    if (far < 0.04 && !hop) {
      Object.assign(cur, tgt);
      raf = 0;
      last = 0;
    } else {
      raf = requestAnimationFrame(tick);
    }
    apply(h, flight?.spin ?? 0, flight?.lift ?? 0);
  }

  function fly({ spin = 0, dur = 950 } = {}) {
    if (still.matches || hop) return;       // (one under way finishes: scrolling past several scenes is one flight)
    hop = { t0: 0, dur: spin ? dur : dur * 0.7, spin, lift: scene.offsetHeight * (spin ? 0.085 : 0.05) };
    if (!raf) raf = requestAnimationFrame(tick);
  }

  function setPose(pose, { now = false } = {}) {
    const p = still.matches ? { ry: 0, rx: 0, rz: 0, scale: 1 } : pose;
    tgt.ry = p.ry ?? 0;
    tgt.rx = p.rx ?? 0;
    tgt.rz = p.rz ?? 0;
    tgt.scale = p.scale ?? 1;
    if (now || still.matches) {
      Object.assign(cur, tgt);
      apply();
    } else if (!raf) {
      raf = requestAnimationFrame(tick);
    }
  }

  // pictures: each fetched and decoded once, shown only when ready (so the screen never goes blank between two)
  const loads = new Map();
  function load(src) {
    if (!loads.has(src)) {
      const im = new Image();
      im.decoding = "async";
      im.src = src;
      loads.set(src, (im.decode ? im.decode() : new Promise((ok) => (im.onload = ok))).then(() => true, () => false));
    }
    return loads.get(src);
  }

  let shown = "";
  let asked = 0;
  async function setScreen(src, { refresh = "full", alt = "" } = {}) {
    if (!src) return;
    img.alt = alt;
    if (src === shown) return;
    shown = src;
    const mine = ++asked;
    await load(src);
    if (mine !== asked) return;       // (a later screen was asked for while this one loaded)
    img.src = src;
    flash.classList.remove("full", "fast");
    if (refresh !== "none" && !still.matches) {
      void flash.offsetWidth;         // (restart the animation)
      flash.classList.add(refresh === "fast" ? "fast" : "full");
    }
  }

  still.addEventListener?.("change", () => setPose(tgt, { now: true }));
  apply();

  return { setPose, setScreen, fly, preload: (srcs) => srcs.forEach((s) => s && load(s)) };
}
