---
name: icon
description: Writing the app's icon as /app/icon.svg. Read this before writing the icon of any new app, or when asked to change an icon.
---
# The app's icon

The icon is `/app/icon.svg`, named in app.json: `"icon": "icon.svg"`. The home screen draws it about 70 pixels wide
in ONE ink on a white tile with a black outline. So an icon is a silhouette, not a picture: one bold, simple shape.

```svg
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100">
  <circle cx="50" cy="50" r="34" fill="#000"/>
  <circle cx="64" cy="42" r="28" fill="#fff"/>
</svg>
```

(A crescent moon: a black disc with a white disc cut out of it.)

Rules:
- `viewBox="0 0 100 100"`, no width or height. Keep the drawing between 8 and 92: the tile's corners are round.
- Black (`#000`) is ink. White (`#fff`) erases what is under it. Nothing drawn is the tile showing through. A grey
  (`#888`) is a grey; use it sparingly, it looks weak on e-ink. No colours: they turn into greys.
- No background rectangle. The tile is the background.
- Lines need `stroke-width` 6 or more to be seen at this size; set `fill="none"` on a shape that is only an outline.
  `stroke-linecap="round"` and `stroke-linejoin="round"` look best.
- Only these elements work: `path`, `circle`, `ellipse`, `rect`, `line`, `polyline`, `polygon`, `g` (with `transform`).
  NOT supported: `text`, `<style>` and CSS classes, `use`, `image`, `filter`, `mask`, `clipPath`. Put `fill` and
  `stroke` on each element as attributes.
- Three to eight shapes are plenty. Fine detail turns to mud.

If the user described the icon, draw that. If not, pick the one object that says what the app is.
