/*
  ==============================================================================

    SphereField: see sphere_field.h.

  ==============================================================================
*/

#include "sphere_field.h"
#include <limits>

namespace threedq
{

namespace
{
struct RGB
{
    float r, g, b;
};

RGB mixRGB (RGB a, RGB b, float t)
{
    return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}

constexpr int surfacePoints = 16000;
constexpr int hazePoints = 2200;
// Extra surface points for a big sphere: the dots stay nearly the same size in
// pixels, so without more of them a larger surface looks thinner and paler.
constexpr int firstExtraPoint = surfacePoints + hazePoints;
constexpr int extraPoints = 48000;
constexpr float extraStartRadiusPx = 200.0f;
constexpr float extraFadeCount = 2000.0f; // the newest extras fade in as the sphere grows
constexpr float extraEdgeFade = 0.2f;     // extras fade in over this much of the front half
constexpr float springUnset = 1.0e9f;     // an extra that wasn't drawn last frame
constexpr float bellFlat = 2.0e-4f;       // a bell's skirt this low is under a tenth of a pixel: not worked out
constexpr int numFrequencyColours = 24;
constexpr int tintSteps = 7;
constexpr int numTints = 1 + 2 * tintSteps; // none, then towards boost, then towards cut
constexpr int numRingColours = 24;
constexpr float poleDim = 0.82f;
constexpr float particleAlpha = 0.65f;
constexpr float particleSize = 0.78f;
// A soft light from the upper left, fixed to the view, so the sphere has form.
constexpr float lightX = -0.36f, lightY = 0.62f, lightZ = 0.7f;
constexpr float lightFloor = 0.74f, lightAmount = 0.46f;
constexpr float midLineWidth = 0.035f;

// A dot's colour is its frequency, on the log axis, until the EQ is changing
// real signal there. Orange and red only ever mean boost and cut.
struct ColourStop
{
    float t;
    RGB rgb;
};

constexpr std::array<ColourStop, 7> frequencyColours {{
    { 0.0f,  { 150,  96, 255 } }, // sub: violet
    { 0.17f, {  62, 120, 255 } }, // bass: blue
    { 0.33f, {  40, 205, 235 } }, // low mids: cyan
    { 0.5f,  {  70, 225, 120 } }, // mids: green
    { 0.67f, { 205, 235,  70 } }, // upper mids: lime
    { 0.83f, { 255, 225,  90 } }, // presence: yellow
    { 1.0f,  { 238, 240, 255 } }, // air: ice white
}};

constexpr RGB boostColour { 255, 120, 24 };
constexpr RGB cutColour   { 232, 52, 48 };

constexpr std::array<RGB, 3> boostRingRamp {{ { 255, 232, 176 }, { 255, 170, 60 }, { 255, 104, 14 } }};
constexpr std::array<RGB, 3> cutRingRamp   {{ { 255, 200, 186 }, { 235, 70, 62 }, { 186, 16, 22 } }};

RGB colourForFrequency (float t)
{
    size_t i = 0;
    while (i < frequencyColours.size() - 2 && t > frequencyColours[i + 1].t)
        ++i;

    const auto& a = frequencyColours[i];
    const auto& b = frequencyColours[i + 1];
    // Eased, so each range holds its own colour and changes over between ranges.
    const float along = std::clamp ((t - a.t) / (b.t - a.t), 0.0f, 1.0f);
    const auto c = mixRGB (a.rgb, b.rgb, along * along * (3.0f - 2.0f * along));
    const float y = std::sin ((t * 2.0f - 1.0f) * halfPi);
    const float k = 1.0f - (1.0f - poleDim) * y * y;
    return { c.r * k, c.g * k, c.b * k };
}

SpriteStyle makeStyle (RGB c, float profile)
{
    return { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, profile };
}

int frequencyColourOf (float y)
{
    return (int) std::lround ((std::asin (std::clamp (y, -1.0f, 1.0f)) / pi + 0.5f) * (numFrequencyColours - 1));
}

// The foot of the audio's scale, in dBFS per band (the analyser is calibrated:
// a full-scale sine reads 0 dB).
constexpr float levelFloorDb = -70.0f;

float powerToLevel (float power)
{
    const float db = 10.0f * std::log10 (power + 1.0e-20f);
    return std::clamp ((db - levelFloorDb) / 60.0f, 0.0f, 1.0f);
}

// Spectrum smoothing (s): quick enough to follow drums, slow enough to average
// out the frame-to-frame noise of the analysis.
constexpr float spectrumAttack = 0.035f;
constexpr float spectrumRelease = 0.24f;
constexpr float hazeAttack = 0.25f, hazeRelease = 0.9f; // seconds

// Spectra are blurred across frequency (a Gaussian, a fifth of an octave) so
// single harmonics don't show as rings. The analyser's bands are a 24th of an
// octave.
constexpr int blurRadius = 10;
constexpr float blurSigma = 4.8f;

// The wave ball: while audio plays, the surface is the sound. A point's radius
// is the level at its frequency and stereo position, quick enough to breathe
// with the drums.
constexpr float ballAttack = 0.02f, ballRelease = 0.18f; // seconds
// Each band holds a fixed fraction of an octave, so its level already climbs 3 dB an
// octave on pink noise against a per-bin analyser; this much more makes the
// 4.5 dB an octave a 2D EQ's analyser uses, so a typical mix stands level.
constexpr float ballTiltDbPerOctave = 1.5f;
constexpr float ballFloor = 0.3f, ballWidth = 0.55f; // in level units: -52 dBFS is the floor, -19 dBFS full size
// Radius at the floor and at full level. Silence sits on a smooth inner
// sphere, so where there's no sound (the back, Side, of a mono signal) the
// ball is round rather than torn.
constexpr float ballInner = 0.62f, ballTravel = 0.55f;
// Around the stereo field a band stands at least this fraction of its full
// height out, even where it has no sound at all (the Side of a mono signal).
constexpr float ballBack = 0.3f;
// While the ball shows, the dots lose most of their frequency colour, so
// orange and red only ever read as the EQ's boosts and cuts.
constexpr float ballPale = 0.72f;
constexpr RGB ballPaleColour { 226, 222, 212 };
// Where the EQ has moved the surface off the dry sound's by more than this
// (sphere radii, about 1.5 dB), the change shows: a faint skin at the dry
// level, and the gap filled, orange where a boost added level, red where a
// cut took it away.
constexpr float ballChangeShown = 0.015f;
constexpr float ballFillSpacing = 0.022f; // between fill dots, in sphere radii

float ballRadius (float shape)
{
    return ballInner + ballTravel * shape;
}

constexpr float springOmega = 2.0f * pi * 4.5f;
constexpr float springDamping = 0.42f;
constexpr float springStep = 1.0f / 120.0f;


// Audio, on a fixed scale in level units (60 dB = 1).
constexpr float levelRangeDb = 60.0f;
constexpr float loudFloor = 0.2f, loudWidth = 0.6f;  // -58 to -22 dBFS per band
constexpr float quietAlpha = 0.4f, loudAlpha = 1.5f, quietSize = 0.75f, loudSize = 1.75f;

// How much of a dot's colour the EQ gets: full at this many dB of change, on
// signal at least this loud coming in.
constexpr float tintFullDb = 12.0f;
constexpr float tintFloor = 0.25f, tintWidth = 0.3f;

// The sidechain's ghost shell: how far outside the surface it floats (sphere
// radii; louder floats further), how faint it is alone, and how bright where
// it meets loud audio on this track.
constexpr float ghostLift = 0.07f, ghostTravel = 0.05f;
constexpr float ghostAlpha = 0.22f, maskAlpha = 0.95f;
constexpr float maskShown = 0.3f; // clash past this draws in the mask colour

float randomFloat()
{
    static thread_local juce::Random random;
    return random.nextFloat();
}
}

SphereField::SphereField()
    : bellTables ((size_t) maxBands * (bellTableSize + 2))
{
    vortexAmount.fill (-1.0f);
    bellTableGain.fill (std::numeric_limits<float>::quiet_NaN());

    for (auto* held : { &output, &sidechain })
    {
        held->attack = spectrumAttack;
        held->release = spectrumRelease;
        held->tilt.fill (1.0f);
    }

    for (auto* held : { &wet, &dry })
    {
        held->attack = ballAttack;
        held->release = ballRelease;
        held->shaped = true;
        for (int b = 0; b < numSpectrumBands; ++b)
        {
            // Octaves from 1 kHz to the band's centre (the bands run 20 Hz to 20 kHz).
            const float octaves = std::log2 (20.0f * std::pow (1000.0f, ((float) b + 0.5f) / numSpectrumBands) / 1000.0f);
            held->tilt[(size_t) b] = std::pow (10.0f, ballTiltDbPerOctave * octaves / 10.0f);
        }
    }

    buildParticles();
    buildStyles();

    for (int c = 0; c < lonCells; ++c)
    {
        const float lon = ((float) c / lonCells) * twoPi - pi;
        const float phi = pi / 4.0f + lon / 2.0f;
        const float cp = std::cos (phi), sp = std::sin (phi);
        cellLL[(size_t) c] = cp * cp;
        cellRR[(size_t) c] = sp * sp;
        cellLR[(size_t) c] = 2.0f * cp * sp;
    }
}

void SphereField::buildParticles()
{
    numParticles = firstExtraPoint + extraPoints;
    const auto n = (size_t) numParticles;

    for (auto* v : { &pX, &pY, &pZ, &pShell, &pSize, &pTwinkle, &pTwinkleRate, &pMid, &pFreq, &pCosLon, &pSinLon,
                     &specPos, &lonPos, &springOffset, &springVelocity })
        v->assign (n, 0.0f);

    pColour.assign (n, 0);
    drawOrder.assign (n, 0);
    std::fill (springOffset.begin() + firstExtraPoint, springOffset.end(), springUnset);

    const float goldenAngle = pi * (3.0f - std::sqrt (5.0f));
    const float sizeScale = std::sqrt (5000.0f / surfacePoints);
    // Fibonacci lattice, jittered so its spiral rows don't show as moire stripes.
    const float spacing = std::sqrt (4.0f * pi / surfacePoints);
    auto jitter = [spacing] { return (randomFloat() - 0.5f) * spacing * 0.7f; };

    for (int i = 0; i < numParticles; ++i)
    {
        const auto s = (size_t) i;
        float x, y, z, shell;

        if (i < surfacePoints || i >= firstExtraPoint)
        {
            float y0, lon0;

            if (i < surfacePoints)
            {
                y0 = 1.0f - (((float) i + 0.5f) / surfacePoints) * 2.0f;
                lon0 = goldenAngle * (float) i;
            }
            else
            {
                // A low-discrepancy sequence: however many are in use, they're evenly spread.
                const auto k = (double) (i - firstExtraPoint);
                y0 = 2.0f * (float) std::fmod (0.5 + k * 0.7548776662, 1.0) - 1.0f;
                lon0 = twoPi * (float) std::fmod (0.5 + k * 0.5698402910, 1.0);
            }

            const float lat = std::clamp (std::asin (y0) + jitter(), -halfPi, halfPi);
            const float r = std::cos (lat);
            const float theta = lon0 + jitter() / std::max (r, 0.05f);
            x = std::cos (theta) * r;
            y = std::sin (lat);
            z = std::sin (theta) * r;
            shell = 1.0f + (randomFloat() - 0.5f) * 0.02f;
            pSize[s] = (0.5f + randomFloat()) * sizeScale;
            pTwinkleRate[s] = 0.6f + randomFloat() * 1.4f;
        }
        else
        {
            // Sparse haze just inside / outside the shell.
            const float u = randomFloat() * 2.0f - 1.0f;
            const float theta = randomFloat() * twoPi;
            const float r = std::sqrt (1.0f - u * u);
            x = r * std::cos (theta);
            y = u;
            z = r * std::sin (theta);
            shell = 0.85f + randomFloat() * 0.3f;
            pSize[s] = (0.3f + randomFloat() * 0.6f) * sizeScale;
            pTwinkleRate[s] = 0.4f + randomFloat() * 0.8f;
        }

        pX[s] = x;
        pY[s] = y;
        pZ[s] = z;
        pShell[s] = shell;
        pColour[s] = frequencyColourOf (y);
        pTwinkle[s] = randomFloat() * twoPi;

        // Mid (centre pan) meridian: lon 0 is the x = 0, z > 0 half of the sphere.
        const float w = std::exp (-(x * x) / (midLineWidth * midLineWidth));
        pMid[s] = i < firstExtraPoint && z > 0 && shell > 0.99f && shell < 1.01f && w > 0.05f ? w : 0.0f;

        const float lat = std::asin (std::clamp (y, -1.0f, 1.0f));
        const float lon = std::atan2 (x, z);
        pFreq[s] = latToFreq (lat);
        pCosLon[s] = std::cos (lon);
        pSinLon[s] = std::sin (lon);

        const float t = (lat / halfPi + 1.0f) / 2.0f;
        specPos[s] = std::clamp (t * numSpectrumBands - 0.5f, 0.0f, (float) numSpectrumBands - 1.0f);
        lonPos[s] = ((lon + pi) / twoPi) * lonCells;
    }
}

void SphereField::buildStyles()
{
    for (int f = 0; f < numFrequencyColours; ++f)
    {
        const auto base = colourForFrequency ((float) f / (numFrequencyColours - 1));
        const auto pale = mixRGB (base, ballPaleColour, ballPale);
        particleStyles.push_back (makeStyle (base, 0.0f));
        ballStyles.push_back (makeStyle (pale, 0.0f));

        for (const auto target : { boostColour, cutColour })
            for (int i = 1; i <= tintSteps; ++i)
            {
                particleStyles.push_back (makeStyle (mixRGB (base, target, (float) i / tintSteps), 0.0f));
                ballStyles.push_back (makeStyle (mixRGB (pale, target, (float) i / tintSteps), 0.0f));
            }
    }

    midStyle = makeStyle ({ 255, 252, 244 }, 1.0f);
    // Cool and pale, so the ghost never reads as the track's own spectrum, or as boost or cut.
    ghostStyle = makeStyle ({ 160, 182, 255 }, 0.0f);
    maskStyle = makeStyle ({ 236, 242, 255 }, 0.0f);
    dryStyle = makeStyle ({ 232, 230, 222 }, 0.0f);
    raisedStyle = makeStyle (boostColour, 0.0f);
    loweredStyle = makeStyle (cutColour, 0.0f);

    auto rampColour = [] (const std::array<RGB, 3>& ramp, float t)
    {
        return t < 0.5f ? mixRGB (ramp[0], ramp[1], t * 2.0f) : mixRGB (ramp[1], ramp[2], t * 2.0f - 1.0f);
    };

    for (int i = 0; i < numRingColours; ++i)
    {
        const float t = (float) i / (numRingColours - 1);
        boostRingStyles.push_back (makeStyle (rampColour (boostRingRamp, t), 1.0f));
        cutRingStyles.push_back (makeStyle (rampColour (cutRingRamp, t), 1.0f));
    }
}

// The curve opens up the everyday range, so 3 dB and 9 dB look different as
// well as 12 dB and 30 dB.
const SpriteStyle& SphereField::ringStyle (float db) const
{
    const auto index = (size_t) std::lround (std::pow (std::min (1.0f, std::abs (db) / maxGainDb), 0.6f) * (numRingColours - 1));
    return db > 0 ? boostRingStyles[index] : cutRingStyles[index];
}

float SphereField::holdSpectrum (const StereoSpectrum::Result& spectrum, float dt, HeldSpectrum& held) const
{
    const float attack = 1.0f - std::exp (-dt / held.attack);
    const float release = 1.0f - std::exp (-dt / held.release);
    float peak = 0;
    auto& heldLL = held.heldLL;
    auto& heldRR = held.heldRR;
    auto& heldLR = held.heldLR;

    for (size_t b = 0; b < (size_t) numSpectrumBands; ++b)
    {
        // One coefficient for ll, rr and lr together, so lr can't outgrow them.
        const float k = spectrum.ll[b] + spectrum.rr[b] > heldLL[b] + heldRR[b] ? attack : release;
        heldLL[b] += (spectrum.ll[b] - heldLL[b]) * k;
        heldRR[b] += (spectrum.rr[b] - heldRR[b]) * k;
        heldLR[b] += (spectrum.lr[b] - heldLR[b]) * k;
        peak = std::max ({ peak, heldLL[b], heldRR[b] });
    }

    static const auto taps = []
    {
        std::array<float, 2 * blurRadius + 1> t {};
        float total = 0;
        for (int j = -blurRadius; j <= blurRadius; ++j)
            total += t[(size_t) (j + blurRadius)] = std::exp (-0.5f * (float) (j * j) / (blurSigma * blurSigma));
        for (auto& v : t)
            v /= total;
        return t;
    }();

    auto blur = [] (const auto& src, auto& dst)
    {
        for (int b = 0; b < numSpectrumBands; ++b)
        {
            float sum = 0;
            for (int j = -blurRadius; j <= blurRadius; ++j)
                sum += taps[(size_t) (j + blurRadius)] * src[(size_t) std::clamp (b + j, 0, numSpectrumBands - 1)];
            dst[(size_t) b] = sum;
        }
    };

    blur (heldLL, held.smoothLL);
    blur (heldRR, held.smoothRR);
    blur (heldLR, held.smoothLR);
    return peak;
}

void SphereField::updateSpectrum (const StereoSpectrum::Result& spectrum, float dt)
{
    const float peak = holdSpectrum (spectrum, dt, output);
    const auto& smoothLL = output.smoothLL;
    const auto& smoothRR = output.smoothRR;

    const float target = powerToLevel (peak) > 0.02f ? 1.0f : 0.0f;
    audioMix += (target - audioMix) * (1.0f - std::pow (0.94f, dt * 60.0f));

    // The backdrop's glow: the loudest band in each third of the spectrum, on
    // the same fixed scale as the dots, but slow enough to read as weather.
    for (size_t zone = 0; zone < hazeLevels.size(); ++zone)
    {
        float loudest = 0;

        for (int b = (int) zone * numSpectrumBands / 3; b < ((int) zone + 1) * numSpectrumBands / 3; ++b)
            loudest = std::max (loudest, (smoothLL[(size_t) b] + smoothRR[(size_t) b]) / 2.0f);

        const float level = std::clamp ((powerToLevel (loudest) - loudFloor) / loudWidth, 0.0f, 1.0f);
        const float time = level > hazeLevels[zone] ? hazeAttack : hazeRelease;
        hazeLevels[zone] += (level - hazeLevels[zone]) * (1.0f - std::exp (-dt / time));
    }
}

void SphereField::updateLevelTable (HeldSpectrum& held) const
{
    std::array<float, lonCells> power;

    for (size_t b = 0; b < (size_t) numSpectrumBands; ++b)
    {
        float loudest = 0;

        for (size_t c = 0; c < (size_t) lonCells; ++c)
        {
            power[c] = held.tilt[b] * std::max (0.0f, cellLL[c] * held.smoothLL[b] + cellRR[c] * held.smoothRR[b] + cellLR[c] * held.smoothLR[b]);
            held.levels[b * lonCells + c] = powerToLevel (power[c]);
            loudest = std::max (loudest, power[c]);
        }

        if (held.shaped)
        {
            const float height = std::clamp ((powerToLevel (loudest) - ballFloor) / ballWidth, 0.0f, 1.0f);

            for (size_t c = 0; c < (size_t) lonCells; ++c)
            {
                const float around = loudest > 0 ? std::sqrt (power[c] / loudest) : 1.0f;
                held.shape[b * lonCells + c] = height * (ballBack + (1.0f - ballBack) * around);
            }
        }
    }
}

// Particle's level in a band, interpolated around in longitude. Longitude -pi
// and +pi are both the back (Side), so the grid wraps.
float SphereField::levelInBand (const HeldSpectrum& held, int particle, int band, bool shape) const
{
    const auto& levelTable = shape ? held.shape : held.levels;
    const auto row = (size_t) std::clamp (band, 0, numSpectrumBands - 1) * lonCells;
    const float x = lonPos[(size_t) particle];
    const int whole = (int) x;
    const auto c0 = (size_t) (whole % lonCells);
    const auto c1 = (c0 + 1) % lonCells;
    return levelTable[row + c0] + (levelTable[row + c1] - levelTable[row + c0]) * (x - (float) whole);
}

float SphereField::audioLevelAt (const HeldSpectrum& held, int particle, bool shape) const
{
    const float sp = specPos[(size_t) particle];
    const int b = (int) sp;
    const float t = sp - (float) b;
    const float p0 = levelInBand (held, particle, b - 1, shape), p1 = levelInBand (held, particle, b, shape);
    const float p2 = levelInBand (held, particle, b + 1, shape), p3 = levelInBand (held, particle, b + 2, shape);
    const float v = p1 + 0.5f * t * (p2 - p0 + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + t * (3.0f * (p1 - p2) + p3 - p0)));
    return std::clamp (v, 0.0f, 1.0f);
}

