/*
  ==============================================================================

    OneBellTeacher.h
    Created: 15 Feb 2026 3:29:55pm
    Author:  Александр

  ==============================================================================
*/
#pragma once
#include <JuceHeader.h>

struct OneBellParams
{
    float freqHz = 900.0f;
    float Q = 0.8f;
    float gainDb = 0.0f;
};

class OneBellTeacher
{
public:
    void prepare(double sampleRateToUse, int fftOrderToUse = 12, int hopSizeToUse = 2048)
    {
        sampleRate = sampleRateToUse;
        fftOrder = fftOrderToUse;
        fftSize = 1 << fftOrder;
        hopSize = hopSizeToUse;

        jassert(sampleRate > 0.0);
        jassert(hopSize > 0 && hopSize <= fftSize);

        fft = std::make_unique<juce::dsp::FFT>(fftOrder);
        window = std::make_unique<juce::dsp::WindowingFunction<float>>(
            (size_t)fftSize,
            juce::dsp::WindowingFunction<float>::hann,
            false);

        fifo.assign((size_t)fftSize, 0.0f);
        fftBuffer.assign((size_t)(2 * fftSize), 0.0f);

        const int numBins = fftSize / 2 + 1;
        sumDbPerBin.assign((size_t)numBins, 0.0);

        reset();
    }

    void reset()
    {
        std::fill(fifo.begin(), fifo.end(), 0.0f);
        std::fill(fftBuffer.begin(), fftBuffer.end(), 0.0f);
        std::fill(sumDbPerBin.begin(), sumDbPerBin.end(), 0.0);
        fifoIndex = 0;
        numFrames = 0;
    }

    void pushSamples(const float* samples, int numSamples)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            fifo[(size_t)fifoIndex] = samples[i];
            ++fifoIndex;

            if (fifoIndex >= fftSize)
            {
                processFrame();

                // hop shift (offline analysis)
                const int shift = hopSize;
                const int remain = fftSize - shift;

                if (remain > 0)
                    std::memmove(fifo.data(), fifo.data() + shift, (size_t)remain * sizeof(float));
                std::memset(fifo.data() + remain, 0, (size_t)shift * sizeof(float));

                fifoIndex = remain;
            }
        }
    }

    OneBellParams computeTeacherParams() const
    {
        OneBellParams out;
        out.Q = 0.8f;

        if (numFrames <= 0)
            return out;

        const int numBins = fftSize / 2 + 1;

        const float L = meanBandDb(40.0f, 160.0f, numBins);
        const float M = meanBandDb(160.0f, 2500.0f, numBins);
        const float H = meanBandDb(2500.0f, 14000.0f, numBins);

        const float sL = L - 0.5f * (M + H);
        const float sM = M - 0.5f * (L + H);
        const float sH = H - 0.5f * (L + M);

        float score = sL;
        out.freqHz = 110.0f;

        if (std::abs(sM) > std::abs(score)) { score = sM; out.freqHz = 900.0f; }
        if (std::abs(sH) > std::abs(score)) { score = sH; out.freqHz = 6000.0f; }

        constexpr float deadZoneDb = 1.0f;
        constexpr float slope = 0.6f;
        constexpr float maxGainDb = 2.0f;

        float gainDb = 0.0f;
        if (std::abs(score) >= deadZoneDb)
            gainDb = juce::jlimit(-maxGainDb, +maxGainDb, -slope * score);

        out.gainDb = gainDb;
        return out;
    }

private:
    void processFrame()
    {
        std::fill(fftBuffer.begin(), fftBuffer.end(), 0.0f);
        std::memcpy(fftBuffer.data(), fifo.data(), (size_t)fftSize * sizeof(float));

        window->multiplyWithWindowingTable(fftBuffer.data(), (size_t)fftSize);
        fft->performRealOnlyForwardTransform(fftBuffer.data());

        const int numBins = fftSize / 2 + 1;

        auto powerToDb = [](double p) -> double
            {
                constexpr double eps = 1e-20;
                return 10.0 * std::log10(p + eps);
            };

        // bin 0
        {
            const double re = fftBuffer[0];
            sumDbPerBin[0] += powerToDb(re * re);
        }

        // bin N/2 (Nyquist)
        {
            const double re = fftBuffer[1];
            sumDbPerBin[(size_t)(numBins - 1)] += powerToDb(re * re);
        }

        // bins 1..N/2-1
        for (int k = 1; k < numBins - 1; ++k)
        {
            const double re = fftBuffer[(size_t)(2 * k)];
            const double im = fftBuffer[(size_t)(2 * k + 1)];
            sumDbPerBin[(size_t)k] += powerToDb(re * re + im * im);
        }

        ++numFrames;
    }

    float meanBandDb(float fLo, float fHi, int numBins) const
    {
        const float nyq = 0.5f * (float)sampleRate;
        fLo = juce::jlimit(0.0f, nyq, fLo);
        fHi = juce::jlimit(0.0f, nyq, fHi);

        if (fHi <= fLo || numFrames <= 0)
            return 0.0f;

        auto hzToBin = [this](float hz) -> int
            {
                const float binF = (float)sampleRate / (float)fftSize;
                return (int)std::round(hz / binF);
            };

        int b0 = juce::jlimit(0, numBins - 1, hzToBin(fLo));
        int b1 = juce::jlimit(0, numBins - 1, hzToBin(fHi));
        if (b1 < b0) std::swap(b0, b1);

        double sum = 0.0;
        int count = 0;

        for (int b = b0; b <= b1; ++b)
        {
            sum += (sumDbPerBin[(size_t)b] / (double)numFrames);
            ++count;
        }

        return count > 0 ? (float)(sum / (double)count) : 0.0f;
    }

private:
    double sampleRate = 48000.0;
    int fftOrder = 12;
    int fftSize = 4096;
    int hopSize = 2048;

    std::unique_ptr<juce::dsp::FFT> fft;
    std::unique_ptr<juce::dsp::WindowingFunction<float>> window;

    std::vector<float>  fifo;
    std::vector<float>  fftBuffer;
    std::vector<double> sumDbPerBin;

    int fifoIndex = 0;
    int numFrames = 0;
};