/*
  ==============================================================================

    StereoSpectrum: the stereo analysis that drives the sphere's audio response.

    For each of numBands log-spaced bands (20 Hz .. 20 kHz, a 24th of an
    octave each) it reports
        ll = |L|²,  rr = |R|²,  lr = Re(L · conj(R))
    integrated over the band, treating the FFT bins as samples of a continuous
    density joined by straight lines. The GUI turns these into the energy
    along any stereo axis. It is calibrated to dBFS: a full-scale sine's power,
    summed over the bands its window spreads it across, is 1 (0 dB), and noise
    reads its true power in each band.

    One FFT can't be fine in frequency and quick in time at once, so there are
    three: each band reads the shortest one whose bins are fine enough for it
    (4096 points for the highs, 8192 for the mids, 16384 for the lows), so
    the bass is resolved and the highs still follow every transient.

  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "eq_params.h"

namespace threedq
{

class StereoSpectrum
{
public:
    static constexpr int numResolutions = 3;
    static constexpr std::array<int, numResolutions> fftOrders { 12, 13, 14 };
    static constexpr int fftSize = 1 << 14; // samples analysed: the longest FFT's
    static constexpr int numBands = 240;    // a 24th of an octave each
    static constexpr double binsPerBand = 2.5; // a band reads the shortest FFT with at least this many bins across it

    struct Result
    {
        std::array<float, numBands> ll {}, rr {}, lr {};
    };

    // left / right: the most recent fftSize samples.
    Result analyse (const float* left, const float* right, double sampleRate)
    {
        Result result;

        for (int r = 0; r < numResolutions; ++r)
        {
            auto& res = resolutions[(size_t) r];
            const int size = 1 << fftOrders[(size_t) r];
            const double binHz = sampleRate / size;
            bool needed = false;

            for (int b = 0; b < numBands && ! needed; ++b)
                needed = resolutionFor (b, sampleRate) == r;

            if (! needed)
                continue;

            // The most recent `size` samples.
            res.transform (left + (fftSize - size), res.bufferL);
            res.transform (right + (fftSize - size), res.bufferR);
            const int numBins = size / 2;
            // One-sided, a sine of amplitude a sums to a^2 / 4 * size * (sum of w^2): this makes it a^2.
            const double scale = 4.0 / ((double) size * res.windowPower);

            for (int k = 0; k < numBins; ++k)
            {
                const double lRe = res.bufferL[(size_t) (2 * k)], lIm = res.bufferL[(size_t) (2 * k + 1)];
                const double rRe = res.bufferR[(size_t) (2 * k)], rIm = res.bufferR[(size_t) (2 * k + 1)];
                res.binLL[(size_t) k] = lRe * lRe + lIm * lIm;
                res.binRR[(size_t) k] = rRe * rRe + rIm * rIm;
                res.binLR[(size_t) k] = lRe * rRe + lIm * rIm;
            }

            for (int b = 0; b < numBands; ++b)
            {
                if (resolutionFor (b, sampleRate) != r)
                    continue;

                const double lo = std::min (bandEdge (b) / binHz, (double) (numBins - 1));
                const double hi = std::min (bandEdge (b + 1) / binHz, (double) (numBins - 1));
                result.ll[(size_t) b] = (float) (integrate (res.binLL, lo, hi) * scale);
                result.rr[(size_t) b] = (float) (integrate (res.binRR, lo, hi) * scale);
                result.lr[(size_t) b] = (float) (integrate (res.binLR, lo, hi) * scale);
            }
        }

        return result;
    }

    // Which FFT band b reads: the shortest one fine enough for it.
    static int resolutionFor (int band, double sampleRate)
    {
        const double width = bandEdge (band + 1) - bandEdge (band);

        for (int r = 0; r < numResolutions - 1; ++r)
            if (width >= binsPerBand * sampleRate / (1 << fftOrders[(size_t) r]))
                return r;

        return numResolutions - 1;
    }

    static double bandEdge (int i)
    {
        return minFreq * std::pow ((double) maxFreq / minFreq, (double) i / numBands);
    }

private:
    // Integral of per-bin values over [a, b] (in bins), joining the bins with
    // straight lines.
    static double integrate (const std::vector<double>& bins, double a, double b)
    {
        const int n = (int) bins.size();
        auto at = [&] (double x)
        {
            const int k = std::min ((int) std::floor (x), n - 2);
            const double f = x - k;
            return bins[(size_t) k] * (1.0 - f) + bins[(size_t) k + 1] * f;
        };

        double sum = 0;
        for (double x0 = a; x0 < b;)
        {
            const double x1 = std::min (b, std::floor (x0) + 1.0);
            sum += (x1 - x0) * 0.5 * (at (x0) + at (x1));
            x0 = x1;
        }
        return sum;
    }

    struct Resolution
    {
        explicit Resolution (int order)
            : size (1 << order), fft (order), window ((size_t) size, juce::dsp::WindowingFunction<float>::blackman, false),
              bufferL ((size_t) (2 * size)), bufferR ((size_t) (2 * size)),
              binLL ((size_t) (size / 2)), binRR ((size_t) (size / 2)), binLR ((size_t) (size / 2))
        {
            std::vector<float> ones ((size_t) size, 1.0f);
            window.multiplyWithWindowingTable (ones.data(), (size_t) size);
            for (const float w : ones)
                windowPower += (double) w * w;
        }

        void transform (const float* input, std::vector<float>& buffer)
        {
            std::fill (buffer.begin(), buffer.end(), 0.0f);
            std::copy (input, input + size, buffer.begin());
            window.multiplyWithWindowingTable (buffer.data(), (size_t) size);
            fft.performRealOnlyForwardTransform (buffer.data(), true);
        }

        int size;
        juce::dsp::FFT fft;
        juce::dsp::WindowingFunction<float> window;
        std::vector<float> bufferL, bufferR;
        std::vector<double> binLL, binRR, binLR;
        double windowPower = 0; // the sum of the window's squares
    };

    std::array<Resolution, numResolutions> resolutions { Resolution (fftOrders[0]), Resolution (fftOrders[1]), Resolution (fftOrders[2]) };
};

} // namespace threedq
