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
 *   slate.preload([src, …])
 *
 * With prefers-reduced-motion the slate lies flat and its screen changes without a flash.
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

  function apply() {
    slate.style.transform =
      `rotateX(${cur.rx.toFixed(2)}deg) rotateY(${cur.ry.toFixed(2)}deg) rotateZ(${cur.rz.toFixed(2)}deg) scale(${cur.scale.toFixed(4)})`;
    scene.style.setProperty("--ry", cur.ry.toFixed(1));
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
    if (far < 0.04) {
      Object.assign(cur, tgt);
      raf = 0;
      last = 0;
    } else {
      raf = requestAnimationFrame(tick);
    }
    apply();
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

  return { setPose, setScreen, preload: (srcs) => srcs.forEach((s) => s && load(s)) };
}