const float* SphereField::bellTable (const Band& b, float& reach2)
{
    const auto slot = (size_t) b.id;
    float* row = bellTables.data() + slot * (bellTableSize + 2);
    const float gain = b.displayGain();

    if (gain != bellTableGain[slot] || b.q != bellTableQ[slot])
    {
        bellTableGain[slot] = gain;
        bellTableQ[slot] = b.q;
        // A bell only falls away from its centre, so the row stops at the
        // first flat entry: past it nothing is looked up.
        int last = -1;

        for (int j = 0; j <= bellTableSize; ++j)
        {
            const float chord = 2.0f * (float) j / (float) bellTableSize;
            const float angle = 2.0f * std::asin (std::min (1.0f, chord / 2.0f));
            row[j] = gainDisplacement (peakDbAtAngle (gain, b.q, angle));
            if (std::abs (row[j]) <= bellFlat)
                break;
            last = j;
        }

        row[bellTableSize + 1] = row[bellTableSize];
        const float reach = 2.0f * (float) (last + 1) / (float) bellTableSize;
        bellReach2[slot] = last == bellTableSize ? 5.0f : reach * reach;
    }

    reach2 = bellReach2[slot];
    return row;
}

float SphereField::bellAt (const Band& b, float dot) const
{
    const auto slot = (size_t) b.id;
    if (b.displayGain() != bellTableGain[slot] || b.q != bellTableQ[slot])
        return bellDisplacement (bellCurve (b), dot);

    const float c2 = std::max (0.0f, 2.0f * (1.0f - dot));
    if (c2 >= bellReach2[slot])
        return 0.0f;

    const float* row = bellTables.data() + slot * (bellTableSize + 2);
    const float pos = std::sqrt (c2) * ((float) bellTableSize / 2.0f);
    const int j = (int) pos;
    return row[j] + (row[j + 1] - row[j]) * (pos - (float) j);
}

