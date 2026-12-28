# CB Reflection 2 – Bauplan für den Neubau

**Ein Werkzeug, um Impulsantworten zu messen, zu erzeugen und zu bearbeiten, und jeden Klang in jeden Raum zu stellen.**
Plugin und App für Mac, iPad (und optional Windows/Linux), von CB Sounddesign.

Dieses Dokument beschreibt, wie CB Reflection von Grund auf neu gebaut werden sollte, damit es deutlich realistischer,
schneller und professioneller wird als die erste Version. Es fasst zusammen, was die erste Version kann, was davon
bleiben soll, was besser werden muss und in welcher Reihenfolge man baut.

---

## 0. Die wichtigsten Entscheidungen auf einen Blick

| Thema | Version 1 | Neubau |
|---|---|---|
| Raummodell | Schuhkarton, eine Dämpfung für alle Flächen, gleichmäßiger Nachhall | Materialien pro Fläche und Frequenzband, Streuung, Luftdämpfung, Raummoden, frequenzabhängiger Nachhall, optional freie Raumformen |
| Raumklang-Zwischenformat | direkt für ein Mikrofon gerechnet | **Ambisonics** (3. Ordnung) als Zwischenformat, daraus jedes Mikrofon, Stereo und Binaural |
| Kompatibilität | bitgenau wie die CB-Spaces-Web-App (bremst jede Verbesserung) | eigene, freie Engine; CB-Spaces-Rezepte werden nur noch **importiert**, nicht exakt nachgerechnet |
| Bewegung | jede Änderung berechnet die ganze IR neu und blendet über | **Hybrid**: frühe Reflexionen in Echtzeit (stufenlos automatisierbar), Nachhall als Faltung |
| Faltung | JUCE-Faltung | eigene, partitionierte Faltung mit SIMD bzw. Apple Accelerate |
| Messung | Sinus-Sweep, Latenz-Kalibrierung, Mittelung | dazu Mikrofon-Kalibrierdateien, Rauschboden-Entfernung, ISO-3382-Auswertung, Mehrkanal-/B-Format-Messung |
| Bedienung | 4 Seiten, Szenen, Vorschau | dazu Rückgängig/Wiederholen, A/B-Vergleich, Materialwahl pro Fläche, Seitenansicht, lautheitsangeglichener Vergleich |
| Projekt | ohne Git-Repository entstanden, Code zweimal verloren | **vom ersten Tag an GitHub-Repository + CI** |

---

## 1. Was Version 1 kann (Ausgangsbasis)

Alles hiervon soll im Neubau mindestens gleichwertig wieder da sein.

- **Formate:** AU, VST3 und Standalone auf dem Mac (universal), VST3/LV2/Standalone unter Linux, AUv3 + App auf dem iPad.
- **Space:** Quelle auf einer Raumkarte ziehen (Entfernung, Richtung, Höhe, Quellbreite). 12 modellierte Räume,
  Mikrofone binaural/ORTF/XY/AB/Mono. Direktschall, frühe Reflexionen und Nachhall getrennt regelbar, Nachhall
  strecken, Pre-Delay, Low-/High-Cut auf dem Hall, Stereobreite (M/S), Mix, Ausgang.
- **Edit:** zerstörungsfrei: Anfang/Ende beschneiden, Hüllkurve zeichnen, Ein-/Ausblenden, Höhen im Nachhall
  abdunkeln, umkehren, Lautheit halten, Formen (Tighten, Gate, Swell, Less early).
- **Design:** synthetische IRs, 19 Presets über 5 Verfahren (FDN, Schuhkarton, modal, Feder, Rauschen).
- **Capture:** exponentielle Sinus-Sweeps, im selben Audio-Callback abgespielt und aufgenommen (sampelgenau),
  Latenz-Kalibrierung, Mittelung mehrerer Sweeps, True Stereo (L, dann R), Klirrfaktor-Bericht.
- **Vorschau:** eingebaute, synthetisch erzeugte Testklänge (Klick, Klatschen, Snare, Drumloop, Gitarre, Stimme) oder
  eigene Datei, Loop, Dry-Vergleich.
- **Szenen** (24 fertige, eigene speicherbar), **Rezepte** (Einstellungen als Text), WAV-Export mit eingebettetem
  Rezept, 4-Kanal-True-Stereo-Export.
