<img src="3dq.png" alt="3DQ spatial stereo equalizer" width=100% />

# 3DQ: a spatial stereo equalizer

3DQ maps **frequency, stereo position, and gain** onto a luminous 3D sphere. Shape stereo EQ in a spatial view, then refine each band with familiar filter and dynamics controls.

**Current builds:** Linux VST3 and standalone.

[Quick Start](#quick-start) · [How the Sphere Works](#how-the-sphere-works) · [EQ Features](#eq-features) · [Project Map](#project-map) · [Roadmap](roadmap.md)

## Quick Start

The repository currently provides Linux Makefile builds for VST3 and standalone. Install a C++ toolchain, `make`, `pkg-config`, and the JUCE Linux development dependencies, including ALSA, FreeType, Fontconfig, EGL/OpenGL, and libcurl.

Initialize JUCE and build/install the VST3:

```sh
git submodule update --init --recursive
./build.sh --no-reaper
```

The script installs the plugin to `~/.vst3/3DQ.vst3`. Rescan plugins in your host if needed. Running `./build.sh` without `--no-reaper` also restarts REAPER after a successful install.

## How the Sphere Works

| Sphere position | Controls |
| --- | --- |
| **Latitude** | Frequency, mapped logarithmically from 20 Hz at the bottom to 20 kHz at the top. |
| **Longitude** | Stereo position: front is Mid, back is Side, −90° is left, and +90° is right. |
| **Height** | Gain: boosts rise above the surface and cuts dip below it. |

A stereo band wraps around the sphere. A band placed in the stereo field occupies a narrower position.

## EQ Features

- **Up to 12 bands** with peak, low-cut, high-cut, low-shelf, and high-shelf filters.
- **Precise shaping** with up to ±30 dB of band gain and Q from 0.025 to 40.
- **Dynamic EQ** on supported bands, detected from the band’s filtered signal or an external sidechain.
- **Band solo** to audition what a band affects.
- **Input and output trim** up to ±24 dB.

## Project Map

| Path | Contents |
| --- | --- |
| `source/dsp/` | EQ processing and DSP parameters |
| `source/model/` | Band and parameter models |
| `source/ui/` | Plugin interface |
| `source/render/` | Sphere and visualization rendering |
| `test/` | Test project (`test/3dq_tests.jucer`) |
| `roadmap.md` | Project status and planned work |

Linux is the currently configured build target. Additional operating systems and plugin formats are still being evaluated; see the [roadmap](roadmap.md).
