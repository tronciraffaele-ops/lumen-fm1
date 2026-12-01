# LUMEN

**Light out of the dark.** A custom firmware for the M-VAVE FM-1 for drone, ambient, minimalism, glitch and acid.

<p align="center">
  <img src="docs/card.png" width="240" alt="LUMEN's logo screen: the name with a small flame above it, NOCTIS under a thin line, a row of little flames at the bottom">
</p>

LUMEN is a fork of [FRASIL](https://github.com/styvesgoupil/frasil) by Styves Goupil (by way of NOCTIS-BT, a personal
build of it with Bluetooth MIDI). Pages, sequencers, scenes and the drone engine are FRASIL's. LUMEN adds:

- **A lighter drum engine.** About a third less CPU for the same sound (up to 45% less with several hits at once).
- **Acid sounds on every track.** ACID, ACID SQ and FUZZ on BASS (a 4-pole ladder filter, saturated inside the loop),
  LEAD, AURA and DRONE presets, and ACID and FUZZ drum kits.
- **An arpeggiator on the LEAD**, which also takes KEYS' chords in mono.
- **Minimalist arpeggio modes** on every arpeggiator: MODULI, SFASATO (phasing), ADDITIVO (additive), and six
  rhythmic figures with accents and rests.
- **EVOLVE and CHAOS on AURA, BASS and LEAD**, as on the drums: lines that slowly change while staying in their notes.
- **Two new drum kits**, LEGNI (woods: claves, marimba, shaker, bell, hands) and TRIBALE (big drum, djembe, talking
  drum, agogo), and eight new minimalist and tribal patterns.
- **New presets** for drones, bells, organs and mallets, grouped by family.
- **A big roller** for every choice by name (presets, kits, patterns, scales, LFO targets): the value changes as you
  turn, no SEL needed. It can be turned off (GLO › DISPLAY › ROLLER), except for the LFO targets.
- **A new logo screen**: the name comes out of the light, with a flame above it and a row of little flames that grow as
  you play.

Scenes made with FRASIL-based NOCTIS-BT load and sound the same.

## Install

> Install at your own risk. LUMEN is not affiliated with M-VAVE or with FRASIL. You can always put M-VAVE's firmware
> back.

- From [The Firmware Hub](https://thefirmwarehub.com), with Chrome or Edge.
- Or download `lumen-X.Y.Z.fwsc` from this repository's [releases](../../releases) and install it with any FM-1
  installer, such as fm1-base's `tools/fm1_install.py`.

Back up your scenes first. To leave LUMEN, install another firmware or M-VAVE's own the same way.

## Build

LUMEN builds like FRASIL, with [fm1-base](https://github.com/charlesvestal/fm1-base) (the `base/` submodule) and the
JieLi AC79 toolchain and SDK:

```sh
git clone --recursive https://github.com/tronciraffaele-ops/lumen-fm1
cd lumen-fm1
./build.sh                # the version in VERSION: app/build/lumen-X.Y.Z.fwsc
./build.sh --host         # the simulator, on your computer
```

See [`docs/FRASIL-README.md`](docs/FRASIL-README.md) for the toolchain, the simulator and FRASIL's own manual,
which covers everything LUMEN didn't change.

## Credits and licence

MPL-2.0, file by file (see [`LICENSE`](LICENSE) and [`LICENSING.md`](LICENSING.md)).

- [FRASIL](https://github.com/styvesgoupil/frasil) by Styves Goupil: the instrument LUMEN is built on.
- [fm1-base](https://github.com/charlesvestal/fm1-base) by Charles Vestal, and
  [felucca-bsp](https://github.com/hugelton/felucca-bsp), from Felucca by Leo Kuroshita (Hügelton Instruments).
- LUMEN's changes: NOCTIS.
