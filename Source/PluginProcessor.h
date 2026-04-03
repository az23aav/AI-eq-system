/*
  ==============================================================================

    PluginProcessor.h
    Created: 15 Feb 2026 3:30:18pm
    Author:  Александр

  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "OneBellTeacher.h"

#include <array>
#include <atomic>

template<typename T>
struct Fifo
{
    void prepare(int numChannels, int numSamples)
    {
        static_assert(std::is_same_v<T, juce::AudioBuffer<float>>,
            "prepare(numChannels, numSamples) only for juce::AudioBuffer<float>");
        for (auto& buffer : buffers)
        {
            buffer.setSize(numChannels, numSamples, false, true, true);
            buffer.clear();
        }
    }

    void prepare(size_t numElements)
    {
        static_assert(std::is_same_v<T, std::vector<float>>,
            "prepare(numElements) only for std::vector<float>");
        for (auto& buffer : buffers)
        {
            buffer.clear();
            buffer.resize(numElements, 0);
        }
    }

    bool push(const T& t)
    {
        auto write = fifo.write(1);
        if (write.blockSize1 > 0)
        {
            buffers[(size_t)write.startIndex1] = t;
            return true;
        }
        return false;
    }

    bool pull(T& t)
    {
        auto read = fifo.read(1);
        if (read.blockSize1 > 0)
        {
            t = buffers[(size_t)read.startIndex1];
            return true;
        }
        return false;
    }

    int getNumAvailableForReading() const { return fifo.getNumReady(); }

private:
    static constexpr int Capacity = 30;
    std::array<T, Capacity> buffers;
    juce::AbstractFifo fifo{ Capacity };
};

enum Channel
{
    Right,
    Left
};

template<typename BlockType>
struct SingleChannelSampleFifo
{
    SingleChannelSampleFifo(Channel ch) : channelToUse(ch) { prepared.set(false); }

    void update(const BlockType& buffer)
    {
        jassert(prepared.get());
        jassert(buffer.getNumChannels() > channelToUse);
        auto* channelPtr = buffer.getReadPointer(channelToUse);

        for (int i = 0; i < buffer.getNumSamples(); ++i)
            pushNextSampleIntoFifo(channelPtr[i]);
    }

    void prepare(int bufferSize)
    {
        prepared.set(false);
        size.set(bufferSize);

        bufferToFill.setSize(1, bufferSize, false, true, true);
        audioBufferFifo.prepare(1, bufferSize);

        fifoIndex = 0;
        prepared.set(true);
    }

    int getNumCompleteBuffersAvailable() const { return audioBufferFifo.getNumAvailableForReading(); }
    bool isPrepared() const { return prepared.get(); }
    int getSize() const { return size.get(); }

    bool getAudioBuffer(BlockType& buf) { return audioBufferFifo.pull(buf); }

private:
    Channel channelToUse;
    int fifoIndex = 0;
    Fifo<BlockType> audioBufferFifo;
    BlockType bufferToFill;
    juce::Atomic<bool> prepared = false;
    juce::Atomic<int> size = 0;

    void pushNextSampleIntoFifo(float sample)
    {
        if (fifoIndex == bufferToFill.getNumSamples())
        {
            auto ok = audioBufferFifo.push(bufferToFill);
            juce::ignoreUnused(ok);
            fifoIndex = 0;
        }

        bufferToFill.setSample(0, fifoIndex, sample);
        ++fifoIndex;
    }
};

//EQ types
enum Slope
{
    Slope_12,
    Slope_24,
    Slope_36,
    Slope_48
};

struct ChainSettings
{
    float peakFreq{ 750.0f }, peakGainInDecibels{ 0.0f }, peakQuality{ 0.8f };

    // Fixed mastering safety cuts 
    float lowCutFreq{ 20.0f };
    float highCutFreq{ 20000.0f };

    Slope lowCutSlope{ Slope::Slope_12 };
    Slope highCutSlope{ Slope::Slope_12 };

    bool lowCutBypassed{ false };
    bool peakBypassed{ false };
    bool highCutBypassed{ false };
};

ChainSettings getChainSettings(juce::AudioProcessorValueTreeState& apvts);

using Filter = juce::dsp::IIR::Filter<float>;
using CutFilter = juce::dsp::ProcessorChain<Filter, Filter, Filter, Filter>;
using MonoChain = juce::dsp::ProcessorChain<CutFilter, Filter, CutFilter>;

enum ChainPositions
{
    LowCut,
    Peak,
    HighCut
};

using Coefficients = Filter::CoefficientsPtr;
void updateCoefficients(Coefficients& old, const Coefficients& replacements);

Coefficients makePeakFilter(const ChainSettings& chainSettings, double sampleRate);

template<int Index, typename ChainType, typename CoefficientType>
void update(ChainType& chain, const CoefficientType& coefficients)
{
    updateCoefficients(chain.template get<Index>().coefficients, coefficients[Index]);
    chain.template setBypassed<Index>(false);
}

template<typename ChainType, typename CoefficientType>
void updateCutFilter(ChainType& chain,
    const CoefficientType& coefficients,
    const Slope& slope)
{
    chain.template setBypassed<0>(true);
    chain.template setBypassed<1>(true);
    chain.template setBypassed<2>(true);
    chain.template setBypassed<3>(true);

    switch (slope)
    {
    case Slope_48: { update<3>(chain, coefficients); }
    case Slope_36: { update<2>(chain, coefficients); }
    case Slope_24: { update<1>(chain, coefficients); }
    case Slope_12: { update<0>(chain, coefficients); }
    }
}

inline auto makeLowCutFilter(const ChainSettings& chainSettings, double sampleRate)
{
    return juce::dsp::FilterDesign<float>::designIIRHighpassHighOrderButterworthMethod(
        chainSettings.lowCutFreq, sampleRate, 2 * (chainSettings.lowCutSlope + 1));
}

inline auto makeHighCutFilter(const ChainSettings& chainSettings, double sampleRate)
{
    return juce::dsp::FilterDesign<float>::designIIRLowpassHighOrderButterworthMethod(
        chainSettings.highCutFreq, sampleRate, 2 * (chainSettings.highCutSlope + 1));
}

// PROCESSOR
class MasterSlightAudioProcessor : public juce::AudioProcessor
{
public:
    MasterSlightAudioProcessor();
    ~MasterSlightAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

#ifndef JucePlugin_PreferredChannelConfigurations
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
#endif

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    juce::AudioProcessorValueTreeState apvts{ *this, nullptr, "Parameters", createParameterLayout() };

    using BlockType = juce::AudioBuffer<float>;
    SingleChannelSampleFifo<BlockType> leftChannelFifo{ Channel::Left };
    SingleChannelSampleFifo<BlockType> rightChannelFifo{ Channel::Right };

    // Editor calls this
    void startCapture10s();

private:
    MonoChain leftChain, rightChain;

    void updatePeakFilter(const ChainSettings& chainSettings);
    void updateLowCutFilters(const ChainSettings& chainSettings);
    void updateHighCutFilters(const ChainSettings& chainSettings);
    void updateFilters();

    // Auto Analyze
    OneBellTeacher teacher;

    std::vector<float> capture10s;
    std::atomic<int>   captureWrite{ 0 };
    std::atomic<bool>  capturing{ false };

    void applyAutoPeak(const OneBellParams& p);
    void setParamFloatNotifyingHost(const juce::String& paramID, float value);

    struct AnalyzerWorker : public juce::Thread
    {
        explicit AnalyzerWorker(MasterSlightAudioProcessor& p)
            : juce::Thread("MasterSlight_AIAnalyzer"), proc(p) {}

        void trigger()
        {
            jobReady.store(true, std::memory_order_release);
            notify();
        }

        void run() override
        {
            while (!threadShouldExit())
            {
                if (!jobReady.load(std::memory_order_acquire))
                {
                    wait(-1);
                    continue;
                }
                jobReady.store(false, std::memory_order_release);

                // Copy capture buffer locally
                std::vector<float> local;
                local.resize(proc.capture10s.size());
                std::memcpy(local.data(), proc.capture10s.data(), local.size() * sizeof(float));

                proc.teacher.reset();
                proc.teacher.pushSamples(local.data(), (int)local.size());
                const auto p = proc.teacher.computeTeacherParams();

                // Apply on message thread (safe for APVTS/UI)
                juce::MessageManager::callAsync([this, p]()
                    {
                        proc.applyAutoPeak(p);
                    });
            }
        }

        MasterSlightAudioProcessor& proc;
        std::atomic<bool> jobReady{ false };
    };

    std::unique_ptr<AnalyzerWorker> analyzerWorker;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MasterSlightAudioProcessor)
};