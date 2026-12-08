# Images

An AI image generation studio and gallery for the CyberSlate, backed by your ABVStudio server: dictate or type what you
want, let Qwen4 rewrite it for your chosen image model family, draft batches of 1 to 100 fast 6-step previews, star and
tag your favorites, combine assets into scenes, and promote keepers to full 40-step renders or 2× upscales. Every
canvas from ABVStudio and your local screenshots live here too.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Studio

> app photos
> wait 2
> shot studio

The **Studio** tab is your starting point:

- **Templates** launch the composer pre-configured for a workflow: **Freeform**, **Character Sheet** (multi-view
  turnaround on a clean backdrop), **Location / Set** (empty establishing plate), **Prop / Object**, **Compose Scene**
  (combine tagged assets), and **Portrait**.
- **Active & recent batches** sit underneath so you can jump back into a live batch or overnight run at any time.
- Tap **+ Create** in the header to start a freeform image immediately, or switch to **Favorites** or **Gallery**.
- **Shots** appears as a fourth tab once you've taken a screenshot with the power button.

## Create & compose

> tap 550 234
> wait 1
> shot create

- **Speak** records through your Bluetooth headset (showing the live dot-waveform) and transcribes your description
  through ABVStudio. **Type** opens the full-screen editor (whose keyboard also has a microphone key).
- **Qwen4 Rewrite** sends your description, template, visual style, and attached assets to ABVStudio's resident Qwen4
  MoE, which compiles a model-family-tuned prompt (full-color natural prose and `<image1>`/`<image2>` reference tags
  for Qwen-Image 2.1, or rich full-scene captions for FLUX 3 Klein). Leave **Auto-rewrite with Qwen4** on to run it
  automatically when you tap **Generate**.
- **+ Sketch** opens the A2 finger-drawing **Sketch Pad** to sketch rough composition lines and drop labeled spatial
  pins (or starred asset pins) directly onto the aspect-locked frame. Once a sketch is attached, the engine row switches
  to **Sketch Strategy**: **Guided** (Qwen 2.1 Edit 6-step — reads your outlines, labels, and attached assets), **Ctrl
  0.5** / **Ctrl 0.7** / **Ctrl 0.9** (Qwen 2.1 Turbo ControlNet-Union on softened or crisp white-on-black outlines with
  labels stripped), **Klein** (FLUX 3 Klein Edit), or **All 5** (runs all five strategies side-by-side on the same seed
  in one batch).
- **+ Asset** opens your tagged/starred library so you can attach characters, locations, or props to a scene
  composition. Character sheets are automatically cropped to their full-color figure when used as references, and
  linked as edges on ABVStudio's node canvas.
- **Visual Style** opens a visual sample grid of full-color styles (35mm Color, Cinematic, Concept Art, Watercolor, Oil
  Painting, Anime / Cel, Wax Crayon) and monochrome styles (B&W 35mm, Charcoal, Ink Wash, Woodcut). Images are always
  generated and stored in full color on ABVStudio unless you choose a monochrome style, ready for color e-ink and web.
- **Engine & Speed**: **6-step Draft** uses Qwen 2.1's Viggle 6-step Preview LoRA (fast drafts that match the 40-step
  composition for the same seed), **Turbo 8**, **Full 40**, or **Klein 16**.
- **Drafts**: pick 1, 4, 6, 8, 20, or 50 drafts right here (or up to 100 in **Params**). **Seeds** varies seeds on one
  prompt; **Explore** asks Qwen4 to generate distinct camera, lighting, and framing variations.

## Sketch pad

> tap 534 115
> wait 1
> shot sketch

- Draw rough outlines directly inside the aspect-locked white frame at fast A2 refresh rate using **Thin**, **Thick**,
  or **Eraser** (tap **Eraser** again while active to toggle between **Erase Line** — tap or drag across a stroke to
  delete the whole line — and **Erase Rub** for a white brush eraser). Faint dashed guides mark the rule of thirds
  without being sent to the model.
- Tap **Pin**, then tap anywhere on the canvas to drop a text label (speak or type) or link a **Starred Asset**
  directly to that spot (automatically attaching the asset to your draft). Tap an existing pin to edit or remove it.
