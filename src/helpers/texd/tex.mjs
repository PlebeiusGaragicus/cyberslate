// The JavaScript half of texd: MathJax 4's TeX input and SVG output, synchronous, every font range it may need
// imported here (build.sh adds the `import` lines of the ranges it keeps where the marker is). Bundled by esbuild,
// compiled to QuickJS bytecode by qjsc, linked into texd. globalThis.tex2svg(tex, display) → an SVG string.
import {mathjax} from '@mathjax/src/mjs/mathjax.js';
import {TeX} from '@mathjax/src/mjs/input/tex.js';
import {SVG} from '@mathjax/src/mjs/output/svg.js';
import {liteAdaptor} from '@mathjax/src/mjs/adaptors/liteAdaptor.js';
import {RegisterHTMLHandler} from '@mathjax/src/mjs/handlers/html.js';
import '@mathjax/src/mjs/input/tex/base/BaseConfiguration.js';
import '@mathjax/src/mjs/input/tex/ams/AmsConfiguration.js';
import '@mathjax/src/mjs/input/tex/newcommand/NewcommandConfiguration.js';
import '@mathjax/src/mjs/input/tex/cancel/CancelConfiguration.js';
import '@mathjax/src/mjs/input/tex/color/ColorConfiguration.js';
import '@mathjax/src/mjs/input/tex/boldsymbol/BoldsymbolConfiguration.js';
import '@mathjax/src/mjs/input/tex/mhchem/MhchemConfiguration.js';
import '@mathjax/src/mjs/input/tex/cases/CasesConfiguration.js';
import '@mathjax/src/mjs/input/tex/braket/BraketConfiguration.js';
import '@mathjax/src/mjs/input/tex/textmacros/TextMacrosConfiguration.js';
import '@mathjax/src/mjs/input/tex/mathtools/MathtoolsConfiguration.js';
import '@mathjax/src/mjs/input/tex/html/HtmlConfiguration.js';
import {MathJaxMhchemFontExtension} from '@mathjax/mathjax-mhchem-font-extension/mjs/svg.js';
import {MathJaxNewcmFont} from '@mathjax/mathjax-newcm-font/mjs/svg.js';
// @RANGES@

const PACKAGES = ['base', 'ams', 'newcommand', 'cancel', 'color', 'boldsymbol', 'mhchem', 'cases', 'braket',
                  'textmacros', 'mathtools', 'html'];
const adaptor = liteAdaptor();
RegisterHTMLHandler(adaptor);
const tex = new TeX({packages: PACKAGES, formatError: (jax, err) => { throw err; }});
const svg = new SVG({fontCache: 'none', fontData: MathJaxNewcmFont});
svg.font.addExtension(MathJaxMhchemFontExtension);
mathjax.asyncLoad = (name) => null;   // (every range kept is imported above: nothing is fetched)
mathjax.asyncIsSynchronous = true;
const KEPT = new Set(globalThis.__RANGES || []);
for (const [name, d] of Object.entries(MathJaxNewcmFont.dynamicFiles)) {
  if (KEPT.has(name)) svg.font.loadDynamicFileSync(d); else d.failed = true;   // (a glyph of a range left out: an error)
}
const doc = mathjax.document('', {InputJax: tex, OutputJax: svg});
globalThis.tex2svg = function (src, display) {
  try { return adaptor.innerHTML(doc.convert(src, {display: !!display})); }
  catch (e) { throw new Error((e && (e.message || e.id)) || String(e)); }
};
