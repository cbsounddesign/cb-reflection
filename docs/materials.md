# Materials

Every surface has a random-incidence absorption coefficient and a scattering coefficient for the nine
octave bands 63 Hz … 16 kHz. The built-in library is listed below (generated from `core/src/acoustics.cpp`).

**Provenance – please read.** The values are *typical* figures of the kind found in room-acoustics
textbooks and absorption tables (e.g. Kuttruff, *Room Acoustics*; Vorländer, *Auralization*; Cox & D'Antonio,
*Acoustic Absorbers and Diffusers*; DIN 18041 annex tables). They were entered from general knowledge of those
ranges, **not copied from one table and not verified line by line against a source**. Real products vary
widely. The 63 Hz and 16 kHz bands are extrapolated, since tables normally cover 125 Hz – 4 kHz. Scattering
coefficients are estimates from surface roughness. Before the values are advertised as "measured", each
row needs a cited source – this is an open item in [status.md](status.md).

Two things are added on top of the surface materials by the engine (`RoomSpec::effectiveFaces`):

* **Furnishing** (0 – 100 %): furniture, people and clutter add absorption and, above all, scattering –
  fully on the floor, 45 % on the walls, 12 % on the ceiling.
* **Structural leakage**: no building is rigid at low frequencies (doors, windows, light partitions). A
  minimum absorption of 0.10 / 0.07 / 0.04 / 0.015 at 63 / 125 / 250 / 500 Hz is applied, scaled by
  `1 / (1 + V / 200 m³)`, so small rooms do not boom for seconds while large stone halls keep their long bass.

Air absorption follows ISO 9613-1 (temperature, humidity, pressure).

