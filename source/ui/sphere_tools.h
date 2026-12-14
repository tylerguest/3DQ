/*
  ==============================================================================

    The curve strip, drawn over the sphere along the bottom when the band
    panel's graph button shows it: the familiar flat EQ curve for the stereo
    line facing you, over its spectrum, with the bands on it. Laid out in
    component pixels, with the layout its clicks are tested against.

  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../model/camera.h"
#include "../dsp/stereo_spectrum.h"

namespace threedq
{

//==============================================================================
// The stereo position facing the viewer for a yaw.
inline float facingLongitude (float yaw)    { return std::remainder (-yaw, twoPi); }

// "Mid", "Left", "Right", "Side" near those, or the two it lies between.
juce::String facingName (float lon);

//==============================================================================
// The curve strip. Component pixels throughout.
struct CurveStrip
{
    juce::Rectangle<float> area, plot;
    float unit = 1;
    static constexpr float rangeDb = 18.0f; // the plot's top and bottom

    // panelTop: the band panel's top edge as it slides (below the window when away).
    static CurveStrip make (float width, float height, float panelTop);

    float xForFreq (float f) const;
    float freqForX (float x) const;
    float yForDb (float db) const;
    float dbForY (float y) const;

    // Where a band's node sits on the strip: at its frequency and gain (a cut
    // at its cutoff on the curve).
    juce::Point<float> nodePosition (const BandSet&, const Band&, float facingLon) const;
    // The band whose node is under position, or -1.
    int bandAt (const BandSet&, float facingLon, juce::Point<float> position) const;
};

// The spectrum along the facing stereo line, held lightly so it reads steadily.
class CurveStripSpectrum
{
public:
    void update (const StereoSpectrum::Result&, float facingLon, float dt);
    const std::array<float, StereoSpectrum::numBands>& levels() const    { return held; } // 0..1

private:
    std::array<float, StereoSpectrum::numBands> held {};
};

void drawCurveStrip (juce::Graphics&, const CurveStrip&, float dpr, const BandSet&, float facingLon,
                     const CurveStripSpectrum&, int hot, int selected);

// A band's place counting up from the lowest, from 1, as the panel numbers it.
int bandNumber (const BandSet&, int id);

} // namespace threedq
