# CB Reflection 2

Measure, generate and edit impulse responses – and place any sound in any room.
Plugin and app for Mac and iPad (Windows and Linux build from the same source). By CB Sounddesign.

The build plan this follows is in [docs/Bauplan.md](docs/Bauplan.md). What is done, what is verified and
what is still open is listed honestly in [docs/status.md](docs/status.md) – read that first.

## What is in here

| Path | What |
|---|---|
| `core/` | **cbr2** – the DSP core in plain C++20, no JUCE. Room engine, receivers, HRTF, convolver, capture, analysis, edit chain, reverb design, recipes, WAV/AIFF, JSON. Own tests, tools and fuzzers. |
| `plugin/` | The plugin and app (JUCE 8): processor, four pages (Space, Edit, Design, Capture), headless UI renderer and an end-to-end processor test. |
| `data/hrtf/` | MIT KEMAR dummy-head HRTF set, converted (see [LICENSES.md](LICENSES.md)). |
| `docs/` | Build plan, status, recipe format, materials, engine notes. |
| `third_party/` | libmysofa (SOFA reader, vendored). JUCE is fetched by CMake. |

## Build

```sh
cmake --preset release && cmake --build build/release        # plugin, app, tests (Linux/macOS/Windows)
ctest --test-dir build/release                                # core tests
cmake --preset core && cmake --build build/core               # DSP core only, no JUCE needed
cmake --preset mac  && cmake --build build/mac --config Release   # macOS universal: AU, VST3, app
cmake --preset ios                                            # iPad app + AUv3 (open build/ios in Xcode, set your team)
scripts/install-ipad.sh <team id>                             # build and install on a connected iPad
```

Linux needs: `ninja-build zlib1g-dev libasound2-dev libx11-dev libxext-dev libxrandr-dev libxinerama-dev
libxcursor-dev libfreetype-dev libfontconfig1-dev`.

## Render without the plugin

```sh
build/core/core/cbr2-render --list-scenes
build/core/core/cbr2-render --scene "Concert hall, stalls" hall.wav --hrtf data/hrtf/mit_kemar.cbhrtf --metrics
build/core/core/cbr2-render my-recipe.json out.wav --rate 96000
```

The same recipe gives the same samples on every run (`engineVersion` is stored in each recipe).

## How the room engine works (short)

The simulation result is independent of the microphone: a list of exact specular paths, energy and direction
histograms of the scattered and late sound, and the room modes. Changing the microphone, head or its rotation
only re-renders.

* **Image sources** – every specular path up to a few thousand images, each with per-band wall filters,
  source directivity and exact ISO 9613-1 air absorption, rendered as a minimum-phase filter with sub-sample delay.
* **Ray tracing with diffuse rain** – scattered and late sound per octave band with direction statistics,
  realised as shaped noise with the exact response of the chosen receiver; cross-faded with the image sources.
* **Room modes** below the Schroeder frequency as damped resonances at their true positions.
* **Receivers** – 16 set-ups: binaural (measured KEMAR head or a spherical model, own SOFA files), ORTF, XY, AB,
  NOS, Blumlein, M/S, Decca tree, 5.0, Ambisonics up to 3rd order (AmbiX), mono patterns.

More in [docs/engine.md](docs/engine.md).

## Tests

* `cbr2-tests` – 95 tests: FFT, filters, physics (direct sound time and level, decay against Eyring,
  reverberant level against diffuse-field theory, smooth tail), convolver against direct convolution,
  sweep measurement, ISO 3382 metrics, edit chain, design methods, recipes, files, all factory scenes.
* `cbr-plugin-test` – the processor end to end: plugin output against the built impulse response, session
  save/restore, undo, A/B, automation, a complete loopback measurement.
* `cbr-screenshots` – renders every page to PNG without a display.
* Fuzzers for JSON, recipes, audio files, calibration files and SOFA files (`cmake --preset fuzz`).
* CI in `.github/workflows/ci.yml`: all of the above plus AddressSanitizer/UBSan, ThreadSanitizer, pluginval and auval.

## Licences

See [LICENSES.md](LICENSES.md). Note that JUCE needs either a commercial JUCE licence or the AGPLv3 for a
closed-source release.
