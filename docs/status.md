# Status against the build plan

Written at the end of the first build session. "Verified" means a test or tool run in this repository showed it;
everything else is marked.

## The most important caveats

1. **Nobody has listened to it yet.** The whole engine was built and checked on a Linux machine without audio
   output. Physics and signal integrity are verified by measurement (below); whether it *sounds* right – tone of the
   presets, naturalness of the tail, binaural image – needs ears. This is the first thing to do.
2. **Built on every platform, but not yet used on any.** CI compiles macOS (AU, VST3, app), Windows (VST3, app),
   Linux (VST3, LV2, app) and iPad (app, AUv3). The AU passes auval, the VST3 passes pluginval on macOS and Linux, and
   the processor test passes on macOS, Windows and Linux. The iPad build is unsigned, for the simulator, and has only
   been compiled, never started. No build has been opened in a DAW or on a real device.
3. **Plugin identity is provisional**: bundle id `de.cbsound.cbreflection2`, manufacturer code `Cbsd`, plugin code
   `Cbr2`, LV2 URI `https://cbsound.de/plugins/cb-reflection-2`. If these should match an existing product, change
   them in `plugin/CMakeLists.txt` **before** the first release – afterwards never again.
4. **The importer for CB Spaces / version 1 recipes is a guess** – no old recipes were available to test against.
5. **Material values are typical figures without per-row sources** (see `materials.md`).
6. **JUCE licence**: a closed-source release needs a commercial JUCE licence (see `LICENSES.md`).

## Done and verified here

| Area | State | How it was checked |
|---|---|---|
| DSP core without JUCE, own tests, CLI renderer | done | `cbr2-tests`: 95 tests pass, also under AddressSanitizer + UBSan; `cbr2-render` renders all 63 scenes |
| Room: image sources, ray tracing with scattering, materials per surface and band, ISO 9613-1 air, room modes, source directivity | done (shoebox rooms) | direct sound time/level exact; decay within ~5 % of Eyring in a diffuse room; reverberant level within ±0.3 dB of theory (mid bands); tail smoothness test |
| Receivers: binaural (measured KEMAR, spherical model, own SOFA), 13 stereo, mono and surround microphone set-ups, Ambisonics order 1 and 3 | done | all render; KEMAR check: 674 µs interaural delay at 90°, symmetric |
| Zero-latency partitioned convolver, true stereo, gap-free kernel change | done | equals direct convolution; plugin output equals the built IR to 3·10⁻⁸; ThreadSanitizer run; 0.64 % of one core for 30 s true stereo at 48 kHz / 64 samples |
| Capture: exponential sweep, averaging, true stereo, latency calibration, calibration files, distortion and noise read-outs, Lundeby noise-floor removal, ISO 3382 metrics with CSV, raw takes | done | unit tests on synthetic systems; complete loopback measurement through the processor recovers a known response |
| Edit: 17 non-destructive operations incl. EQ, envelope, per-band decay, trim, reverse, noise-floor removal | done | unit tests; page rendered |
| Design: FDN, noise, modal, spring, plate, tape echo, chamber, "impossible"; 33 presets | done | unit tests (decay times, determinism); page rendered |
| Recipes (`cb-reflection/2`, engine version), reproducible builds | done | round-trip test over all scenes; same recipe → same samples |
| Plugin: 4 pages, undo/redo with drag grouping, A/B, 30 room scenes + design presets, own scenes, audition sounds (6 synthesised + own file), loudness-matched compare, top and side view, material per surface, session save/restore, automation | done | `cbr-plugin-test` passes; every page rendered by `cbr-screenshots` and inspected |
| Realtime rules | done by design | audio thread uses atomics, try-locks and pre-allocated buffers only; not yet proven with RealtimeSanitizer (needs clang 20) |
| Fuzzing | done | JSON, recipes, audio files, calibration files: clean. SOFA: no memory errors in 250 000 runs, but the third-party HDF5 reader leaks ~1 kB on some malformed files and has integer UB on hostile input |
| CI | done | `.github/workflows/ci.yml`: all ten jobs pass |

## Not verified

* All mouse and touch interaction (drags, menus, prompts, file choosers). Pages were rendered, not operated.
* A real measurement with loudspeaker and microphone; the Capture page in a host.
* Any DAW, AUv3 in a host, the app on a real iPad, pluginval on Windows.
* Layout of Edit/Design/Capture at the smallest and largest window size (they scale uniformly, Space was checked).
* Sample rates other than 44.1 / 48 / 96 kHz in the plugin.

## Not built yet (from the plan)

* Free room shapes (L-rooms, sloped ceilings, polygons) – the engine is shoebox-only. The ray tracer generalises;
  the image-source part needs a visibility test.
* Realtime early reflections while dragging (now: rebuild in ~0.2 s and cross-fade).
* Measurement → model (fit a room to a captured IR), multi-position measurement series, loudspeaker correction.
* Morphing between two impulse responses in the plugin (`morphIrs` exists in the core, no state/UI yet).
* CLAP and AAX, Windows installer, notarisation/signing, App Store packaging, iCloud scenes.
* German/English localisation (UI is English), accessibility beyond titles, keyboard operation of the graphs.
* FLAC, 5.1/7.1/Atmos bed outputs beyond the 5.0 array, HRTF individualisation.
* Golden-file audio regression tests (reproducibility is tested, reference files are not stored yet).

## Known limitations and loose ends

* Hosts that render faster than real time without announcing an offline bounce can outrun the convolver's worker
  thread (late tail partitions drop). Offline bounces that are announced are exact.
* In rooms with very hard parallel walls the flutter echo is exact until the image-source radius and statistical after.
* The room modes of the 63 Hz band can outlast the rest of a small room's tail (visible below −60 dB).
* `sanitizeProject` allows 64 edit operations (header comment says 256); edit-parameter ranges live in the Edit
  page, not in the core; design seeds are stored with 32 bits in recipes.
* Capture settings and the calibration curve live in the page and are lost when the editor closes.
* A calibrated loopback latency of exactly 0 samples cannot be told from "not calibrated".