- **Technik, die sich bewährt hat:** null Latenz; der Audio-Thread allokiert, gibt frei und blockiert nie; neue IRs
  werden im Hintergrund gebaut und per Zeiger übergeben; der Hall bleibt stumm, bis die erste echte IR läuft
  (kein „trockener Hall“); Offline-Bounces warten auf den Raum; alle Eingaben (Rezepte, Sessions, Dateien) gelten als
  nicht vertrauenswürdig und werden begrenzt; Fuzzing, Sanitizer, Plugin-Validierung in CI.

---

## 2. Architektur

### 2.1 Schichten

```
┌───────────────────────────────────────────────────────────────┐
│ UI (JUCE-Komponenten, skalierbar, Touch-tauglich)              │
├───────────────────────────────────────────────────────────────┤
│ Plugin-Schicht: Parameter, Zustand, Undo, Szenen, Host-Anbindung│
├──────────────────────────┬────────────────────────────────────┤
│ Echtzeit-Engine          │ Hintergrund-Engine (Worker-Threads) │
│ (Audio-Thread)           │                                    │
│ • frühe Reflexionen als  │ • Raumakustik-Simulation           │
│   bewegliche Delay-Taps  │ • Nachhall-Synthese pro Band       │
│ • partitionierte Faltung │ • IR-Bearbeitung (Edit)            │
│ • Filter, Breite, Mix    │ • Messung auswerten (Capture)      │
│ • Messung abspielen/aufn.│ • Analyse (ISO 3382)               │
├──────────────────────────┴────────────────────────────────────┤
│ DSP-Kern „cbr2“: reines C++20, keine JUCE-Abhängigkeit, eigene │
│ Tests, läuft auch als Kommandozeilen-Tool                      │
└───────────────────────────────────────────────────────────────┘
```

- **Der DSP-Kern bleibt getrennt** von Plugin und UI (das war in Version 1 richtig). Er ist eine eigene Bibliothek mit
  eigenen Tests und einem Kommandozeilen-Renderer (`cbr2-render recipe.json out.wav`), damit Klangänderungen ohne
  Plugin geprüft werden können.
- **Keine Bindung mehr an JavaScript-Bitgenauigkeit.** Kein `-ffp-contract=off`, keine JS-kompatible Zufallsfolge als
  Pflicht. Der Kern darf SIMD, FMA und schnellere Algorithmen nutzen. Reproduzierbarkeit kommt stattdessen aus einer
  **Engine-Version** im Zustand (siehe 2.4).

### 2.2 Threads und Echtzeit-Regeln

- **Audio-Thread:** keine Allokation, keine Locks, die warten können, kein Freigeben, keine Datei-/Netzzugriffe, keine
  Logs. Übergaben nur über lock-freie Warteschlangen (SPSC) oder Atomics; alte Objekte gehen über eine
  „Müll“-Warteschlange zurück an einen Hintergrund-Thread.
- **Worker-Pool** (2–4 Threads je nach Gerät) für Simulation, Nachhall, Edit und Analyse; Aufträge sind abbrechbar
  (neue Einstellung → alter Auftrag wird verworfen).
- **Prüfen statt hoffen:** in CI mit clangs **RealtimeSanitizer** (`-fsanitize=realtime`, `[[clang::nonblocking]]` am
  Audio-Callback), dazu ThreadSanitizer und AddressSanitizer.

### 2.3 Framework

- **JUCE** (aktuelle Version) bleibt die pragmatische Wahl: AU, AUv3, VST3, AAX, LV2, Standalone und iOS aus einem
  Code. Für den Verkauf ist die **kommerzielle JUCE-Lizenz** nötig (oder Veröffentlichung unter AGPLv3).
- Zusätzlich **CLAP** als Format anbieten (über das CLAP-Erweiterungsmodul für JUCE), weil Bitwig, Reaper und andere
  es zunehmend bevorzugen.
- Alternativen, falls die Lizenz nicht passt: iPlug2 (freie Lizenz, weniger Komfort) oder nativ (Apple AUv3 +
  Steinberg VST3 SDK direkt), deutlich mehr Eigenarbeit.

### 2.4 Zustand, Versionen, Rezepte

