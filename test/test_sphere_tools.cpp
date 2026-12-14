/*
  ==============================================================================

    Tests for the sphere's helpers (source/ui/sphere_tools.h): the curve
    strip.

  ==============================================================================
*/

#include <JuceHeader.h>
#include "../source/ui/sphere_tools.h"
#include "../source/ui/theme.h"

namespace threedq::test
{

class SphereToolsTests final : public juce::UnitTest
{
public:
    SphereToolsTests() : juce::UnitTest ("Sphere tools", "3dq") {}

    static Vec3 direction (float lat, float lon)
    {
        const float c = std::cos (lat);
        return { c * std::sin (lon), std::sin (lat), c * std::cos (lon) };
    }

    static Band peak (float freq, float gain, bool stereo = true, float lon = 0)
    {
        Band b;
        b.lat = freqToLat (freq);
        b.gainDb = gain;
        b.q = 1.0f;
        b.stereo = stereo;
        b.lon = lon;
        return b;
    }

    void runTest() override
    {
        beginTest ("The strip's label names the side facing you, or the two it lies between");
        {
            expectEquals (facingName (facingLongitude (0.0f)), juce::String ("Mid"));
            expectEquals (facingName (facingLongitude (halfPi)), juce::String ("Left"));
            expectEquals (facingName (pi), juce::String ("Side"));
            expectEquals (facingName (juce::degreesToRadians (45.0f)), juce::String ("Mid / Right"));
        }

        beginTest ("The curve strip: above the panel, and its axes round-trip");
        {
            const float width = 900, height = 700, panelTop = 520;
            const auto strip = CurveStrip::make (width, height, panelTop);
            expectLessThan (strip.area.getBottom(), panelTop);
            expectGreaterThan (strip.area.getX(), 0.0f);
            expectLessThan (strip.area.getRight(), width);

            const auto away = CurveStrip::make (width, height, height + 10.0f);
            expectLessThan (away.area.getBottom(), height - bottomBarHeight * away.unit, "over the bottom bar with the panel away");

            for (const float f : { 20.0f, 100.0f, 2400.0f, 20000.0f })
                expectWithinAbsoluteError (strip.freqForX (strip.xForFreq (f)) / f, 1.0f, 1.0e-3f);
            for (const float db : { -12.0f, 0.0f, 9.0f })
                expectWithinAbsoluteError (strip.dbForY (strip.yForDb (db)), db, 1.0e-3f);
            expectLessThan (strip.xForFreq (100.0f), strip.xForFreq (1000.0f));
            expectLessThan (strip.yForDb (6.0f), strip.yForDb (0.0f), "boosts are up");

            BandSet bands;
            auto b = peak (1000.0f, 6.0f);
            bands.add (b);
            const int id = bands.begin()->id;
            const auto at = strip.nodePosition (bands, *bands.begin(), 0.0f);
            expectEquals (strip.bandAt (bands, 0.0f, at.translated (3, -2)), id);
            expectEquals (strip.bandAt (bands, 0.0f, at.translated (60, 0)), -1);
        }

        beginTest ("The flat curve is the EQ's real response on the facing line");
        {
            BandSet bands;
            bands.add (peak (1000.0f, 6.0f));
            expectWithinAbsoluteError (responseDb (bands, 1000.0f, 0.0f), 6.0f, 0.05f, "a stereo band acts everywhere");
            expectWithinAbsoluteError (responseDb (bands, 1000.0f, pi), 6.0f, 0.05f);

            BandSet mono;
            mono.add (peak (1000.0f, 6.0f, false, -halfPi));
            expectWithinAbsoluteError (responseDb (mono, 1000.0f, -halfPi), 6.0f, 0.05f, "a Left band on Left");
            expectWithinAbsoluteError (responseDb (mono, 1000.0f, halfPi), 0.0f, 0.01f, "and not on Right");
            expectWithinAbsoluteError (responseDb (mono, 1000.0f, 0.0f), 3.0f, 0.05f, "half on Mid");
        }

        beginTest ("Bands are numbered from the lowest, as the panel numbers them");
        {
            BandSet bands;
            for (const float f : { 5000.0f, 80.0f, 700.0f })
            {
                auto b = peak (f, 3.0f);
                b.id = bands.freeSlot();
                bands.add (b);
            }
            std::array<int, 3> numbers {};
            int i = 0;
            for (const auto& b : bands)
                numbers[(size_t) i++] = bandNumber (bands, b.id);
            expectEquals (numbers[0], 3);
            expectEquals (numbers[1], 1);
            expectEquals (numbers[2], 2);
        }
    }
};

static SphereToolsTests sphereToolsTests;

} // namespace threedq::test
