# Engine notes

## Why paths and histograms instead of "everything through Ambisonics"

The build plan suggests 3rd-order Ambisonics as the intermediate format. Order 3 blurs every reflection over
roughly ±30°, which costs exactly the localisation sharpness and binaural realism the product is about. So the
intermediate format is the receiver-independent *description* of the sound field (specular paths with exact
directions, energy/direction histograms, modes). Each receiver is rendered from it at full resolution; 3rd-order
Ambisonics is one of the receivers and an export format. Changing microphone or head rotation still does not
need a new simulation.

## Stages

1. **Image sources** (shoebox, all orders inside a time radius set by the quality: 600 / 5 000 / 24 000 images).
   Per path: wall reflection per band `sqrt((1-α)(1-s))`, source directivity towards the first wall, exact air
   absorption over the path length. Rendering: the band gains are interpolated to a smooth spectrum, turned into a
   minimum-phase filter in the complex-log domain, multiplied with the receiver's response for that direction and a
   fractional-delay phase – one inverse FFT per reflection and channel.
2. **Stochastic ray tracing** (3 000 / 14 000 / 60 000 rays) for everything with at least one diffuse bounce, and
   for specular sound beyond the image radius. Diffuse rain at every wall hit plus a detector sphere. Result: energy
   per band in 1 ms slots and direction-of-arrival statistics. The estimate is divided by the fitted decay, smoothed
   over a window that grows once the field has mixed, and multiplied back – so the tail decays evenly without
   biasing the decay time. Realised as Gaussian noise shaped in the STFT domain, several random plane waves per
   time-frequency cell drawn from the direction statistics, each through the exact receiver response; this gives
   the correct inter-channel coherence for every microphone set-up and for the head.
3. **Room modes** below the Schroeder frequency (at most 350 Hz, at most 3 000 modes), with damping from the wall
   absorption (grazing walls count half), evaluated at source and capsule positions including the pressure gradient
   for directional microphones. Faded in while the stochastic low end is faded out.
4. **Mix**: direct, early and late parts stay separate until the end (balance knobs), then pre-delay, cuts, width,
   the edit chain and loudness normalisation.

## Checks that guard the physics (`core/tests/test_room.cpp`, `test_project.cpp`)

* direct sound arrives at distance / c with level 1 / r,
* decay time within a few percent of Eyring in a diffuse room (250 Hz – 4 kHz),
* reverberant-to-direct energy within ±0.3 dB of diffuse-field theory in the mid bands,
* slot-to-slot level scatter of the tail no larger than that of band-limited noise.

## Convolver

Zero added latency: a 64-tap direct FIR head, then uniformly partitioned FFT stages of 64 and 512 samples on the
audio thread and 4 096 and 32 768 on a worker thread, connected by lock-free rings. Kernel changes cross-fade
(gains sum to one) with the complete input history, so there is no gap. The audio thread does not allocate, lock or
free. An offline bounce (`isNonRealtime`) runs everything synchronously. If a host renders faster than real time
*without* announcing it, the late partitions can arrive late – known limitation.
