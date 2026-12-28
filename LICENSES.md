# Licences of everything that ships

| Part | Licence | Notes |
|---|---|---|
| CB Reflection 2 source (`core/`, `plugin/`) | © CB Sounddesign | Licence of the product to be decided by CB Sounddesign. |
| [JUCE 8](https://juce.com) | AGPLv3 **or** commercial JUCE licence | Fetched by CMake (tag 8.0.8), not in this repository. **A closed-source release needs a paid JUCE licence**; otherwise the whole product falls under the AGPLv3. To be settled before release. |
| VST3 SDK (inside JUCE) | MIT for VST 3.8 and later, Steinberg agreement / GPLv3 for older SDKs (to be verified) | Check the SDK version bundled with the JUCE version in use and the Steinberg trademark rules for the VST logo. |
| [libmysofa](https://github.com/hoene/libmysofa) (`third_party/libmysofa`) | BSD-3-Clause | SOFA/HDF5 reader. Licence text in `third_party/libmysofa/LICENSE`; must be reproduced in the product's credits. |
| zlib | zlib licence | Needed by libmysofa. |
| MIT KEMAR HRTF set (`data/hrtf/mit_kemar.cbhrtf`, `plugin/assets/`) | Free use with attribution | Gardner & Martin, *HRTF Measurements of a KEMAR Dummy-Head Microphone*, MIT Media Lab, 1994: "This data is Copyright 1994 by the MIT Media Laboratory. It is provided free with no restrictions on use, provided the authors are cited when the data is used in any research or commercial application." (Wording quoted from memory of the data set's readme – check against the original before release.) Converted from the SOFA file distributed with libmysofa. The citation must appear in the credits. |
| Oswald (`plugin/assets/Oswald.ttf`) | SIL Open Font License 1.1 | `plugin/assets/Oswald-OFL.txt` |
| Space Mono (`plugin/assets/SpaceMono-*.ttf`) | SIL Open Font License 1.1 | `plugin/assets/SpaceMono-OFL.txt` |
| Material data (`core/src/acoustics.cpp`) | Own compilation of typical values | See `docs/materials.md` – sources per row still to be cited. |
| Audition sounds | Own, synthesised in `core/src/preview.cpp` | No samples. |

Not used: any other HRTF set, sample library or impulse-response collection.
