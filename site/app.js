import { createKindle3D } from "./kindle3d.js";

async function main() {
  const res = await fetch("data/showcase.json");
  const data = await res.json();

  // ---- 1. Build scroll-choreographed Demo chapters ----
  const chaptersCol = document.getElementById("chapters-col");
  const pill = document.getElementById("stage-chapter-pill");
  const frameLabel = document.getElementById("stage-frame-label");

  const kindle3d = await createKindle3D(
    document.getElementById("kindle-canvas"),
    document.getElementById("kindle-css3d"),
    document.getElementById("css-screen-img"),
    document.getElementById("css-flash")
  );

  const chapterEls = [];
  const chapterFrameOverride = new Map();

  data.demo_chapters.forEach((ch, idx) => {
    const el = document.createElement("article");
    el.className = "chapter" + (idx === 0 ? " active" : "");
    el.dataset.idx = String(idx);
    el.innerHTML = `
      <p class="eyebrow">${ch.eyebrow}</p>
      <h2>${ch.title}</h2>
      <p>${ch.body}</p>
      <div class="chapter-frames"></div>
    `;
    const chips = el.querySelector(".chapter-frames");
    if (ch.frames.length > 1) {
      ch.frames.forEach((f, fi) => {
        const b = document.createElement("button");
        b.className = "frame-chip" + (fi === 0 ? " active" : "");
        b.textContent = `Frame ${fi + 1}`;
        b.addEventListener("click", () => {
          chapterFrameOverride.set(idx, fi);
          updateChips(chips, fi);
          kindle3d.setScreen(f, true);
          frameLabel.textContent = `${ch.title} (${fi + 1}/${ch.frames.length})`;
        });
        chips.appendChild(b);
      });
    }
    chaptersCol.appendChild(el);
    chapterEls.push(el);
  });

  function updateChips(container, activeIdx) {
    container.querySelectorAll(".frame-chip").forEach((c, i) => {
      c.classList.toggle("active", i === activeIdx);
    });
  }

  let activeChapter = -1;
  let activeFrameKey = "";

  function onScroll() {
    const vh = window.innerHeight || 800;
    const mid = vh * 0.48;
    let best = 0;
    let bestDist = Infinity;

    chapterEls.forEach((el, i) => {
      const r = el.getBoundingClientRect();
      const center = r.top + r.height / 2;
      const dist = Math.abs(center - mid);
      if (dist < bestDist) {
        bestDist = dist;
        best = i;
      }
    });

    chapterEls.forEach((el, i) => el.classList.toggle("active", i === best));
    const ch = data.demo_chapters[best];
    const r = chapterEls[best].getBoundingClientRect();
    // Normalized progress within the active chapter (0..1)
    const prog = Math.max(0, Math.min(1, (mid - r.top) / Math.max(1, r.height)));

    // Interpolate pose toward next chapter subtly as user scrolls through
    const next = data.demo_chapters[Math.min(best + 1, data.demo_chapters.length - 1)];
    const blend = Math.max(0, (prog - 0.55) / 0.45) * 0.35;
    const lerp = (a, b, k) => a + (b - a) * k;
    kindle3d.setPose(
      lerp(ch.camera.rotY, next.camera.rotY, blend),
      lerp(ch.camera.rotX, next.camera.rotX, blend),
      lerp(ch.camera.rotZ, next.camera.rotZ, blend),
      lerp(ch.camera.scale, next.camera.scale, blend)
    );

    const fIdx = chapterFrameOverride.has(best)
      ? chapterFrameOverride.get(best)
      : Math.min(ch.frames.length - 1, Math.floor(prog * ch.frames.length));
    const key = `${best}:${fIdx}`;
    if (key !== activeFrameKey && ch.frames[fIdx]) {
      const flash = activeChapter !== -1;
      activeChapter = best;
      activeFrameKey = key;
      kindle3d.setScreen(ch.frames[fIdx], flash);
      pill.textContent = ch.eyebrow.split("·")[0].trim();
      frameLabel.textContent = ch.frames.length > 1
        ? `${ch.eyebrow.split("·")[1]?.trim() || ch.title} · ${fIdx + 1}/${ch.frames.length}`
        : (ch.eyebrow.split("·")[1]?.trim() || ch.title);
      const chips = chapterEls[best].querySelector(".chapter-frames");
      if (chips) updateChips(chips, fIdx);
    }
  }

  window.addEventListener("scroll", onScroll, { passive: true });
  onScroll();

  // ---- 2. Interactive Settled Home Screen & Walkthroughs ----
  const screenImg = document.getElementById("interactive-img");
  const screenFlash = document.getElementById("interactive-flash");
  const homeHotspots = document.getElementById("home-hotspots");
  const walkHotspots = document.getElementById("walk-hotspots");
  const pageControls = document.getElementById("home-page-controls");
  const panelHome = document.getElementById("panel-home");
  const panelWalk = document.getElementById("panel-walk");
  const quickList = document.getElementById("quick-app-list");

  let homePage = 0;
  let openAppId = null;
  let stepIndex = 0;

  function triggerFlash() {
    screenFlash.classList.remove("flash-run");
    void screenFlash.offsetWidth;
    screenFlash.classList.add("flash-run");
  }

  function renderHome(pageIdx, flash = true) {
    openAppId = null;
    homePage = pageIdx;
    const pg = data.home_pages[homePage];
    if (flash) triggerFlash();
    screenImg.src = pg.image;
    screenImg.alt = `CyberSlate Home Screen — ${pg.label}`;

    homeHotspots.hidden = false;
    walkHotspots.hidden = true;
    panelHome.hidden = false;
    panelWalk.hidden = true;
    pageControls.hidden = false;

    pageControls.querySelectorAll(".page-btn[data-page]").forEach((btn) => {
      btn.classList.toggle("active", Number(btn.dataset.page) === homePage);
    });

    homeHotspots.innerHTML = "";
    // Status box -> Control Center
    const statusBtn = document.createElement("button");
    statusBtn.className = "status-hot";
    statusBtn.title = "Open Control Center";
    statusBtn.setAttribute("aria-label", "Open Control Center");
    statusBtn.addEventListener("click", () => openApp("control-center"));
    homeHotspots.appendChild(statusBtn);

    // App tiles
    pg.tiles.forEach((t) => {
      const btn = document.createElement("button");
      btn.className = "tile-hot";
      btn.style.left = `${t.x}%`;
      btn.style.top = `${t.y}%`;
      btn.style.width = `${t.w}%`;
      btn.style.height = `${t.h}%`;
      btn.title = `Open ${t.name} walkthrough`;
      btn.setAttribute("aria-label", `Open ${t.name} walkthrough`);
      btn.addEventListener("click", () => openApp(t.id));
      homeHotspots.appendChild(btn);
    });

    // Bottom page dots -> flip page
    const dotsBtn = document.createElement("button");
    dotsBtn.className = "dots-hot";
    dotsBtn.title = "Switch Home Page";
    dotsBtn.setAttribute("aria-label", "Switch Home Page");
    dotsBtn.addEventListener("click", () => renderHome((homePage + 1) % data.home_pages.length, true));
    homeHotspots.appendChild(dotsBtn);

    if (location.hash.startsWith("#app=")) {
      history.replaceState(null, "", "#explore");
    }
  }

  function renderStep(idx, flash = true) {
    const app = data.apps[openAppId];
    if (!app || !app.steps.length) return;
    stepIndex = Math.max(0, Math.min(app.steps.length - 1, idx));
    const st = app.steps[stepIndex];

    if (flash) triggerFlash();
    screenImg.src = st.image;
    screenImg.alt = `${app.name} — ${st.title}`;

    document.getElementById("walk-category").textContent = app.category;
    document.getElementById("walk-name").textContent = app.name;
    document.getElementById("walk-tagline").textContent = app.tagline;
    document.getElementById("walk-step-counter").textContent = `Screen ${stepIndex + 1} of ${app.steps.length}`;
    document.getElementById("walk-step-title").textContent = st.title;
    document.getElementById("walk-step-summary").textContent = st.summary || app.intro;

    const ul = document.getElementById("walk-step-bullets");
    ul.innerHTML = "";
    (st.bullets || []).forEach((b) => {
      const li = document.createElement("li");
      li.textContent = b;
      ul.appendChild(li);
    });

    document.getElementById("walk-prev-btn").disabled = stepIndex === 0;
    document.getElementById("walk-next-btn").disabled = stepIndex === app.steps.length - 1;

    const dots = document.getElementById("walk-dots");
    dots.innerHTML = "";
    app.steps.forEach((s, i) => {
      const d = document.createElement("button");
      d.className = "walk-dot" + (i === stepIndex ? " active" : "");
      d.title = s.title;
      d.setAttribute("aria-label", `Screen ${i + 1}: ${s.title}`);
      d.addEventListener("click", () => renderStep(i, true));
      dots.appendChild(d);
    });
  }

  function openApp(appId) {
    if (!data.apps[appId] || !data.apps[appId].steps.length) return;
    openAppId = appId;
    homeHotspots.hidden = true;
    walkHotspots.hidden = false;
    panelHome.hidden = true;
    panelWalk.hidden = false;
    pageControls.hidden = true;
    renderStep(0, true);
    history.replaceState(null, "", `#app=${encodeURIComponent(appId)}`);
  }

  // Quick app chips in the guide panel
  Object.values(data.apps).forEach((app) => {
    const chip = document.createElement("button");
    chip.className = "quick-app-chip";
    chip.textContent = app.name;
    chip.addEventListener("click", () => openApp(app.id));
    quickList.appendChild(chip);
  });

  // Page switch buttons
  pageControls.querySelectorAll(".page-btn[data-page]").forEach((btn) => {
    btn.addEventListener("click", () => renderHome(Number(btn.dataset.page), true));
  });
  document.getElementById("open-cc-btn").addEventListener("click", () => openApp("control-center"));

  // Walkthrough navigation controls
  document.getElementById("panel-back-btn").addEventListener("click", () => renderHome(homePage, true));
  document.getElementById("walk-back-hot").addEventListener("click", () => renderHome(homePage, true));
  document.getElementById("walk-prev-btn").addEventListener("click", () => renderStep(stepIndex - 1, true));
  document.getElementById("walk-next-btn").addEventListener("click", () => renderStep(stepIndex + 1, true));
  document.getElementById("walk-prev-hot").addEventListener("click", () => renderStep(stepIndex - 1, true));
  document.getElementById("walk-next-hot").addEventListener("click", () => {
    const app = data.apps[openAppId];
    if (app && stepIndex < app.steps.length - 1) renderStep(stepIndex + 1, true);
  });

  window.addEventListener("keydown", (e) => {
    if (!openAppId) return;
    if (e.key === "Escape") renderHome(homePage, true);
    else if (e.key === "ArrowLeft") renderStep(stepIndex - 1, true);
    else if (e.key === "ArrowRight") renderStep(stepIndex + 1, true);
  });

  // Copy agent prompt button
  const copyBtn = document.getElementById("copy-prompt-btn");
  copyBtn.addEventListener("click", async () => {
    const text = document.getElementById("agent-prompt").textContent;
    try {
      await navigator.clipboard.writeText(text);
      copyBtn.textContent = "Copied!";
      setTimeout(() => (copyBtn.textContent = "Copy"), 1600);
    } catch {
      copyBtn.textContent = "Select & copy";
    }
  });

  // Initial state (supports #app=<id> deep links)
  renderHome(0, false);
  const hashMatch = location.hash.match(/^#app=([^&]+)/);
  if (hashMatch && data.apps[decodeURIComponent(hashMatch[1])]) {
    openApp(decodeURIComponent(hashMatch[1]));
    document.getElementById("explore").scrollIntoView({ behavior: "instant" });
  }
}

main();