- **Undo** steps back through strokes and pins; **Clear** asks in a confirmation popup before wiping the sketch.
- Tap **Done** to return to the composer and choose a **Sketch Strategy** (or **All 5** to compare every method at once).

## Visual styles, aspect ratio & parameters

> tap 48 48
> wait 1
> tap 220 450
> wait 1
> shot styles

> tap 48 48
> wait 1
> tap 550 450
> wait 1
> shot aspect

> tap 48 48
> wait 1
> tap 492 44
> wait 1
> shot params

- **Choose a Style** packs all 12 visual styles into a tight frameless 3×4 showcase (monochrome styles come first on
  black-and-white Kindles, and full-color styles come first on color e-ink). Tap the top-left **✕** on the style card
  (or **✕ Clear** in the picker header) to remove a selected style. Only the style's text art-direction cue is passed to
  the prompt compiler so your subject stays pure.
- **Aspect Ratio** shows each preset (`9:16`, `2:3`, `3:4`, `1:1`, `4:3`, `3:2`, `16:9`, `21:9`) as its true visual
  shape, plus a live center frame with a draggable **corner knob** for any custom proportion and a **Swap ⇄** button.
- **Params** exposes full hyperparameter control: Model family, 6-step Preview LoRA toggle, exact step count,
  **TeaCache** speedup (Balanced 1.4× / Fast 1.6× on Qwen 2.1), **Guidance (CFG)**, batch size up to 100, Seed lock,
  Edit strength, VLM Enhance & Self-Verify for Qwen 2.1 edits, Negative prompt, and target ABVStudio Canvas name.

## Favorites & Gallery

> tap 48 48
> wait 1
> tap 48 48
> wait 1
> tap 215 114
> wait 1
> shot favorites

> tap 350 114
> wait 2
> shot gallery

- **Favorites** searches across *all* canvases on ABVStudio: filter by **★ Starred**, **Liked**, or **All**, narrow by
  asset kind (**Char**, **Scene**, **Prop**) or `#tag`, or tap **Search** to find images by name, tag, or prompt words.
- **Gallery** lists every ABVStudio canvas as an album cover mosaic (**All Albums**, **Lab Tests**, and
  **Screenshots**).

## An album

> tap 60 210
> wait 2
> shot album

Inside any album you can filter by **All**, **★ Starred**, or **Liked** to cut through dozens of attempts, or tap
**+ Create** to generate straight into that canvas. A black star disc marks favorites and a thumb disc marks votes.

## Viewing, refining & lineage

> tap 60 210
> wait 2
> shot picture

> tap 475 958
> wait 1
> shot refine

> tap 620 120
> wait 1
> tap 589 958
> wait 1
> shot info

The picture fills the screen with the foot bar:

- **‹** / **›**, edge taps, or swipes move between pictures; tapping the middle hides or shows the bar.
- **★** stars or unstars the image as a favorite (synced with ABVStudio's Exported flag, works offline too).
- **👎** and **👍** vote on the image.
- **Refine** opens an iteration sheet: **Finish in 40-step Full** (re-runs a 6-step Draft with the exact same seed at
  full quality, or with **TeaCache 1.4×**), **Upscale 2× (SeedVR2)**, **Refine / Edit with Voice**, **Compose Scene
  with This Asset**, and **Tag, Name & Star Asset…**.
- **Info** shows the title, generation details, **Colors** (the dominant palette extracted from the full-color master
  so you can judge color mood even on a black-and-white Kindle), tags, tappable **Lineage** links (`←` parents and
  `→` derived images), the paged prompt, and **Use as sleep screen**.

## Screenshots

A screenshot from the power button lands in **Shots** (also under **Gallery › Screenshots**), newest first. Its viewer
replaces star and vote buttons with **Delete**, which always asks in a popup confirmation card (**Cancel** /
**Delete**).

## By itself

Images uses your ABVStudio API key (set over SSH or Web Config) and Wi-Fi. Batches run on ABVStudio's GPU queue even
while the Kindle sleeps: you can queue 50–100 drafts, put the Kindle down, and pick winners later. Votes and stars
made offline sync automatically the next time Wi-Fi connects.
