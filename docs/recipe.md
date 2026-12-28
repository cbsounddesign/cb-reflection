# Recipes

A recipe is the complete state of the plugin as JSON – small enough to paste into a message. `"schema"` must be
`"cb-reflection/2"`; `"engineVersion"` records which engine made it, so later versions can keep old scenes
sounding the same. Unknown keys are ignored, every value is clamped, a broken recipe is rejected with a message
(the reader is fuzzed).

Print any factory scene as a starting point:

```sh
build/core/core/cbr2-render --dump-scene "Living room stereo"
```

Top level: `name`, `notes`, `source` (`space` | `design` | `file`), `space`, `design`, `edit`, `mix`.

* `space.room`: `size` [width, depth, height] in metres; six `faces` (left, right, back, front, floor, ceiling),
  each a full material (`id`, `name`, `absorption[9]`, `scattering[9]`) so a recipe never depends on the library
  of the version that reads it; `air` (temperature, humidity, pressure); `furnishing`; `decayTrim[9]`.
* `space.source`: `position`, `yawDeg` (clockwise from above, 0 = facing the front wall), `pitchDeg`, `directivity`;
  `stereoSource`, `sourceWidth`.
* `space.listener`: `position`, `yawDeg`, `pitchDeg`; `mic`, `micAngleDeg`, `micSpacingM`, `hrtf`; `quality`, `modes`, `seed`.
* `design`: method, per-band decay times and the method parameters (see `core/include/cbr2/design.h`).
* `edit`: the non-destructive chain (see `core/include/cbr2/edit.h`).
* `mix`: direct / early / reverb levels, pre-delay, decay stretch, low and high cut, width, auto level, mix, output.

Coordinates: x = width (to the right), y = depth (towards the front), z = up, origin in the back-left floor corner.

Recipes of CB Spaces / CB Reflection 1 are imported by `importLegacyRecipe` on a best-effort basis (similar, not
identical sound). **This importer was written without real version-1 recipes at hand and is untested against them.**