- **Ein Zustandsobjekt** (Raum, Materialien, Quelle, Hörer, Engine-Einstellungen, Edits, geladene/gemessene IRs) mit
  `engineVersion`. Eine Session, die mit Engine 2.0 gespeichert wurde, rechnet auch in 2.3 mit 2.0-Verhalten
  (alte Algorithmen bleiben im Kern erhalten und getestet).
- **Rezepte** als versioniertes JSON-Schema (`"schema": "cb-reflection/2"`), dokumentiert, mit Validierung und
  Begrenzung jedes Werts. Importer für CB-Spaces-Rezepte und Version-1-Rezepte (klanglich ähnlich, nicht bitgenau).
- **Undo/Redo** über das gesamte Zustandsobjekt (nicht nur Parameter), mit sinnvoller Zusammenfassung von Drag-Gesten.
- **A/B-Vergleich:** zwei vollständige Zustände, umschaltbar, kopierbar.

---

## 3. Die neue Raum-Engine (der größte Gewinn an Realismus)

### 3.1 Raumgeometrie

- **Stufe 1:** Quader (wie bisher), aber jede der 6 Flächen mit eigenem Material.
- **Stufe 2:** einfache Erweiterungen: Dachschräge, L-Form, Podest/Bühne, Säulen, große Möbel als Quader-Hindernisse.
- **Stufe 3:** freie Raumform aus Polygonen (Grundriss zeichnen, Höhe pro Raum oder pro Ecke).
- Bei Stufe 2/3 funktioniert die reine Spiegelquellen-Methode nicht mehr allein → **Hybrid aus Spiegelquellen (für die
  frühen Reflexionen, mit Sichtbarkeitsprüfung) und Strahlverfolgung (für Streuung und Nachhall-Aufbau)**.

### 3.2 Materialien

- Absorptionsgrad α und Streugrad s **pro Oktavband** (63 Hz bis 16 kHz, mindestens 125 Hz bis 8 kHz).
- Mitgelieferte Materialbibliothek (Beispiele, typische Lehrbuchwerte, vor Verwendung mit Quellen abgleichen):

| Material | 125 | 250 | 500 | 1k | 2k | 4k |
|---|---|---|---|---|---|---|
| Beton, gestrichen | 0.01 | 0.01 | 0.02 | 0.02 | 0.02 | 0.02 |
| Putz auf Mauerwerk | 0.01 | 0.02 | 0.02 | 0.03 | 0.04 | 0.05 |
| Holzboden | 0.15 | 0.11 | 0.10 | 0.07 | 0.06 | 0.07 |
| Teppich auf Beton | 0.02 | 0.06 | 0.14 | 0.37 | 0.60 | 0.65 |
| Glasfenster | 0.35 | 0.25 | 0.18 | 0.12 | 0.07 | 0.04 |
| Schwerer Vorhang | 0.07 | 0.31 | 0.49 | 0.75 | 0.70 | 0.60 |
| Akustikplatte | 0.30 | 0.60 | 0.80 | 0.90 | 0.90 | 0.85 |

- Eigene Materialien anlegen; Presets für typische Räume setzen Materialien statt einer pauschalen „Dämpfung“.
- Optional: Material-Kalibrierung aus einer Messung (siehe 5.4).

### 3.3 Frühe Reflexionen

- **Spiegelquellen-Methode** bis Ordnung 3–6 (einstellbar), pro Pfad:
  - Laufzeit und Abstandsdämpfung (1/r),
  - Produkt der Reflexionsfaktoren √(1−α) der getroffenen Flächen **pro Band**,
  - **Luftdämpfung** nach ISO 9613-1 (abhängig von Temperatur und Luftfeuchte, einstellbar) **pro Band**,
  - Einfallsrichtung (Azimut, Elevation) am Hörer,
  - Abstrahlung der Quelle in Richtung des Pfads (siehe 3.6).
- **Streuung:** der Anteil s jeder Reflexion geht nicht in den spiegelnden Pfad, sondern in einen diffusen Anteil
  (über Strahlverfolgung oder als „diffuser Regen“ verteilt). Das nimmt den metallischen Klang und die Flatterechos
  der reinen Spiegelquellen-Methode.
- Sichtbarkeitsprüfung, sobald Hindernisse oder nicht-konvexe Räume im Spiel sind.
- Die Pfade werden als Liste (Zeit, Richtung, Bandpegel) an die Echtzeit-Engine (3.8) bzw. an den IR-Renderer gegeben.

### 3.4 Nachhall (später Teil)