void SphereField::update (const BandSet& bands, const Camera& camera, const StereoSpectrum::Result& spectrum,
                          const StereoSpectrum::Result& input, const StereoSpectrum::Result* sidechainSpectrum,
                          double timeSeconds, float dt, SpriteList& out)
{
    // The ring phases only need the time within a long cycle; keeping it small
    // keeps float precision for a session that runs for days.
    const float time = (float) std::fmod (timeSeconds, 3600.0);

    updateSpectrum (spectrum, dt);
    holdSpectrum (spectrum, dt, wet);
    holdSpectrum (input, dt, dry);
    const bool reactive = audioMix > 0.001f;
    if (reactive)
    {
        updateLevelTable (output);
        updateLevelTable (wet);
        updateLevelTable (dry);
    }

    // The sidechain's ghost: with none connected it lets go as silence would.
    static const StereoSpectrum::Result silence {};
    const float sidechainPeak = holdSpectrum (sidechainSpectrum != nullptr ? *sidechainSpectrum : silence, dt, sidechain);
    const float sidechainTarget = sidechainSpectrum != nullptr && powerToLevel (sidechainPeak) > 0.02f ? 1.0f : 0.0f;
    sidechainMix += (sidechainTarget - sidechainMix) * (1.0f - std::pow (0.94f, dt * 60.0f));
    const bool ghosting = sidechainMix > 0.001f;
    if (ghosting)
        updateLevelTable (sidechain);

    const int steps = (int) std::ceil (dt / springStep);
    const float stepDt = dt / (float) steps;
    const float kSpring = springOmega * springOmega;
    const float cSpring = 2.0f * springDamping * springOmega;

    // Bands, prepared once per frame. Muted bands drop out.
    std::array<float, maxBands> bX, bY, bZ, bReach2, cFc, cTwoN, cCos, cSin;
    std::array<float, maxBands> sFc, sA, sK, sCos, sSin, cBias, sBias;
    std::array<float, maxBands> rSin, rCos, rReach2;
    std::array<const float*, maxBands> bTable, rTable;
    std::array<bool, maxBands> cLow, sLow;
    int nb = 0, nc = 0, ns = 0, nr = 0;

    for (const auto& b : bands)
    {
        if (b.muted)
            continue;

        if (b.isCut())
        {
            const auto i = (size_t) nc++;
            cLow[i] = b.type == FilterType::lowCut;
            cFc[i] = latToFreq (b.lat);
            cTwoN[i] = 2.0f * (float) b.slope / 6.0f;
            cCos[i] = b.stereo ? 0.0f : std::cos (b.lon);
            cSin[i] = b.stereo ? 0.0f : std::sin (b.lon);
            cBias[i] = b.stereo ? 2.0f : 1.0f; // makes the overlap below 1 everywhere
            continue;
        }

        if (b.isShelf())
        {
            const auto i = (size_t) ns++;
            sLow[i] = b.type == FilterType::lowShelf;
            sFc[i] = latToFreq (b.lat);
            sA[i] = shelfA (b.displayGain());
            sK[i] = shelfK (sA[i], b.q);
            sCos[i] = b.stereo ? 0.0f : std::cos (b.lon);
            sSin[i] = b.stereo ? 0.0f : std::sin (b.lon);
            sBias[i] = b.stereo ? 2.0f : 1.0f;
            continue;
        }

        if (b.stereo)
        {
            const auto i = (size_t) nr++;
            rSin[i] = std::sin (b.lat);
            rCos[i] = std::cos (b.lat);
            rTable[i] = bellTable (b, rReach2[i]);
            continue;
        }

        const auto i = (size_t) nb++;
        const auto d = bandDirection (b);
        bX[i] = d.x;
        bY[i] = d.y;
        bZ[i] = d.z;
        bTable[i] = bellTable (b, bReach2[i]);
    }

    // A bell's bump at squared chord distance c2 from its centre.
    constexpr float tableScale = (float) bellTableSize / 2.0f;
    auto lookUpBell = [] (const float* table, float c2)
    {
        const float pos = std::sqrt (std::max (0.0f, c2)) * tableScale;
        const int j = (int) pos;
        return table[j] + (table[j + 1] - table[j]) * (pos - (float) j);
    };

    const float cx = camera.centreX(), cy = camera.centreY(), rPx = camera.radiusPx();
    const float cosYaw = camera.cosYaw, sinYaw = camera.sinYaw, cosPitch = camera.cosPitch, sinPitch = camera.sinPitch;
    const float sizeBase = particleSize * rPx * 0.05f;

    struct Projected { float x, y, z, persp, sx, sy; };
    auto project = [&] (float dx, float dy, float dz, float r)
    {
        const float mx = dx * r, my = dy * r, mz = dz * r;
        const float x1 = mx * cosYaw + mz * sinYaw;
        const float z1 = -mx * sinYaw + mz * cosYaw;
        const float vy = my * cosPitch - z1 * sinPitch;
        const float z = my * sinPitch + z1 * cosPitch;
        const float persp = cameraDistance / (cameraDistance - z);
        return Projected { x1, vy, z, persp, cx + x1 * rPx * persp, cy - vy * rPx * persp };
    };


    auto towardsViewer = [&] (size_t s) { return pY[s] * sinPitch + (pZ[s] * cosYaw - pX[s] * sinYaw) * cosPitch; };

    int backCount = 0, frontStart = firstExtraPoint, drawCount = firstExtraPoint;

    for (int i = 0; i < firstExtraPoint; ++i)
        drawOrder[(size_t) (towardsViewer ((size_t) i) < 0 ? backCount++ : --frontStart)] = i;

    // Only the front half gets extras: that's the surface you see, at half the cost.
    const float wantedExtras = surfacePoints * (std::pow (rPx / extraStartRadiusPx, 1.6f) - 1.0f);

    for (int i = firstExtraPoint; i < numParticles; ++i)
    {
        if ((float) (i - firstExtraPoint) < wantedExtras && towardsViewer ((size_t) i) > 0)
            drawOrder[(size_t) drawCount++] = i;
        else
            springOffset[(size_t) i] = springUnset;
    }

    for (int k = 0; k < drawCount; ++k)
    {
        const int i = drawOrder[(size_t) k];
        const auto n = (size_t) i;
        const float dx = pX[n], dy = pY[n], dz = pZ[n];

        // EQ displacement. Bells: their response, looked up by squared chord distance.
        float disp = 0;

        for (size_t k = 0; k < (size_t) nb; ++k)
        {
            const float c2 = 2.0f * (1.0f - (dx * bX[k] + dy * bY[k] + dz * bZ[k]));
            if (c2 < bReach2[k])
                disp += lookUpBell (bTable[k], c2);
        }

        // Stereo peaks: the same bump, measured in latitude only.
        if (nr > 0)
        {
            const float cosLat = std::sqrt (std::max (0.0f, 1.0f - dy * dy));

            for (size_t k = 0; k < (size_t) nr; ++k)
            {
                const float c2 = 2.0f * (1.0f - (cosLat * rCos[k] + dy * rSin[k]));
                if (c2 < rReach2[k])
                    disp += lookUpBell (rTable[k], c2);
            }
        }

        // Cuts: Butterworth response at this frequency, weighted by stereo overlap.
        for (size_t k = 0; k < (size_t) nc; ++k)
        {
            const float ratio = cLow[k] ? cFc[k] / pFreq[n] : pFreq[n] / cFc[k];
            const float pw = std::pow (ratio, cTwoN[k]);
            if (pw < 1.0e-4f)
                continue;

            const float db = -10.0f * std::log10 (1.0f + pw);
            const float t = std::min (1.0f, -db / maxGainDb);
            const float overlap = (cBias[k] + pCosLon[n] * cCos[k] + pSinLon[n] * cSin[k]) / 2.0f;
            disp -= std::pow (t, 0.7f) * maxCutDisplacement * overlap;
        }

        // Shelves: their response at this frequency, weighted by stereo overlap.
        for (size_t k = 0; k < (size_t) ns; ++k)
        {
            const float ratio = pFreq[n] / sFc[k];
            const float overlap = (sBias[k] + pCosLon[n] * sCos[k] + pSinLon[n] * sSin[k]) / 2.0f;
            disp += gainDisplacement (shelfDbAt (sLow[k], sA[k], sK[k], ratio * ratio)) * overlap;
        }

        if (disp > maxBoostDisplacement || disp < -maxCutDisplacement)
            disp = limitDisplacement (disp);

        const float heardLevel = reactive ? audioLevelAt (output, i) : 0.0f;
        const float loud = std::clamp ((heardLevel - loudFloor) / loudWidth, 0.0f, 1.0f);

        // The wave ball: the output's level here, and the input's, as radii.
        // What the EQ did is the difference between them, so a band only
        // shows where it is changing real signal.
        float wetLevel = 0, dryLevel = 0, wetShape = 0, dryShape = 0, tint = 0;

        if (reactive)
        {
            wetLevel = audioLevelAt (wet, i);
            dryLevel = audioLevelAt (dry, i);
            wetShape = audioLevelAt (wet, i, true);
            dryShape = audioLevelAt (dry, i, true);
            const float db = (wetLevel - dryLevel) * levelRangeDb;
            const float incoming = std::clamp ((std::max (wetLevel, dryLevel) - tintFloor) / tintWidth, 0.0f, 1.0f);
            tint = audioMix * incoming * incoming * (3.0f - 2.0f * incoming) * std::pow (std::min (1.0f, std::abs (db) / tintFullDb), 0.6f);
        }

        const bool raised = wetLevel >= dryLevel;

        // An extra comes in at the rim, already in place.
        if (springOffset[n] == springUnset)
        {
            springOffset[n] = disp;
            springVelocity[n] = 0;
        }

        float offset = springOffset[n], velocity = springVelocity[n];

        if (offset != disp || velocity != 0)
        {
            for (int s = 0; s < steps; ++s)
            {
                velocity += (kSpring * (disp - offset) - cSpring * velocity) * stepDt;
                offset += velocity * stepDt;
            }

            // Settle exactly once the motion is invisible.
            if (std::abs (offset - disp) < 1.0e-5f && std::abs (velocity) < 1.0e-4f)
            {
                offset = disp;
                velocity = 0;
            }

            springOffset[n] = offset;
            springVelocity[n] = velocity;
        }

        // With no audio the surface is the EQ's shape; as audio comes in it
        // becomes the ball.
        const float shaped = surfaceRadius (pShell[n] + offset);
        const float surface = reactive ? shaped + (ballRadius (wetShape) * pShell[n] - shaped) * audioMix : shaped;

        // The floor stops a spring overshoot flipping a point through the centre.
        const float r = std::max (0.05f, surface);
        const auto view = project (dx, dy, dz, r);
        const float x1 = view.x, vy = view.y, z = view.z, persp = view.persp, sx = view.sx, sy = view.sy;

        // The far side fades and shrinks so the front reads clearly through it.
        const float front = std::clamp ((z + 0.7f) / 1.4f, 0.0f, 1.0f);
        const float depth = front * front * (3.0f - 2.0f * front);
        const float facing = 0.1f + 0.9f * depth;
        const float lit = lightFloor + lightAmount * std::max (0.0f, (x1 * lightX + vy * lightY + z * lightZ) / r);
        const float twinkle = 0.88f + 0.12f * std::sin (pTwinkle[n] + time * pTwinkleRate[n]);
        const float audioGain = 1.0f + audioMix * (quietAlpha + (loudAlpha - quietAlpha) * loud - 1.0f);
        const float audioSize = 1.0f + audioMix * (quietSize + (loudSize - quietSize) * loud - 1.0f);
        const float size = sizeBase * pSize[n] * persp * audioSize * (0.75f + 0.25f * depth);
        const int step = (int) std::lround (tint * tintSteps);
        const int style = pColour[n] * numTints + (step == 0 ? 0 : (raised ? step : step + tintSteps));

        float extraFade = 1;

        if (i >= firstExtraPoint)
            extraFade = std::min (1.0f, (wantedExtras - (float) (i - firstExtraPoint)) / extraFadeCount)
                      * std::min (1.0f, towardsViewer (n) / extraEdgeFade);

        // A heavily cut dot has lost its audio but still needs to show its colour.
        out.add ((audioMix > 0.5f ? ballStyles : particleStyles)[(size_t) style], sx, sy, size,
                 extraFade * particleAlpha * facing * lit * twinkle * std::max (audioGain, 0.35f + 0.6f * tint));

        if (pMid[n] > 0)
            out.add (midStyle, sx, sy, size * 1.1f, facing * pMid[n] * 0.5f);

        // What the EQ did here: a faint skin where the dry sound was, and the
        // gap to the surface filled in orange (a boost added it) or red (a cut
        // took it away).
        if (reactive && i < surfacePoints)
        {
            const float dryRadius = r + (ballRadius (dryShape) - ballRadius (wetShape)) * audioMix;
            const float gap = r - dryRadius;

            if (std::abs (gap) > ballChangeShown && tint > 0.05f)
            {
                // Fill pointing at the viewer would only pile up as a starburst,
                // so it fades there: the gap reads in profile, round the edge.
                const float toViewer = towardsViewer (n);
                const float alphaBase = particleAlpha * twinkle * facing * lit * tint * (1.0f - 0.85f * toViewer * toViewer);
                const int dots = (int) std::ceil (std::abs (gap) / ballFillSpacing);

                for (int d = 1; d < dots; ++d)
                {
                    const auto fv = project (dx, dy, dz, dryRadius + gap * (float) d / (float) dots);
                    out.add (raised ? raisedStyle : loweredStyle, fv.sx, fv.sy, sizeBase * pSize[n] * fv.persp * 0.5f * (0.75f + 0.25f * depth),
                             alphaBase * (raised ? 0.5f : 0.3f));
                }

                const auto sv = project (dx, dy, dz, dryRadius);
                out.add (dryStyle, sv.sx, sv.sy, sizeBase * pSize[n] * sv.persp * 0.55f * (0.75f + 0.25f * depth), alphaBase * 0.4f);
            }
        }

        // The sidechain's ghost shell, over the surface lattice only: faint on
        // its own, bright where this track is loud at the same frequency and
        // stereo position, which is where the two mask each other.
        if (ghosting && i < surfacePoints)
        {
            const float sidechainLoud = std::clamp ((audioLevelAt (sidechain, i) - loudFloor) / loudWidth, 0.0f, 1.0f);

            if (sidechainLoud > 0)
            {
                const float clash = std::min (sidechainLoud, loud);
                const auto gv = project (dx, dy, dz, r + ghostLift + ghostTravel * sidechainLoud);
                const float gFront = std::clamp ((gv.z + 0.7f) / 1.4f, 0.0f, 1.0f);
                const float gDepth = gFront * gFront * (3.0f - 2.0f * gFront);
                out.add (clash > maskShown ? maskStyle : ghostStyle, gv.sx, gv.sy,
                         sizeBase * pSize[n] * gv.persp * (0.6f + 0.7f * clash) * (0.75f + 0.25f * gDepth),
                         sidechainMix * twinkle * (ghostAlpha * sidechainLoud + maskAlpha * clash) * (0.1f + 0.9f * gDepth));
            }
        }

    }

    const auto dirs = directionsOf (bands);
    auto reach = bands; // one copy a frame for every band's range marker
    for (const auto& b : bands)
    {
        addVortex (b, bands, dirs, camera, time, dt, out);
        addRangeMarker (b, reach, dirs, camera, time, out);
    }
}

} // namespace threedq
