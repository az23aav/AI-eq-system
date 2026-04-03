/*
  ==============================================================================

    PluginProcessor.cpp
    Created: 15 Feb 2026 3:30:27pm
    Author:  Александр

  ==============================================================================
*/

#include "PluginProcessor.h"
#include "PluginEditor.h"

MasterSlightAudioProcessor::MasterSlightAudioProcessor()
#ifndef JucePlugin_PreferredChannelConfigurations
    : AudioProcessor(BusesProperties()
#if ! JucePlugin_IsMidiEffect
#if ! JucePlugin_IsSynth
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
#endif
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)
#endif
    )
#endif
{
}

MasterSlightAudioProcessor::~MasterSlightAudioProcessor()
{
    if (analyzerWorker)
    {
        analyzerWorker->stopThread(1000);
        analyzerWorker.reset();
    }
}

const juce::String MasterSlightAudioProcessor::getName() const { return JucePlugin_Name; }

bool MasterSlightAudioProcessor::acceptsMidi() const
{
#if JucePlugin_WantsMidiInput
    return true;
#else
    return false;
#endif
}

bool MasterSlightAudioProcessor::producesMidi() const
{
#if JucePlugin_ProducesMidiOutput
    return true;
#else
    return false;
#endif
}

bool MasterSlightAudioProcessor::isMidiEffect() const
{
#if JucePlugin_IsMidiEffect
    return true;
#else
    return false;
#endif
}

double MasterSlightAudioProcessor::getTailLengthSeconds() const { return 0.0; }

int MasterSlightAudioProcessor::getNumPrograms() { return 1; }
int MasterSlightAudioProcessor::getCurrentProgram() { return 0; }
void MasterSlightAudioProcessor::setCurrentProgram(int) {}
const juce::String MasterSlightAudioProcessor::getProgramName(int) { return {}; }
void MasterSlightAudioProcessor::changeProgramName(int, const juce::String&) {}

void MasterSlightAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::dsp::ProcessSpec spec;
    spec.maximumBlockSize = (juce::uint32)samplesPerBlock;
    spec.numChannels = 1;
    spec.sampleRate = sampleRate;

    leftChain.prepare(spec);
    rightChain.prepare(spec);

    updateFilters();

    leftChannelFifo.prepare(samplesPerBlock);
    rightChannelFifo.prepare(samplesPerBlock);

    // Auto analyze prep
    teacher.prepare(sampleRate, 12, 2048); // FFT 4096
    const int tenSeconds = (int)std::llround(sampleRate * 10.0);
    capture10s.assign((size_t)tenSeconds, 0.0f);
    captureWrite.store(0);
    capturing.store(false);

    analyzerWorker = std::make_unique<AnalyzerWorker>(*this);
    analyzerWorker->startThread();
}

void MasterSlightAudioProcessor::releaseResources() {}

#ifndef JucePlugin_PreferredChannelConfigurations
bool MasterSlightAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
#if JucePlugin_IsMidiEffect
    juce::ignoreUnused(layouts);
    return true;
#else
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

#if ! JucePlugin_IsSynth
    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;
#endif

    return true;
#endif
}
#endif

void MasterSlightAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    auto totalNumInputChannels = getTotalNumInputChannels();
    auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, buffer.getNumSamples());

    // Capture 10s Mid 
    if (capturing.load(std::memory_order_acquire) && buffer.getNumChannels() >= 2)
    {
        const int n = buffer.getNumSamples();
        const float* L = buffer.getReadPointer(0);
        const float* R = buffer.getReadPointer(1);

        int w = captureWrite.load(std::memory_order_relaxed);

        for (int i = 0; i < n && w < (int)capture10s.size(); ++i)
            capture10s[(size_t)w++] = 0.5f * (L[i] + R[i]);

        captureWrite.store(w, std::memory_order_release);

        if (w >= (int)capture10s.size())
        {
            capturing.store(false, std::memory_order_release);
            if (analyzerWorker) analyzerWorker->trigger();
        }
    }

    updateFilters();

    juce::dsp::AudioBlock<float> block(buffer);

    auto leftBlock = block.getSingleChannelBlock(0);
    auto rightBlock = block.getSingleChannelBlock(1);

    juce::dsp::ProcessContextReplacing<float> leftContext(leftBlock);
    juce::dsp::ProcessContextReplacing<float> rightContext(rightBlock);

    leftChain.process(leftContext);
    rightChain.process(rightContext);

    leftChannelFifo.update(buffer);
    rightChannelFifo.update(buffer);
}


bool MasterSlightAudioProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* MasterSlightAudioProcessor::createEditor()
{
    return new MasterSlightAudioProcessorEditor(*this);
}


void MasterSlightAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::MemoryOutputStream mos(destData, true);
    apvts.state.writeToStream(mos);
}

void MasterSlightAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    auto tree = juce::ValueTree::readFromData(data, sizeInBytes);
    if (tree.isValid())
    {
        apvts.replaceState(tree);
        updateFilters();
    }
}


ChainSettings getChainSettings(juce::AudioProcessorValueTreeState& apvts)
{
    ChainSettings settings;

    // Fixed mastering cuts: always ON, fixed freq, no UI
    settings.lowCutFreq = 20.0f;
    settings.highCutFreq = 20000.0f;
    settings.lowCutSlope = Slope::Slope_12;
    settings.highCutSlope = Slope::Slope_12;
    settings.lowCutBypassed = false;
    settings.highCutBypassed = false;

    // Peak is the only "knob" (gain) + AI can write freq/Q
    settings.peakFreq = apvts.getRawParameterValue("Peak Freq")->load();
    settings.peakGainInDecibels = apvts.getRawParameterValue("Peak Gain")->load();
    settings.peakQuality = apvts.getRawParameterValue("Peak Quality")->load();
    settings.peakBypassed = apvts.getRawParameterValue("Peak Bypassed")->load() > 0.5f;

    return settings;
}