- **Nachhallzeit pro Band aus Raum und Materialien** nach Eyring (für stark gedämpfte Räume) bzw. Sabine, inklusive
  Luftabsorption (4mV):
  `T60(f) = 0.161·V / (−S·ln(1−ᾱ(f)) + 4·m(f)·V)`.
  Der Nutzer kann pro Band zusätzlich korrigieren (z. B. „Bass länger“), statt die Werte zu ersetzen.
- **Synthese:** gefilterte Rauschhüllkurven pro Band mit exakt der gewünschten Abklingrate, Echodichte, die über die
  Zeit zunimmt; alternativ ein **Feedback Delay Network** mit pro Band abgestimmten Dämpfungsfiltern, dessen
  Impulsantwort aufgenommen wird.
- **Übergang frühe Reflexionen → Nachhall** zur „Mixing Time“ (grob √V in Millisekunden, V in m³), nicht hart, sondern
  über ein Überblendfenster; Energie am Übergang angeglichen.
- **Räumlicher Nachhall:** der Nachhall ist nicht nur „links/rechts dekorreliert“, sondern kommt in Ambisonics aus
  allen Richtungen (diffus, mit leichter Richtungsgewichtung je nach Raumform).

### 3.5 Raummoden (tiefe Frequenzen)

- Unterhalb der Schroeder-Frequenz `f_s ≈ 2000·√(T60/V)` verhalten sich kleine Räume nicht diffus, sondern dröhnen
  bei ihren Eigenfrequenzen.
- Eigenfrequenzen eines Quaders: `f = c/2·√((nx/Lx)² + (ny/Ly)² + (nz/Lz)²)`; axiale, tangentiale und schräge Moden
  mit ihrer Dämpfung (aus den Materialien) und der Kopplung an Quell- und Hörerposition (Kosinus-Formen).
- Umgesetzt als Summe gedämpfter Sinus-Resonanzen im Bassbereich, die den Rauschnachhall dort ersetzen. Das macht
  Kabinen, Bäder, Autos und kleine Wohnzimmer glaubwürdig.

### 3.6 Quelle

- **Abstrahlcharakteristik pro Band:** Kugel, Niere, menschliche Stimme, Gitarrenverstärker, Lautsprecher, Trompete.
  Eine Stimme, die sich wegdreht, wird dumpfer und halliger.
- **Blickrichtung der Quelle** als eigener Parameter (auf der Karte als Pfeil).
- **Quellausdehnung** (wie bisher „Source width“), aber physikalisch: mehrere dekorrelierte Teilquellen.

### 3.7 Hörer und Ausgabe: Ambisonics als Zwischenformat

- Die Simulation rechnet die Raumantwort in **Ambisonics 3. Ordnung** (16 Kanäle) am Hörerort.
- Daraus wird per Dekodierung erzeugt:
  - **virtuelle Mikrofone** mit echter, frequenzabhängiger Richtcharakteristik: Kugel, Niere, Superniere, Acht,
    Paare (XY, ORTF, NOS, AB mit Abstand, MS, Blumlein), Decca-Tree, Surround-Arrays,
  - **Binaural** über HRTF-Datensätze im SOFA-Format (mehrere wählbar; frei lizenzierte Datensätze verwenden, Lizenz
    jedes Datensatzes vor Verwendung prüfen), optional mit Kopf-Drehung,
  - **Mehrkanal-Formate** (5.1, 7.1.4) und **Ambisonics-Export** (AmbiX) für Immersive-Audio-Workflows.
- Vorteil: Mikrofon wechseln heißt nur neu dekodieren, nicht neu simulieren → sofort.

### 3.8 Echtzeit-Hybrid für Bewegung

- **Frühe Reflexionen** (die ersten ~50–100 ms) laufen in Echtzeit als **Delay-Taps mit interpolierten Zeiten** und
  Bandfiltern pro Tap, direkt in Ambisonics bzw. ins Mikrofonformat gerendert. Positionsänderungen werden
  pro Block geglättet → stufenlose Automation ohne Überblendartefakte, physikalisch korrekter Doppler-Effekt
  optional.
- **Nachhall** bleibt Faltung (hängt kaum von der Position ab und wird nur bei Raum-/Materialänderungen neu
  gebaut, dann mit Überblendung).
- Für gemessene und geladene IRs bleibt reine Faltung der Weg (wie bisher).

