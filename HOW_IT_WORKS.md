# How Grand Aster makes a note

Strike a note twice while the pedal is down. On the second strike the hammer meets strings already in motion, and the body is still ringing from the first strike. Lift the pedal while holding the key. Damping returns to other notes while the held one stays free. Grand Aster keeps track of both the struck strings and the shared vibration that makes these gestures sound different.

The instrument combines several physical approximations. It computes contact and changing vibration during playback. It also uses precomputed modes, losses and stereo responses. The hammer, strings and body each use a model suited to their part of the sound. They exchange forces and share key and pedal controls.

## From key velocity to a hammer strike

A curved response maps MIDI velocity to the hammer’s approach speed. The effective hammer mass, felt properties and strike position vary across the keyboard. The hammer head and a flexible, damped shank share the motion.

As the felt compresses, it gets stiffer. Its force also depends on how quickly compression changes, so the felt dissipates energy during contact. Each string in a unison presses against its own share of the felt. Small height differences can change when the strings meet the hammer and how long each one stays in contact.

The width and position of contact affect which string vibrations the hammer excites. A faster strike changes the force pulse and the balance of partials as well as the level. The solver takes smaller time steps in the upper register to follow the shorter contact. After the hammer separates, the string vibrations continue from their current amplitudes and phases.

## String scale, tuning and decay

The lowest eight keys each have one string, the next twelve have two, and the remaining keys have three. Together they give 236 playable strings. Length, tension, effective mass per unit length and stiffness vary by key. The bass scale accounts for winding and the behavior of the string core.

String stiffness pushes upper partials above exact multiples of the fundamental. This is *inharmonicity*. The preset also stretches the tuning across the keyboard. Stretch changes the pitch assigned to the whole note. Inharmonicity changes the spacing of the partials within it.

Small tuning differences and coupling between strings in a unison produce beating and change the balance of the sound as it decays. Where included, the model also couples motion in two transverse directions. Different modes lose energy at different rates, so the spectrum continues to evolve after contact ends.

In the bass and middle register through E4, transverse vibration also drives a simplified longitudinal response. Pairs of partials can produce additional components at their sum frequencies. These are sometimes called *phantom partials*.

## Bridges, frame and shared resonance

Each playable string supplies a changing force at the bridge and at its front support. The model uses the positions of these supports and the lengths of the string spans to calculate how forces excite the instrument.

The receiver represents motion of the soundboard, bridges, frame and attached strings with a smaller set of shared vibration patterns, or *modes*. The tables include the effects of wood stiffness, ribs, the iron frame and the string load. During playback the modes retain their motion across notes. Some energy can therefore remain in the shared system and excite resonances associated with unstruck strings.

This is the model’s approximation to sympathetic resonance. Coupling within a unison is part of the struck-string calculation. Forces from that calculation drive the shared receiver in one direction. The retained modes represent some pitches and resonances more closely than others.

## Dampers, release and sustain

A string loses energy even while the key is held. Releasing a damped key adds a separate loss as the felt returns. The response depends on where the felt touches the string, the width of the contact and the motion left in each mode. The top 22 keys ring freely after release.

For E4 the shared receiver follows a moving damper head with mass, gravity, a lifter and compliant felt contact. For the other damped keys it changes the loss rates over time. Lifting the dampers is faster than lowering them. These are different approximations to the same pedal and key gestures.

The sustain pedal lifts the dampers together. Releasing it leaves held keys free and lets the other dampers return. Pressing it again during the decay can preserve some of the remaining vibration. MIDI CC64 switches between fully raised and fully lowered pedal positions.

## Stereo sound

The receiver converts motion into pressure at two fixed virtual microphones. Each side has its own frequency response and propagation delays. A short stereo filter for each force input restores part of the response omitted by the smaller set of modes. The filters use a fixed response, so the moving receiver carries the changes due to key and pedal motion.

The plugin generates the strikes and ringing as you play. Its stored tables describe physical responses and voicing. The host’s gain control scales both channels together.

The [CPU design guide](docs/CPU_INSTRUMENT_DESIGN.md) follows the same signal through the workers and explains how to check sound, latency and real-time performance after a change.