| Material | Category | id | Absorption 63 Hz … 16 kHz | Scattering 63 Hz … 16 kHz |
|---|---|---|---|---|
| Concrete, painted | Hard | `concrete_painted` | 0.01 0.01 0.01 0.02 0.02 0.02 0.02 0.03 0.03 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
| Concrete, rough | Hard | `concrete_rough` | 0.02 0.02 0.03 0.03 0.03 0.04 0.07 0.08 0.09 | 0.08 0.10 0.12 0.16 0.22 0.30 0.40 0.48 0.52 |
| Brick, unglazed | Hard | `brick` | 0.02 0.03 0.03 0.03 0.04 0.05 0.07 0.08 0.09 | 0.08 0.10 0.12 0.16 0.22 0.30 0.40 0.48 0.52 |
| Plaster on masonry | Hard | `plaster` | 0.01 0.01 0.02 0.02 0.03 0.04 0.05 0.05 0.06 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Stone / marble | Hard | `stone` | 0.01 0.01 0.01 0.01 0.02 0.02 0.02 0.03 0.03 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
| Natural rock | Hard | `rock` | 0.02 0.02 0.03 0.04 0.05 0.05 0.05 0.06 0.07 | 0.30 0.40 0.55 0.65 0.75 0.80 0.80 0.80 0.80 |
| Old masonry, ornate | Hard | `masonry_ornate` | 0.07 0.06 0.05 0.05 0.05 0.06 0.07 0.08 0.09 | 0.20 0.30 0.40 0.50 0.60 0.62 0.64 0.65 0.65 |
| Ceramic tiles | Hard | `tiles` | 0.01 0.01 0.01 0.01 0.02 0.02 0.02 0.03 0.03 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
| Linoleum on concrete | Floor | `linoleum` | 0.02 0.02 0.03 0.03 0.03 0.03 0.02 0.02 0.02 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
| Wooden floor | Floor | `wood_floor` | 0.18 0.15 0.11 0.10 0.07 0.06 0.07 0.07 0.08 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Stage floor, hollow | Floor | `stage_floor` | 0.40 0.30 0.20 0.17 0.15 0.10 0.08 0.08 0.08 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Carpet on concrete | Floor | `carpet` | 0.01 0.02 0.06 0.14 0.37 0.60 0.65 0.68 0.70 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Thick carpet, underlay | Floor | `carpet_thick` | 0.05 0.08 0.24 0.57 0.69 0.71 0.73 0.75 0.75 | 0.08 0.10 0.12 0.16 0.22 0.30 0.40 0.48 0.52 |
| Plasterboard on studs | Wall | `plasterboard` | 0.25 0.29 0.10 0.05 0.04 0.07 0.09 0.10 0.10 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Wood panelling | Wall | `wood_panel` | 0.35 0.30 0.25 0.15 0.10 0.10 0.10 0.10 0.10 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Solid timber | Wall | `wood_heavy` | 0.12 0.10 0.08 0.07 0.06 0.06 0.06 0.07 0.07 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Window glass | Wall | `glass` | 0.40 0.35 0.25 0.18 0.12 0.07 0.04 0.03 0.03 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
| Heavy glazing | Wall | `glass_heavy` | 0.20 0.18 0.06 0.04 0.03 0.02 0.02 0.02 0.02 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
| Sheet metal | Wall | `metal` | 0.12 0.10 0.07 0.05 0.04 0.03 0.03 0.03 0.03 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
| Light curtain | Soft | `curtain_light` | 0.02 0.03 0.04 0.11 0.17 0.24 0.35 0.40 0.45 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Heavy curtain | Soft | `curtain_heavy` | 0.05 0.07 0.31 0.49 0.75 0.70 0.60 0.60 0.60 | 0.08 0.10 0.12 0.16 0.22 0.30 0.40 0.48 0.52 |
| Acoustic panel | Soft | `acoustic_panel` | 0.15 0.30 0.60 0.80 0.90 0.90 0.85 0.85 0.80 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Acoustic ceiling tile | Soft | `acoustic_ceiling` | 0.40 0.45 0.55 0.65 0.80 0.88 0.90 0.88 0.85 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Broadband absorber | Soft | `absorber_thick` | 0.35 0.65 0.95 0.99 0.99 0.99 0.98 0.97 0.95 | 0.05 0.05 0.06 0.08 0.10 0.13 0.16 0.20 0.22 |
| Acoustic foam 5 cm | Soft | `foam` | 0.05 0.10 0.25 0.60 0.85 0.90 0.92 0.92 0.90 | 0.08 0.10 0.12 0.16 0.22 0.30 0.40 0.48 0.52 |
| Upholstery / car trim | Soft | `upholstery` | 0.20 0.30 0.45 0.60 0.70 0.75 0.78 0.80 0.80 | 0.20 0.25 0.35 0.45 0.55 0.62 0.68 0.70 0.72 |
| Filled bookshelf | Furnished | `bookshelf` | 0.25 0.30 0.40 0.40 0.35 0.30 0.30 0.30 0.30 | 0.20 0.25 0.35 0.45 0.55 0.62 0.68 0.70 0.72 |
| Furnished wall | Furnished | `furnished_wall` | 0.15 0.18 0.20 0.22 0.25 0.28 0.30 0.32 0.32 | 0.20 0.25 0.35 0.45 0.55 0.62 0.68 0.70 0.72 |
| Wooden diffuser | Furnished | `diffuser` | 0.10 0.12 0.15 0.15 0.12 0.10 0.10 0.10 0.10 | 0.10 0.18 0.35 0.65 0.82 0.88 0.90 0.90 0.90 |
| Audience, seated | Seating | `audience` | 0.30 0.50 0.70 0.82 0.90 0.93 0.90 0.88 0.85 | 0.30 0.40 0.50 0.60 0.70 0.72 0.74 0.75 0.75 |
| Upholstered seats, empty | Seating | `seats_empty` | 0.25 0.40 0.58 0.70 0.78 0.80 0.78 0.76 0.74 | 0.30 0.40 0.50 0.60 0.70 0.72 0.74 0.75 0.75 |
| Wooden pews | Seating | `pews` | 0.08 0.10 0.12 0.15 0.17 0.18 0.20 0.20 0.20 | 0.30 0.40 0.50 0.60 0.70 0.72 0.74 0.75 0.75 |
| Water surface | Outdoor | `water` | 0.01 0.01 0.01 0.01 0.02 0.02 0.03 0.03 0.03 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
| Grass / soil | Outdoor | `grass` | 0.05 0.11 0.26 0.60 0.69 0.92 0.99 0.99 0.99 | 0.20 0.25 0.35 0.45 0.55 0.62 0.68 0.70 0.72 |
| Trees / vegetation | Outdoor | `forest_edge` | 0.10 0.15 0.25 0.40 0.55 0.65 0.75 0.80 0.80 | 0.50 0.60 0.70 0.80 0.85 0.90 0.90 0.90 0.90 |
| Open (no surface) | Outdoor | `open` | 1.00 1.00 1.00 1.00 1.00 1.00 1.00 1.00 1.00 | 0.03 0.03 0.04 0.05 0.06 0.08 0.10 0.12 0.14 |