### 3.9 Kalibrierung gegen echte Räume

- Mit Capture (Kapitel 5) echte Räume messen, Kennwerte nach ISO 3382 auswerten und die Presets so lange abstimmen,
  bis T20/T30, EDT, C50/C80 und Direktschall-Anteil innerhalb vorgegebener Toleranzen liegen.
- Diese Vergleichsmessungen werden **Golden Tests** in CI (siehe 9).

---

## 4. Faltung

- **Eigene partitionierte Faltung:** erste Partition sehr klein (oder direkte Faltung) für null Latenz, danach
  wachsende Blöcke (nicht-uniform, nach Gardner bzw. Garcia), FFT über **Apple Accelerate (vDSP)** auf Mac/iPad und
  eine schnelle freie FFT (z. B. pffft) auf anderen Plattformen.
- **Hintergrund-Threads** für die großen Partitionen (zeitlich verteilt), der Audio-Thread rechnet nur die kleinen.
- **True Stereo** (LL, LR, RL, RR) und **Ambisonics-Faltung**; automatische Vereinfachung, wenn die IR es erlaubt
  (z. B. RL = LL und RR = LR → eine Faltung von L+R, das hat Version 1 schon gemacht).
- **Überblendung** zwischen alter und neuer IR ohne Knackser, IR-Wechsel lock-frei.
- CPU-Budget dokumentieren und testen: z. B. „30 s True-Stereo-IR bei 48 kHz, 64er Puffer, unter X % auf iPad mini“.

---

## 5. Capture (Messung)

### 5.1 Beibehalten

- Exponentieller Sinus-Sweep (Farina), im selben Audio-Callback abgespielt und aufgenommen, Latenz-Kalibrierung per
  Loopback, Mittelung mehrerer Sweeps, True Stereo, Klirrfaktor aus den harmonischen IRs, Peak-to-Noise.
- Auf dem iPad: Audio-Session im Modus „Measurement“ (keine automatische Verstärkung, keine Sprachverarbeitung).

### 5.2 Neu

- **Mikrofon-Kalibrierdateien** laden (Frequenzgang-Textdateien der gängigen Messmikrofone) und herausrechnen.
- **Lautsprecher-Korrektur:** Frequenzgang des Lautsprechers einmal messen (nah, im Freifeld oder gefenstert) und
  aus Raummessungen herausrechnen.
- **Rauschboden entfernen:** das Ende der IR mit dem Verfahren nach Lundeby erkennen und den verrauschten Ausklang
  durch die extrapolierte Abklingkurve (Rauschen mit passender Hüllkurve) ersetzen. Riesiger Qualitätsgewinn für
  echte Messungen.
- **Mehrere Positionen:** Messreihe über mehrere Hörer-/Quellpositionen, Mittelwerte und Streuung der Kennwerte.
- **Mehrkanal- und B-Format-Messung** (Ambisonics-Mikrofone wie Ambeo/Zoom H3-VR), damit gemessene Räume ebenfalls
  frei auf jedes Mikrofon dekodiert werden können.
- **Geführter Ablauf** mit Pegelcheck (zu leise/übersteuert), Hintergrundgeräusch-Messung vor dem Sweep und klaren
  Fehlermeldungen.
- Export der Rohaufnahmen zusätzlich zur IR (zum späteren Neu-Auswerten).

### 5.3 Auswertung nach ISO 3382

- Schroeder-Rückwärtsintegration mit Lundeby-Abschneidepunkt, **EDT, T20, T30, C50, C80, D50, Schwerpunktzeit Ts,
  DRR**, pro Oktav- und Terzband, als Tabelle und Diagramm, exportierbar (CSV/PDF).

### 5.4 Messung → Modell

- Aus einer Messung Materialien schätzen (Optimierung der α-Werte, bis die Simulation die gemessenen Kennwerte trifft)
  → „diesen Raum nachbauen und dann die Quelle verschieben“.

---

## 6. Edit (Bearbeitung)

