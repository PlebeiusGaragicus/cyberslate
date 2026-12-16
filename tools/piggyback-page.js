// tools/piggyback-page.js — Piggyback's page (cyberslate/pages/piggyback.html) run under Node, for tools/piggyback-test.py:
// its own script, a stand-in for the page around it (the elements it writes to), the real fetch, FormData and Blob.
//   node tools/piggyback-page.js PAGE.html http://127.0.0.1:PORT/TOKEN SECONDS   → its state and log lines on stdout
const fs = require("fs");
const js = fs.readFileSync(process.argv[2], "utf8").split("<script>")[1].split("</script>")[0];
const base = process.argv[3], secs = Number(process.argv[4] || 20);
function el(tag) {
  let text = "";
  return { tag, children: [], className: "", firstChild: null,
    get textContent() { return text; },
    set textContent(v) { if (v !== text) { text = v; console.log(tag + ": " + v); } },
    insertBefore(c) { this.children.unshift(c); this.firstChild = c; return c; } };
}
const ids = {};
global.document = { getElementById: (id) => ids[id] || (ids[id] = el(id)), createElement: () => el("log") };
const store = {};
global.sessionStorage = { getItem: (k) => store[k] || null, setItem: (k, v) => { store[k] = v; } };
const realFetch = fetch;
global.fetch = (u, o) => realFetch(/^https?:/.test(u) ? u : base + "/" + u, o);
eval(js);
setTimeout(() => process.exit(0), secs * 1000);
