/*
  ==============================================================================

    SphereField: the sphere's particles. With no audio the surface's shape is
    the EQ. While audio plays it is a wave ball: each point's radius is the
    output's level at its frequency (up) and stereo position (around), so the
    shape is the sound, breathing with it. A mono signal has nothing at Side,
    so the back rests on a smooth inner sphere. The EQ shows as the difference
    from the input: a faint skin where the dry sound was, and the gap filled
    orange where a boost added level or red where a cut took it away. A band
    over silence changes nothing, so it shows nothing.
    With a sidechain coming in, its spectrum is a faint ghost shell just
    outside the sphere, laid out the same way (frequency up, stereo around). It
    glows where it meets loud audio on this track: where the two mask each
    other, and where a sidechained band has something to duck.
    Each frame it advances the springs and writes every glowing dot to a
    SpriteList. It knows nothing about the graphics API, so another backend can
    draw the same list by replacing SpriteRenderer alone. The band rings are in
    band_rings.cpp.

  ==============================================================================
*/

#pragma once

#include "../model/camera.h"
#include "../dsp/stereo_spectrum.h"
#include "sprites.h"

namespace threedq
{

class SphereField
{
public:
    SphereField();

    // sidechain: the sidechain input's spectrum, or null when none is connected.
    // spectrum: the output, after the EQ; input: before it, for the dry skin;
    // sidechain: null when none is connected.
    void update (const BandSet& bands, const Camera& camera, const StereoSpectrum::Result& spectrum,
                 const StereoSpectrum::Result& input, const StereoSpectrum::Result* sidechain,
                 double timeSeconds, float dt, SpriteList& out);

    // How strongly the lows, mids and highs glow behind the sphere: 0..1, slow.
    const std::array<float, 3>& getHazeLevels() const    { return hazeLevels; }

private:
    static constexpr int numSpectrumBands = StereoSpectrum::numBands;
    static constexpr int lonCells = 64;

    // A spectrum held and smoothed for display, and its level at every
    // frequency and stereo position (0..1, 60 dB).
    struct HeldSpectrum
    {
        // How it follows the audio: rise and fall times (s).
        float attack, release;
        std::array<float, numSpectrumBands> tilt {}; // a gain per band, applied when reading levels

        std::array<float, numSpectrumBands> heldLL {}, heldRR {}, heldLR {};
        std::array<float, numSpectrumBands> smoothLL {}, smoothRR {}, smoothLR {};
        std::array<float, numSpectrumBands * lonCells> levels {};
        // For the wave ball: how far out each point stands, 0..1. The band's
        // loudest direction sets its size on the dB scale; around the stereo
        // field it falls with amplitude, not dB, so a mono sound, with nothing
        // at Side, is a smooth egg towards Mid rather than a torn wall.
        bool shaped = false;
        std::array<float, numSpectrumBands * lonCells> shape {};
    };

    void buildParticles();
    void buildStyles();
    void updateSpectrum (const StereoSpectrum::Result& spectrum, float dt);
    float holdSpectrum (const StereoSpectrum::Result& spectrum, float dt, HeldSpectrum& held) const; // returns the peak
    void updateLevelTable (HeldSpectrum& held) const;
    float levelInBand (const HeldSpectrum& held, int particle, int band, bool shape) const;
    float audioLevelAt (const HeldSpectrum& held, int particle, bool shape = false) const;
    void addVortex (const Band& b, const BandSet& bands, const BandDirections& dirs, const Camera& camera,
                    float time, float dt, SpriteList& out);
    void addCutRings (const Band& b, const BandSet& bands, const BandDirections& dirs, const Camera& camera,
                      float time, float amount, SpriteList& out);
    void addShelfRings (const Band& b, const BandSet& bands, const BandDirections& dirs, const Camera& camera,
                        float time, float amount, SpriteList& out);
    void addBeltRings (const Band& b, const BandSet& bands, const BandDirections& dirs, const Camera& camera,
                       float time, float strength, SpriteList& out);
    void addLatitudeRing (const Band& b, float lat, float phase, const SpriteStyle& style, float fade, const BandSet& bands,
                          const BandDirections& dirs, const Camera& camera, SpriteList& out) const;
    // reach: a copy of the bands to work in; the band is put back as it was.
    void addRangeMarker (const Band& b, BandSet& reach, const BandDirections& dirs, const Camera& camera,
                         float time, SpriteList& out) const;
    void addRingDot (Vec3 dir, const BandSet& bands, const BandDirections& dirs, const Camera& camera,
                     const SpriteStyle& style, float alpha, SpriteList& out) const;
    const SpriteStyle& ringStyle (float db) const;

    int numParticles = 0;
    std::vector<float> pX, pY, pZ, pShell, pSize, pTwinkle, pTwinkleRate, pMid, pFreq, pCosLon, pSinLon, specPos, lonPos;
    std::vector<int> pColour, drawOrder; // drawOrder: the far half first, so nearer balls cover it
    std::vector<float> springOffset, springVelocity;

    std::vector<SpriteStyle> particleStyles, ballStyles, boostRingStyles, cutRingStyles; // ballStyles: paler, for the wave ball
    SpriteStyle midStyle {}, ghostStyle {}, maskStyle {}, dryStyle {}, raisedStyle {}, loweredStyle {};

    HeldSpectrum output, sidechain, wet, dry; // wet and dry: the ball's output and input
    std::array<float, lonCells> cellLL {}, cellRR {}, cellLR {};

    float audioMix = 0;
    float sidechainMix = 0; // eases in while a sidechain is coming in
    std::array<float, 3> hazeLevels {};

    std::array<float, maxBands> vortexAmount;

    // Each bell's displacement against the chord distance from its centre
    // (0..2), one row per band slot, rebuilt only when its gain or Q changes.
    // A particle then looks its bump up instead of working out the response.
    static constexpr int bellTableSize = 1024;
    std::vector<float> bellTables;
    std::array<float, maxBands> bellTableGain, bellTableQ, bellReach2; // bellReach2: squared chord past which it is flat

    const float* bellTable (const Band& b, float& reach2);
    // A bell's displacement at cosine dot from its centre: from its table when
    // that is up to date for it, otherwise worked out.
    float bellAt (const Band& b, float dot) const;
};

} // namespace threedq
