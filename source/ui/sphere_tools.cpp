/*
  ==============================================================================

    The curve strip: see sphere_tools.h.

  ==============================================================================
*/

#include "sphere_tools.h"
#include "band_panel.h"
#include "theme.h"

namespace threedq
{

namespace
{
constexpr float curveStripMaxWidth = 456.0f; // as wide as the band panel
const juce::Colour spectrumColour (110, 170, 255);

juce::Colour bandColour (const Band& b)
{
    if (b.muted || (! b.isCut() && std::abs (b.displayGain()) < 0.05f))
        return warmGrey;
    return b.isCut() || b.displayGain() < 0 ? cutColour : boostColour;
}

void strokeOf (juce::Graphics& g, const juce::Path& p, float thickness)
{
    g.strokePath (p, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

juce::Rectangle<float> circle (juce::Point<float> c, float r)    { return { c.x - r, c.y - r, r * 2.0f, r * 2.0f }; }
}

juce::String facingName (float lon)
{
    const float deg = juce::radiansToDegrees (std::remainder (lon, twoPi));
    struct Named { float deg; const char* name; };
    constexpr Named named[] { { -180.0f, "Side" }, { -90.0f, "Left" }, { 0.0f, "Mid" }, { 90.0f, "Right" }, { 180.0f, "Side" } };

    for (const auto& n : named)
        if (std::abs (deg - n.deg) <= 15.0f)
            return n.name;

    for (size_t i = 0; i + 1 < std::size (named); ++i)
        if (deg > named[i].deg && deg < named[i + 1].deg)
            return juce::String (named[i].name) + " / " + named[i + 1].name;

    return "Mid";
}

//==============================================================================
CurveStrip CurveStrip::make (float width, float height, float panelTop)
{
    CurveStrip s;
    s.unit = uiScale (width, height);
    const float u = s.unit;
    const float stripWidth = std::min (width - 8.0f * u, curveStripMaxWidth * u);
    const float bottom = std::min (panelTop - curveStripGap * u, height - (bottomBarHeight + curveStripGap) * u);
    s.area = { (width - stripWidth) / 2.0f, bottom - curveStripHeight * u, stripWidth, curveStripHeight * u };
    s.plot = s.area.reduced (10.0f * u, 7.0f * u);
    return s;
}

float CurveStrip::xForFreq (float f) const
{
    return plot.getX() + plot.getWidth() * std::log (f / minFreq) / std::log (maxFreq / minFreq);
}

float CurveStrip::freqForX (float x) const
{
    return std::clamp (minFreq * std::pow (maxFreq / minFreq, (x - plot.getX()) / plot.getWidth()), minFreq, maxFreq);
}

float CurveStrip::yForDb (float db) const
{
    return plot.getCentreY() - std::clamp (db, -rangeDb, rangeDb) / rangeDb * plot.getHeight() / 2.0f;
}

float CurveStrip::dbForY (float y) const
{
    return (plot.getCentreY() - y) / (plot.getHeight() / 2.0f) * rangeDb;
}

juce::Point<float> CurveStrip::nodePosition (const BandSet& bands, const Band& b, float facingLon) const
{
    const float f = latToFreq (b.lat);
    return { xForFreq (f), yForDb (b.isCut() ? responseDb (bands, f, facingLon) : b.gainDb) };
}

int CurveStrip::bandAt (const BandSet& bands, float facingLon, juce::Point<float> position) const
{
    int best = -1;
    float bestDistance = 10.0f * unit;
    for (const auto& b : bands)
    {
        const float d = position.getDistanceFrom (nodePosition (bands, b, facingLon));
        if (d <= bestDistance)
        {
            best = b.id;
            bestDistance = d;
        }
    }
    return best;
}

void CurveStripSpectrum::update (const StereoSpectrum::Result& spectrum, float facingLon, float dt)
{
    constexpr int n = StereoSpectrum::numBands;
    const float phi = pi / 4.0f + facingLon / 2.0f;
    const float c = std::cos (phi), s = std::sin (phi);
    std::array<float, n> level;

    for (size_t b = 0; b < (size_t) n; ++b)
    {
        const float power = std::max (0.0f, c * c * spectrum.ll[b] + s * s * spectrum.rr[b] + 2.0f * c * s * spectrum.lr[b]);
        const float db = 10.0f * std::log10 (power + 1.0e-20f);
        level[b] = std::clamp ((db + 84.0f) / 72.0f, 0.0f, 1.0f); // -84 to -12 dBFS a band
    }

    const float attack = 1.0f - std::exp (-dt / 0.02f), release = 1.0f - std::exp (-dt / 0.25f);
    for (int b = 0; b < n; ++b)
    {
        // A light blur across frequency, so it reads as a shape.
        float sum = 0, weight = 0;
        for (int k = -2; k <= 2; ++k)
            if (b + k >= 0 && b + k < n)
            {
                const float w = 3.0f - (float) std::abs (k);
                sum += w * level[(size_t) (b + k)];
                weight += w;
            }

        const float target = sum / weight;
        auto& h = held[(size_t) b];
        h += (target - h) * (target > h ? attack : release);
    }
}

void drawCurveStrip (juce::Graphics& g, const CurveStrip& strip, float dpr, const BandSet& bands, float facingLon,
                     const CurveStripSpectrum& spectrum, int hot, int selected)
{
    juce::Graphics::ScopedSaveState save (g);
    g.addTransform (juce::AffineTransform::scale (dpr));
    const float u = strip.unit;
    const auto& plot = strip.plot;

    g.setColour (graphite.withAlpha (0.86f));
    g.fillRoundedRectangle (strip.area, 9.0f * u);
    g.setColour (warmGrey.withAlpha (0.22f));
    g.drawRoundedRectangle (strip.area, 9.0f * u, 1.0f * u);

    // The spectrum along the facing line, from the bottom.
    {
        juce::Path fill;
        const auto& levels = spectrum.levels();
        fill.startNewSubPath (plot.getX(), plot.getBottom());
        for (int b = 0; b < StereoSpectrum::numBands; ++b)
        {
            const float f = (float) std::sqrt (StereoSpectrum::bandEdge (b) * StereoSpectrum::bandEdge (b + 1));
            fill.lineTo (strip.xForFreq (f), plot.getBottom() - levels[(size_t) b] * plot.getHeight());
        }
        fill.lineTo (plot.getRight(), plot.getBottom());
        fill.closeSubPath();
        g.setColour (spectrumColour.withAlpha (0.13f));
        g.fillPath (fill);
    }

    // Decades, and 0 dB.
    g.setFont (uiFont (8.0f * u));
    for (const auto& [f, name] : { std::pair { 100.0f, "100" }, std::pair { 1000.0f, "1k" }, std::pair { 10000.0f, "10k" } })
    {
        const float x = strip.xForFreq (f);
        g.setColour (textColour.withAlpha (0.06f));
        g.fillRect (x, plot.getY(), 1.0f * u, plot.getHeight());
        g.setColour (warmGrey.withAlpha (0.55f));
        g.drawText (name, juce::Rectangle<float> (x + 3.0f * u, plot.getBottom() - 10.0f * u, 30.0f * u, 10.0f * u), juce::Justification::centredLeft, false);
    }
    g.setColour (textColour.withAlpha (0.1f));
    g.fillRect (plot.getX(), plot.getCentreY() - 0.5f * u, plot.getWidth(), 1.0f * u);

    // The EQ's curve on the facing line, tinted above and below 0 dB.
    juce::Path curve, area;
    constexpr int samples = 200;
    for (int k = 0; k <= samples; ++k)
    {
        const float x = plot.getX() + plot.getWidth() * (float) k / samples;
        const float y = strip.yForDb (responseDb (bands, strip.freqForX (x), facingLon));
        k == 0 ? curve.startNewSubPath (x, y) : curve.lineTo (x, y);
    }
    area = curve;
    area.lineTo (plot.getRight(), plot.getCentreY());
    area.lineTo (plot.getX(), plot.getCentreY());
    area.closeSubPath();

    for (const bool above : { true, false })
    {
        juce::Graphics::ScopedSaveState clip (g);
        g.reduceClipRegion ((above ? plot.withBottom (plot.getCentreY()) : plot.withTop (plot.getCentreY())).toNearestIntEdges());
        g.setColour ((above ? boostColour : cutColour).withAlpha (0.14f));
        g.fillPath (area);
    }

    g.setColour (pale.withAlpha (0.9f));
    strokeOf (g, curve, 1.5f * u);

    // The bands: at their frequency and gain, fainter the less they act on this line.
    for (const auto& b : bands)
    {
        const auto at = strip.nodePosition (bands, b, facingLon);
        const float presence = 0.35f + 0.65f * bandOverlap (b, facingLon);
        const float r = 6.5f * u;

        if (b.id == selected || b.id == hot)
        {
            g.setColour (pale.withAlpha (b.id == selected ? 0.9f : 0.5f));
            g.drawEllipse (circle (at, r + 3.0f * u), 1.4f * u);
        }

        g.setColour (graphite);
        g.fillEllipse (circle (at, r + 1.0f * u));
        g.setColour (bandColour (b).withAlpha (presence));
        g.fillEllipse (circle (at, r));
        g.setFont (uiFont (8.0f * u, true));
        g.setColour (graphite);
        g.drawText (juce::String (bandNumber (bands, b.id)), circle (at, r), juce::Justification::centred, false);
    }

    g.setFont (uiFont (8.5f * u, true));
    g.setColour (warmGrey.withAlpha (0.75f));
    g.drawText (facingName (facingLon), juce::Rectangle<float> (plot.getX(), plot.getY(), 120.0f * u, 10.0f * u), juce::Justification::centredLeft, false);
}

int bandNumber (const BandSet& bands, int id)
{
    std::array<const Band*, maxBands> order;
    const int count = bandsByFrequency (bands, order);
    for (int i = 0; i < count; ++i)
        if (order[(size_t) i]->id == id)
            return i + 1;
    return 0;
}

} // namespace threedq