- Alles aus Version 1 (zerstörungsfrei, Trim, Hüllkurve, Fades, Abdunkeln, Umkehren, Lautheit, Formen).
- **Neu:**
  - Abklingzeit pro Band verändern (ein Raum mit „mehr Bass-Nachhall“, ohne neu zu messen),
  - **Direktschall / Frühe / Nachhall trennen** auch bei gemessenen IRs (automatische Erkennung der Übergänge),
    damit die Balance-Regler auf jede IR wirken,
  - Rauschboden-Entfernung (siehe 5.2),
  - Prädelay ausgleichen/entfernen (Onset-Erkennung),
  - EQ der IR (parametrisch, mit Anzeige),
  - Stereo/True-Stereo/Ambisonics-Umwandlung,
  - Spektrogramm-Ansicht der IR,
  - Edits als Kette (Reihenfolge sichtbar, einzeln abschaltbar).

---

## 7. Design (synthetische Räume)

- Die 5 Verfahren aus Version 1 (FDN, Schuhkarton, modal, Feder, Rauschen) behalten, aber an die neue Nachhall-Synthese
  pro Band anbinden.
- Neu: **Platte** (physikalisches Plattenmodell), **Bandecho/Kammer**, **„unmögliche“ Räume** (nicht-physikalische
  Abklingkurven, Shimmer als IR-Design), Morphing zwischen zwei Designs.

---

## 8. Bedienung (UI/UX)

- **Skalierbar und Touch-tauglich** (Version 1 hat das schon gelöst): Layout für eine Mindestgröße, darunter wird
  skaliert; Menüs und Dialoge im Plugin-Fenster (Pflicht bei AUv3); große Griffpunkte bei Touch.
- **Ansichten:** Draufsicht **und** Seitenansicht (Höhe!), optional 3D. Flächen anklicken → Material wählen.
  Reflexionspfade einblendbar, Animation des Schallwegs (macht das Werkzeug erklärbar und verkäuflich).
- **Undo/Redo**, **A/B**, **Vorher/Nachher lautheitsangeglichen** (sonst gewinnt immer das Lautere).
- **Vorschau** aus Version 1 behalten (Play, Loop, Dry, eigene Datei), dazu Pegelangleichung und Solo von Direkt /
  Frühe / Nachhall.
- **Szenen** mit Kategorien, Suche, Favoriten, kurzer Beschreibung; eigene Szenen über iCloud zwischen Mac, App und
  AUv3 teilbar (auf dem iPad über eine **App Group**, die braucht den bezahlten Apple-Entwickler-Account).
- **Messwerte immer sichtbar** (RT60, C80, DRR, Hallradius), mit kurzer Erklärung per Tooltip/Info-Taste.
- **Barrierefreiheit:** Tastaturbedienung, VoiceOver-Beschriftungen (JUCE hat Accessibility-Unterstützung),
  ausreichende Kontraste.
- **Erklärtexte** auf Deutsch und Englisch (Lokalisierung von Anfang an einplanen).

---

## 9. Qualität und Tests

- **Kern:** Unit-Tests für jeden Baustein (FFT, Filter, Faltung, Spiegelquellen, Moden, Nachhall, Ambisonics-Kodierung
  und -Dekodierung, Analyse).
- **Physik-Tests:** gemessene T60 der Simulation gegen Eyring/Sabine-Vorhersage; Laufzeiten der ersten Reflexionen
  gegen Geometrie; Energieerhaltung; Ambisonics-Dekodierung gegen bekannte Richtungen.
- **Golden Tests:** feste Rezepte rendern und mit gespeicherten Referenzen vergleichen (Toleranz statt Bitgleichheit,
  damit Optimierungen möglich bleiben); Vergleich mit echten Messungen (3.9).
- **Echtzeit-Sicherheit:** RealtimeSanitizer, ThreadSanitizer, AddressSanitizer/UBSan in CI; Stresstests (IR-Wechsel,
  Messung starten/stoppen, Klangwechsel der Vorschau, während ein Audio-Thread läuft; Version 1 hatte das).
- **Fuzzing** aller Eingaben (Rezepte, Sessions, Audiodateien, SOFA-Dateien, Kalibrierdateien).
- **Plugin-Validierung:** auval (strict), pluginval (Stufe 10), clap-validator.
- **UI:** Screenshot-Tests aller Seiten in mehreren Größen (inkl. AUv3-Panel-Größe) und mit Touch-Ereignissen.
- **Leistung:** Benchmarks in CI (CPU pro Block, IR-Bauzeit), mit Grenzwerten, die nicht schlechter werden dürfen.

---

## 10. Plattformen, Build, Verteilung

