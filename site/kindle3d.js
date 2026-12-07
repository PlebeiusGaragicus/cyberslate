/**
 * kindle3d.js — Scroll-driven 3D Kindle Basic 2024 renderer.
 *
 * Uses Three.js (loaded via ES module) to render a procedural matte-black Kindle
 * with chamfered bezel, recessed e-ink display, metallic bottom power button,
 * and dynamic CanvasTexture with realistic e-ink flash transitions.
 * Automatically falls back to a crisp CSS 3D hardware view if WebGL/CDN is unavailable
 * or prefers-reduced-motion is enabled.
 */

export async function createKindle3D(canvas, cssRoot, cssImg, cssFlash) {
  const reducedMotion = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  const imgCache = new Map();

  function loadImage(src) {
    if (imgCache.has(src)) return imgCache.get(src);
    const p = new Promise((resolve) => {
      const img = new Image();
      img.onload = () => resolve(img);
      img.onerror = () => resolve(null);
      img.src = src;
    });
    imgCache.set(src, p);
    return p;
  }

  // Fallback CSS 3D controller
  function makeCssController() {
    canvas.hidden = true;
    cssRoot.hidden = false;
    let curSrc = "";
    return {
      isWebGL: false,
      setPose(rotY, rotX, rotZ, scale) {
        if (reducedMotion) {
          cssRoot.style.transform = "none";
          return;
        }
        const ry = (rotY * 180 / Math.PI).toFixed(2);
        const rx = (rotX * 180 / Math.PI).toFixed(2);
        const rz = (rotZ * 180 / Math.PI).toFixed(2);
        cssRoot.style.transform = `scale(${scale.toFixed(3)}) rotateY(${ry}deg) rotateX(${rx}deg) rotateZ(${rz}deg)`;
      },
      async setScreen(src, flash = true) {
        if (!src || src === curSrc) return;
        curSrc = src;
        if (flash && !reducedMotion) {
          cssFlash.classList.remove("flash-run");
          void cssFlash.offsetWidth;
          cssFlash.classList.add("flash-run");
        }
        cssImg.src = src;
      },
    };
  }

  if (reducedMotion) return makeCssController();

  let THREE;
  try {
    THREE = await import("https://unpkg.com/three@0.170.0/build/three.module.js");
  } catch {
    return makeCssController();
  }

  let renderer;
  try {
    renderer = new THREE.WebGLRenderer({ canvas, antialias: true, alpha: true });
    renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    renderer.toneMapping = THREE.ACESFilmicToneMapping;
    renderer.toneMappingExposure = 1.08;
  } catch {
    return makeCssController();
  }

  const scene = new THREE.Scene();
  const camera = new THREE.PerspectiveCamera(32, 4 / 5, 0.1, 100);
  camera.position.set(0, 0.05, 6.4);

  // Studio lights
  const amb = new THREE.AmbientLight(0xffffff, 0.95);
  const key = new THREE.DirectionalLight(0xfffcf5, 1.35);
  key.position.set(3.2, 4.5, 5.0);
  const rim = new THREE.DirectionalLight(0xdde6ff, 0.75);
  rim.position.set(-4.0, 1.5, -2.5);
  const fill = new THREE.DirectionalLight(0xffffff, 0.45);
  fill.position.set(0, -3.5, 3.0);
  scene.add(amb, key, rim, fill);

  // Kindle Basic 2024 proportions (~108.6mm x 157.8mm x 8.0mm)
  const W = 2.24, H = 3.24, D = 0.16, R = 0.17;
  const shape = new THREE.Shape();
  shape.moveTo(-W / 2 + R, -H / 2);
  shape.lineTo(W / 2 - R, -H / 2);
  shape.quadraticCurveTo(W / 2, -H / 2, W / 2, -H / 2 + R);
  shape.lineTo(W / 2, H / 2 - R);
  shape.quadraticCurveTo(W / 2, H / 2, W / 2 - R, H / 2);
  shape.lineTo(-W / 2 + R, H / 2);
  shape.quadraticCurveTo(-W / 2, H / 2, -W / 2, H / 2 - R);
  shape.lineTo(-W / 2, -H / 2 + R);
  shape.quadraticCurveTo(-W / 2, -H / 2, -W / 2 + R, -H / 2);

  const bodyGeo = new THREE.ExtrudeGeometry(shape, {
    depth: D,
    bevelEnabled: true,
    bevelSegments: 5,
    steps: 1,
    bevelSize: 0.035,
    bevelThickness: 0.035,
  });
  bodyGeo.center();

  const bodyMat = new THREE.MeshStandardMaterial({
    color: 0x1a1b1e,
    roughness: 0.68,
    metalness: 0.08,
  });
  const kindleGroup = new THREE.Group();
  const bodyMesh = new THREE.Mesh(bodyGeo, bodyMat);
  kindleGroup.add(bodyMesh);

  // Subtle recessed screen bezel border
  const SW = 1.92, SH = 2.59; // exact 758:1024 aspect ratio
  const screenY = 0.12;
  const bezelGeo = new THREE.PlaneGeometry(SW + 0.05, SH + 0.05);
  const bezelMat = new THREE.MeshStandardMaterial({ color: 0x0a0b0c, roughness: 0.55 });
  const bezelMesh = new THREE.Mesh(bezelGeo, bezelMat);
  bezelMesh.position.set(0, screenY, D / 2 + 0.036);
  kindleGroup.add(bezelMesh);

  // Dynamic e-ink canvas texture
  const texCanvas = document.createElement("canvas");
  texCanvas.width = 758;
  texCanvas.height = 1024;
  const ctx = texCanvas.getContext("2d");
  ctx.fillStyle = "#f4f3ee";
  ctx.fillRect(0, 0, 758, 1024);

  const screenTex = new THREE.CanvasTexture(texCanvas);
  screenTex.colorSpace = THREE.SRGBColorSpace;
  screenTex.anisotropy = 4;

  const screenGeo = new THREE.PlaneGeometry(SW, SH);
  const screenMat = new THREE.MeshStandardMaterial({
    map: screenTex,
    roughness: 0.88,
    metalness: 0.0,
  });
  const screenMesh = new THREE.Mesh(screenGeo, screenMat);
  screenMesh.position.set(0, screenY, D / 2 + 0.039);
  kindleGroup.add(screenMesh);

  // Bottom metallic power button & USB-C recess
  const btnGeo = new THREE.BoxGeometry(0.18, 0.025, 0.06);
  const btnMat = new THREE.MeshStandardMaterial({ color: 0x3b3e45, roughness: 0.35, metalness: 0.6 });
  const btnMesh = new THREE.Mesh(btnGeo, btnMat);
  btnMesh.position.set(0.45, -H / 2 - 0.038, 0);
  kindleGroup.add(btnMesh);

  // Soft ground shadow plane
  const shadowCanvas = document.createElement("canvas");
  shadowCanvas.width = 256;
  shadowCanvas.height = 256;
  const sctx = shadowCanvas.getContext("2d");
  const grad = sctx.createRadialGradient(128, 128, 12, 128, 128, 120);
  grad.addColorStop(0, "rgba(0,0,0,0.22)");
  grad.addColorStop(1, "rgba(0,0,0,0)");
  sctx.fillStyle = grad;
  sctx.fillRect(0, 0, 256, 256);
  const shadowTex = new THREE.CanvasTexture(shadowCanvas);
  const shadowMesh = new THREE.Mesh(
    new THREE.PlaneGeometry(3.4, 1.0),
    new THREE.MeshBasicMaterial({ map: shadowTex, transparent: true, depthWrite: false })
  );
  shadowMesh.rotation.x = -Math.PI / 2;
  shadowMesh.position.set(0, -1.96, 0);
  scene.add(shadowMesh);

  scene.add(kindleGroup);

  const target = { rotY: -0.48, rotX: 0.14, rotZ: -0.04, scale: 1.0 };
  const current = { ...target };
  let curSrc = "";
  let flashAlpha = 0;
  let lastImg = null;
  let t = 0;

  function redrawScreen() {
    ctx.fillStyle = "#f2f1eb";
    ctx.fillRect(0, 0, 758, 1024);
    if (lastImg) {
      ctx.drawImage(lastImg, 0, 0, 758, 1024);
    }
    if (flashAlpha > 0.01) {
      ctx.fillStyle = `rgba(17, 17, 17, ${flashAlpha.toFixed(3)})`;
      ctx.fillRect(0, 0, 758, 1024);
    }
    screenTex.needsUpdate = true;
  }

  function resize() {
    const rect = canvas.getBoundingClientRect();
    if (!rect.width || !rect.height) return;
    renderer.setSize(rect.width, rect.height, false);
    camera.aspect = rect.width / rect.height;
    camera.updateProjectionMatrix();
  }
  resize();
  window.addEventListener("resize", resize);

  function tick() {
    t += 0.016;
    const ease = 0.085;
    current.rotY += (target.rotY - current.rotY) * ease;
    current.rotX += (target.rotX - current.rotX) * ease;
    current.rotZ += (target.rotZ - current.rotZ) * ease;
    current.scale += (target.scale - current.scale) * ease;

    kindleGroup.rotation.y = current.rotY + Math.sin(t * 0.7) * 0.018;
    kindleGroup.rotation.x = current.rotX + Math.cos(t * 0.55) * 0.012;
    kindleGroup.rotation.z = current.rotZ;
    kindleGroup.position.y = Math.sin(t * 0.9) * 0.03;
    kindleGroup.scale.setScalar(current.scale);

    if (flashAlpha > 0.01) {
      flashAlpha *= 0.80;
      redrawScreen();
    }
    renderer.render(scene, camera);
    requestAnimationFrame(tick);
  }
  requestAnimationFrame(tick);

  return {
    isWebGL: true,
    setPose(rotY, rotX, rotZ, scale) {
      target.rotY = rotY;
      target.rotX = rotX;
      target.rotZ = rotZ;
      target.scale = scale;
    },
    async setScreen(src, flash = true) {
      if (!src || src === curSrc) return;
      curSrc = src;
      const img = await loadImage(src);
      if (!img || curSrc !== src) return;
      lastImg = img;
      flashAlpha = flash ? 0.65 : 0;
      redrawScreen();
    },
  };
}