Coefficients makePeakFilter(const ChainSettings& chainSettings, double sampleRate)
{
    return juce::dsp::IIR::Coefficients<float>::makePeakFilter(
        sampleRate,
        chainSettings.peakFreq,
        chainSettings.peakQuality,
        juce::Decibels::decibelsToGain(chainSettings.peakGainInDecibels));
}

void updateCoefficients(Coefficients& old, const Coefficients& replacements)
{
    *old = *replacements;
}

void MasterSlightAudioProcessor::updatePeakFilter(const ChainSettings& chainSettings)
{
    auto peakCoefficients = makePeakFilter(chainSettings, getSampleRate());

    leftChain.setBypassed<ChainPositions::Peak>(chainSettings.peakBypassed);
    rightChain.setBypassed<ChainPositions::Peak>(chainSettings.peakBypassed);

    updateCoefficients(leftChain.get<ChainPositions::Peak>().coefficients, peakCoefficients);
    updateCoefficients(rightChain.get<ChainPositions::Peak>().coefficients, peakCoefficients);
}

void MasterSlightAudioProcessor::updateLowCutFilters(const ChainSettings& chainSettings)
{
    auto cutCoefficients = makeLowCutFilter(chainSettings, getSampleRate());
    auto& leftLowCut = leftChain.get<ChainPositions::LowCut>();
    auto& rightLowCut = rightChain.get<ChainPositions::LowCut>();

    leftChain.setBypassed<ChainPositions::LowCut>(false);
    rightChain.setBypassed<ChainPositions::LowCut>(false);

    updateCutFilter(rightLowCut, cutCoefficients, chainSettings.lowCutSlope);
    updateCutFilter(leftLowCut, cutCoefficients, chainSettings.lowCutSlope);
}

void MasterSlightAudioProcessor::updateHighCutFilters(const ChainSettings& chainSettings)
{
    auto highCutCoefficients = makeHighCutFilter(chainSettings, getSampleRate());

    auto& leftHighCut = leftChain.get<ChainPositions::HighCut>();
    auto& rightHighCut = rightChain.get<ChainPositions::HighCut>();

    leftChain.setBypassed<ChainPositions::HighCut>(false);
    rightChain.setBypassed<ChainPositions::HighCut>(false);

    updateCutFilter(leftHighCut, highCutCoefficients, chainSettings.highCutSlope);
    updateCutFilter(rightHighCut, highCutCoefficients, chainSettings.highCutSlope);
}

void MasterSlightAudioProcessor::updateFilters()
{
    auto chainSettings = getChainSettings(apvts);

    updateLowCutFilters(chainSettings);
    updatePeakFilter(chainSettings);
    updateHighCutFilters(chainSettings);
}


void MasterSlightAudioProcessor::startCapture10s()
{
    captureWrite.store(0, std::memory_order_release);
    capturing.store(true, std::memory_order_release);
}

void MasterSlightAudioProcessor::setParamFloatNotifyingHost(const juce::String& paramID, float value)
{
    if (auto* p = apvts.getParameter(paramID))
    {
        if (auto* fp = dynamic_cast<juce::AudioParameterFloat*>(p))
            fp->setValueNotifyingHost(fp->convertTo0to1(value));
    }
}

void MasterSlightAudioProcessor::applyAutoPeak(const OneBellParams& p)
{
    // Un-bypass peak 
    if (auto* bp = dynamic_cast<juce::AudioParameterBool*>(apvts.getParameter("Peak Bypassed")))
        bp->setValueNotifyingHost(bp->convertTo0to1(0.0f));

    setParamFloatNotifyingHost("Peak Freq", p.freqHz);
    setParamFloatNotifyingHost("Peak Quality", p.Q);
    setParamFloatNotifyingHost("Peak Gain", p.gainDb);
}


juce::AudioProcessorValueTreeState::ParameterLayout MasterSlightAudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    // Peak params (AI writes freq/Q; user knob is gain)
    layout.add(std::make_unique<juce::AudioParameterFloat>("Peak Freq",
        "Peak Freq",
        juce::NormalisableRange<float>(20.f, 20000.f, 1.f, 0.25f),
        750.f));

    layout.add(std::make_unique<juce::AudioParameterFloat>("Peak Gain",
        "Peak Gain",
        juce::NormalisableRange<float>(-12.f, 12.f, 0.1f, 1.f),
        0.0f));

    layout.add(std::make_unique<juce::AudioParameterFloat>("Peak Quality",
        "Peak Quality",
        juce::NormalisableRange<float>(0.2f, 4.f, 0.01f, 1.f),
        0.8f));

    layout.add(std::make_unique<juce::AudioParameterBool>("Peak Bypassed", "Peak Bypassed", false));

    // Analyzer UI toggle (your FFT view)
    layout.add(std::make_unique<juce::AudioParameterBool>("Analyzer Enabled", "Analyzer Enabled", true));

    // AI Analyze button
    layout.add(std::make_unique<juce::AudioParameterBool>("AI Analyze", "AI Analyze", false));

    return layout;
}


juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MasterSlightAudioProcessor();
}