- **Repository auf GitHub vom ersten Tag an**, jeder Arbeitsschritt als Commit. (Version 1 ist ohne Repository
  entstanden; der Code musste zweimal per Zip gerettet werden.)
- **CMake + Presets**, JUCE als Git-Submodul oder per FetchContent mit fester Version.
- **CI (GitHub Actions):** macOS (universal), Windows, Linux, iPad-Simulator; Tests, Sanitizer, Validierung bei jedem
  Push; signierte Builds und Notarisierung nur mit hinterlegten Secrets.
- **Mac:** AU, VST3, CLAP, AAX (braucht Avid-Entwicklerzugang und PACE-Signatur), Standalone; signiert und notarisiert,
  Installer-Paket.
- **iPad:** App + AUv3; Installation zum Testen per Skript ohne Xcode-Fenster (`install-ipad.sh` aus Version 1 hat
  sich bewährt); Verteilung über TestFlight und App Store (bezahlter Apple-Entwickler-Account, 99 €/Jahr).
- **Windows/Linux:** VST3, CLAP, Standalone (LV2 unter Linux).
- **Speicherplatz auf dem Entwicklungs-Mac einplanen:** Xcode, iOS-Gerätedaten und Builds brauchen schnell 20–40 GB;
  mindestens 30 GB frei halten.

---

## 11. Rechtliches

- **JUCE:** kommerzielle Lizenz für Verkauf ohne Offenlegung des Quellcodes (App Store verträgt sich nicht mit AGPLv3).
- **HRTF-Datensätze, Materialtabellen, Testklänge:** nur Daten mit passender Lizenz verwenden und die Lizenzen im
  Projekt ablegen; Testklänge weiterhin selbst synthetisieren.
- **Formate:** VST3 (MIT-Lizenz seit SDK 3.8), AAX (Avid-Vertrag), CLAP (MIT), AU (Apple).
- **Schriften** mit freier Lizenz (wie bisher Oswald und Space Mono, SIL OFL) und Lizenzdateien beilegen.
- **Plugin-Kennung** (Bundle-ID, Hersteller- und Plugin-Code) einmal festlegen und nie mehr ändern, sonst sehen Hosts
  ein neues Plugin.

---

## 12. Reihenfolge (Roadmap)

**Phase 1 – Fundament (alles aus Version 1, sauber neu)**
1. Repository, CMake, CI, Tests, Sanitizer vom ersten Tag an.
2. DSP-Kern: FFT, Filter, eigene partitionierte Faltung, Analyse (ISO 3382), WAV/AIFF/FLAC, Zustand + Rezepte v2.
3. Plugin-Schicht: Parameter, Zustand, Undo/Redo, A/B, Szenen; UI-Gerüst skalierbar und Touch-tauglich.
4. Capture und Edit auf Stand von Version 1, Vorschau, Export.

**Phase 2 – Realistischer Raum**
5. Materialien pro Fläche und Band, Luftdämpfung, Streuung, Eyring-Nachhall pro Band, Raummoden.
6. Ambisonics-Zwischenformat, virtuelle Mikrofone, Binaural über SOFA-HRTFs.
7. Abstrahlcharakteristik und Blickrichtung der Quelle.
8. Kalibrierung der Presets gegen echte Messungen.

**Phase 3 – Bewegung und Messung für Profis**
9. Echtzeit-Hybrid für frühe Reflexionen (stufenlose Automation).
10. Mikrofon-/Lautsprecher-Kalibrierung, Rauschboden-Entfernung, Messreihen, B-Format-Messung, Messung → Modell.

**Phase 4 – Erweiterungen**
11. Freie Raumformen (Hindernisse, Polygone, Strahlverfolgung), 3D-Ansicht.
12. Mehrkanal-/Immersive-Ausgabe, weitere Formate (AAX, CLAP), Windows.
13. Szenen-Bibliothek erweitern, Lokalisierung, Barrierefreiheit, Dokumentation, App Store.

---

## 13. Definition „fertig“ für jede Funktion

- Klang geprüft (Golden Test oder Messvergleich), Echtzeit-sicher (Sanitizer grün), gefuzzt, wenn sie Eingaben liest,
  in der UI bedienbar mit Maus **und** Touch, im Zustand gespeichert und per Undo umkehrbar, dokumentiert, in CI
  auf allen Plattformen gebaut.
