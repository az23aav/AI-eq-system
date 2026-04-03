/*
  ==============================================================================

    PluginEditor.cpp
    Created: 15 Feb 2026 3:30:22pm
    Author:  Александр

  ==============================================================================
*/

#include "PluginProcessor.h"
#include "PluginEditor.h"

// LookAndFeel
void LookAndFeel::drawRotarySlider(juce::Graphics& g,
    int x, int y, int width, int height,
    float sliderPosProportional,
    float rotaryStartAngle,
    float rotaryEndAngle,
    juce::Slider& slider)
{
    using namespace juce;

    auto bounds = Rectangle<float>((float)x, (float)y, (float)width, (float)height);
    auto enabled = slider.isEnabled();

    // RED knob
    g.setColour(enabled ? Colours::red : Colours::darkgrey);
    g.fillEllipse(bounds);

    // outline
    g.setColour(enabled ? Colours::darkred : Colours::grey);
    g.drawEllipse(bounds, 1.5f);

    if (auto* rswl = dynamic_cast<RotarySliderWithLabels*>(&slider))
    {
        auto center = bounds.getCentre();
        Path p;

        Rectangle<float> r;
        r.setLeft(center.getX() - 2);
        r.setRight(center.getX() + 2);
        r.setTop(bounds.getY());
        r.setBottom(center.getY() - rswl->getTextHeight() * 1.5f);

        p.addRoundedRectangle(r, 2.f);

        jassert(rotaryStartAngle < rotaryEndAngle);
        auto sliderAngRad = jmap(sliderPosProportional, 0.f, 1.f, rotaryStartAngle, rotaryEndAngle);
        p.applyTransform(AffineTransform().rotated(sliderAngRad, center.getX(), center.getY()));

        // pointer
        g.setColour(enabled ? Colours::white : Colours::lightgrey);
        g.fillPath(p);

        // value box
        g.setFont((float)rswl->getTextHeight());
        auto text = rswl->getDisplayString();
        auto strWidth = g.getCurrentFont().getStringWidth(text);

        r.setSize((float)strWidth + 10.f, (float)rswl->getTextHeight() + 6.f);
        r.setCentre(bounds.getCentre());

        g.setColour(Colours::black);
        g.fillRoundedRectangle(r, 3.f);

        g.setColour(Colours::white);
        g.drawFittedText(text, r.toNearestInt(), Justification::centred, 1);
    }
}

void LookAndFeel::drawToggleButton(juce::Graphics& g,
    juce::ToggleButton& toggleButton,
    bool,
    bool)
{
    using namespace juce;

    if (auto* analyzerButton = dynamic_cast<AnalyzerButton*>(&toggleButton))
    {
        auto color = !toggleButton.getToggleState() ? Colours::dimgrey : Colour(0u, 172u, 1u);
        g.setColour(color);

        auto bounds = toggleButton.getLocalBounds();
        g.drawRect(bounds);

        g.strokePath(analyzerButton->randomPath, PathStrokeType(1.f));
    }
}

// RotarySliderWithLabels
void RotarySliderWithLabels::paint(juce::Graphics& g)
{
    using namespace juce;

    auto startAng = degreesToRadians(180.f + 45.f);
    auto endAng = degreesToRadians(180.f - 45.f) + MathConstants<float>::twoPi;

    auto range = getRange();
    auto sliderBounds = getSliderBounds();

    getLookAndFeel().drawRotarySlider(g,
        sliderBounds.getX(),
        sliderBounds.getY(),
        sliderBounds.getWidth(),
        sliderBounds.getHeight(),
        jmap((float)getValue(), (float)range.getStart(), (float)range.getEnd(), 0.0f, 1.0f),
        startAng,
        endAng,
        *this);

    auto center = sliderBounds.toFloat().getCentre();
    auto radius = sliderBounds.getWidth() * 0.5f;

    g.setColour(juce::Colours::white);
    g.setFont((float)getTextHeight());

    for (int i = 0; i < labels.size(); ++i)
    {
        auto pos = labels.getReference(i).pos;
        auto ang = jmap(pos, 0.f, 1.f, startAng, endAng);
        auto c = center.getPointOnCircumference(radius + getTextHeight() * 0.5f + 1.f, ang);

        juce::Rectangle<float> r;
        auto str = labels.getReference(i).label;
        r.setSize((float)g.getCurrentFont().getStringWidth(str), (float)getTextHeight());
        r.setCentre(c);
        r.setY(r.getY() + getTextHeight());

        g.drawFittedText(str, r.toNearestInt(), juce::Justification::centred, 1);
    }
}

juce::Rectangle<int> RotarySliderWithLabels::getSliderBounds() const
{
    auto bounds = getLocalBounds();
    auto size = juce::jmin(bounds.getWidth(), bounds.getHeight());
    size -= getTextHeight() * 2;

    juce::Rectangle<int> r;
    r.setSize(size, size);
    r.setCentre(bounds.getCentreX(), 0);
    r.setY(2);
    return r;
}

juce::String RotarySliderWithLabels::getDisplayString() const
{
    if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(param))
        return choiceParam->getCurrentChoiceName();

    juce::String str;
    bool addK = false;

    if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(param))
    {
        float val = (float)getValue();
        if (val > 999.f) { val /= 1000.f; addK = true; }
        str = juce::String(val, (addK ? 2 : 1));
    }

    if (suffix.isNotEmpty())
    {
        str << " ";
        if (addK) str << "k";
        str << suffix;
    }

    return str;
}

// ResponseCurveComponent 
ResponseCurveComponent::ResponseCurveComponent(MasterSlightAudioProcessor& p)
    : audioProcessor(p),
    leftPathProducer(audioProcessor.leftChannelFifo),
    rightPathProducer(audioProcessor.rightChannelFifo)
{
    const auto& params = audioProcessor.getParameters();
    for (auto param : params)
        param->addListener(this);

    updateChain();
    startTimerHz(60);
}

ResponseCurveComponent::~ResponseCurveComponent()
{
    const auto& params = audioProcessor.getParameters();
    for (auto param : params)
        param->removeListener(this);
}

void ResponseCurveComponent::parameterValueChanged(int, float)
{
    parametersChanged.set(true);
}

void ResponseCurveComponent::updateResponseCurve()
{
    using namespace juce;

    auto responseArea = getAnalysisArea();
    auto w = responseArea.getWidth();

    auto& lowcut = monoChain.get<ChainPositions::LowCut>();
    auto& peak = monoChain.get<ChainPositions::Peak>();
    auto& highcut = monoChain.get<ChainPositions::HighCut>();

    auto sampleRate = audioProcessor.getSampleRate();

    std::vector<double> mags;
    mags.resize((size_t)w);

    for (int i = 0; i < w; ++i)
    {
        double mag = 1.0;
        auto freq = mapToLog10(double(i) / double(w), 20.0, 20000.0);

        if (!monoChain.isBypassed<ChainPositions::Peak>())
            mag *= peak.coefficients->getMagnitudeForFrequency(freq, sampleRate);

        // low cut (always on)
        if (!monoChain.isBypassed<ChainPositions::LowCut>())
        {
            if (!lowcut.isBypassed<0>()) mag *= lowcut.get<0>().coefficients->getMagnitudeForFrequency(freq, sampleRate);
            if (!lowcut.isBypassed<1>()) mag *= lowcut.get<1>().coefficients->getMagnitudeForFrequency(freq, sampleRate);
            if (!lowcut.isBypassed<2>()) mag *= lowcut.get<2>().coefficients->getMagnitudeForFrequency(freq, sampleRate);
            if (!lowcut.isBypassed<3>()) mag *= lowcut.get<3>().coefficients->getMagnitudeForFrequency(freq, sampleRate);
        }

        // high cut (always on)
        if (!monoChain.isBypassed<ChainPositions::HighCut>())
        {
            if (!highcut.isBypassed<0>()) mag *= highcut.get<0>().coefficients->getMagnitudeForFrequency(freq, sampleRate);
            if (!highcut.isBypassed<1>()) mag *= highcut.get<1>().coefficients->getMagnitudeForFrequency(freq, sampleRate);
            if (!highcut.isBypassed<2>()) mag *= highcut.get<2>().coefficients->getMagnitudeForFrequency(freq, sampleRate);
            if (!highcut.isBypassed<3>()) mag *= highcut.get<3>().coefficients->getMagnitudeForFrequency(freq, sampleRate);
        }

        mags[(size_t)i] = Decibels::gainToDecibels(mag);
    }

    responseCurve.clear();

    const double outputMin = responseArea.getBottom();
    const double outputMax = responseArea.getY();

    auto mapY = [outputMin, outputMax](double input)
        {
            return jmap(input, -12.0, 12.0, outputMin, outputMax);
        };

    responseCurve.startNewSubPath((float)responseArea.getX(), (float)mapY(mags.front()));
    for (size_t i = 1; i < mags.size(); ++i)
        responseCurve.lineTo((float)(responseArea.getX() + (int)i), (float)mapY(mags[i]));
}

void ResponseCurveComponent::paint(juce::Graphics& g)
{
    using namespace juce;

    g.fillAll(Colours::black);
    drawBackgroundGrid(g);

    auto responseArea = getAnalysisArea();

    if (shouldShowFFTAnalysis)
    {
        auto leftChannelFFTPath = leftPathProducer.getPath();
        leftChannelFFTPath.applyTransform(AffineTransform().translation((float)responseArea.getX(), (float)responseArea.getY()));
        g.setColour(Colour(97u, 18u, 167u));
        g.strokePath(leftChannelFFTPath, PathStrokeType(1.f));

        auto rightChannelFFTPath = rightPathProducer.getPath();
        rightChannelFFTPath.applyTransform(AffineTransform().translation((float)responseArea.getX(), (float)responseArea.getY()));
        g.setColour(Colour(215u, 201u, 134u));
        g.strokePath(rightChannelFFTPath, PathStrokeType(1.f));
    }

    g.setColour(Colours::white);
    g.strokePath(responseCurve, PathStrokeType(2.f));

    g.setColour(Colours::orange);
    g.drawRoundedRectangle(getRenderArea().toFloat(), 4.f, 1.f);
}

std::vector<float> ResponseCurveComponent::getFrequencies()
{
    return { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };
}

std::vector<float> ResponseCurveComponent::getGains()
{
    return { -12, -6, 0, 6, 12 };
}

std::vector<float> ResponseCurveComponent::getXs(const std::vector<float>& freqs, float left, float width)
{
    std::vector<float> xs;
    xs.reserve(freqs.size());
    for (auto f : freqs)
        xs.push_back(left + width * juce::mapFromLog10(f, 20.f, 20000.f));
    return xs;
}

void ResponseCurveComponent::drawBackgroundGrid(juce::Graphics& g)
{
    using namespace juce;

    auto freqs = getFrequencies();

    auto renderArea = getAnalysisArea();
    auto left = (float)renderArea.getX();
    auto right = (float)renderArea.getRight();
    auto top = (float)renderArea.getY();
    auto bottom = (float)renderArea.getBottom();
    auto width = (float)renderArea.getWidth();

    auto xs = getXs(freqs, left, width);

    g.setColour(Colours::dimgrey);
    for (auto x : xs)
        g.drawVerticalLine((int)x, top, bottom);

    auto gains = getGains();
    for (auto gDb : gains)
    {
        auto y = jmap(gDb, -12.f, 12.f, bottom, top);
        g.setColour(gDb == 0.f ? Colour(0u, 172u, 1u) : Colours::darkgrey);
        g.drawHorizontalLine((int)y, left, right);
    }
}

void ResponseCurveComponent::drawTextLabels(juce::Graphics& g)
{
    using namespace juce;

    g.setColour(Colours::white);
    g.setFont(10.0f);

    auto renderArea = getAnalysisArea();
    auto left = (float)renderArea.getX();
    auto bottom = (float)renderArea.getBottom();
    auto top = (float)renderArea.getY();
    auto width = (float)renderArea.getWidth();

    auto freqs = getFrequencies();
    auto xs = getXs(freqs, left, width);

    for (int i = 0; i < (int)freqs.size(); ++i)
    {
        auto f = freqs[(size_t)i];
        auto x = xs[(size_t)i];

        bool addK = false;
        String str;
        if (f > 999.f) { addK = true; f /= 1000.f; }

        str << f;
        if (addK) str << "k";
        str << "Hz";

        auto textWidth = g.getCurrentFont().getStringWidth(str);
        Rectangle<int> r;
        r.setSize(textWidth, 10);
        r.setCentre((int)x, 0);
        r.setY(1);

        g.drawFittedText(str, r, Justification::centred, 1);
    }

    auto gains = getGains();
    for (auto gDb : gains)
    {
        auto y = jmap(gDb, -12.f, 12.f, bottom, top);
        String str;
        if (gDb > 0) str << "+";
        str << gDb;

        auto textWidth = g.getCurrentFont().getStringWidth(str);
        Rectangle<int> r;
        r.setSize(textWidth, 10);
        r.setX(getWidth() - textWidth - 2);
        r.setCentre(r.getCentreX(), (int)y);

        g.setColour(gDb == 0.f ? Colour(0u, 172u, 1u) : Colours::lightgrey);
        g.drawFittedText(str, r, Justification::centredLeft, 1);
    }
}

void ResponseCurveComponent::resized()
{
    responseCurve.preallocateSpace(getWidth() * 3);
    updateResponseCurve();
}

void ResponseCurveComponent::timerCallback()
{
    if (shouldShowFFTAnalysis)
    {
        auto fftBounds = getAnalysisArea().toFloat();
        auto sampleRate = audioProcessor.getSampleRate();

        leftPathProducer.process(fftBounds, sampleRate);
        rightPathProducer.process(fftBounds, sampleRate);
    }

    if (parametersChanged.compareAndSetBool(false, true))
    {
        updateChain();
        updateResponseCurve();
    }

    repaint();
}

void ResponseCurveComponent::updateChain()
{
    auto chainSettings = getChainSettings(audioProcessor.apvts);

    monoChain.setBypassed<ChainPositions::LowCut>(false);
    monoChain.setBypassed<ChainPositions::Peak>(chainSettings.peakBypassed);
    monoChain.setBypassed<ChainPositions::HighCut>(false);

    auto peakCoefficients = makePeakFilter(chainSettings, audioProcessor.getSampleRate());
    updateCoefficients(monoChain.get<ChainPositions::Peak>().coefficients, peakCoefficients);

    auto lowCutCoefficients = makeLowCutFilter(chainSettings, audioProcessor.getSampleRate());
    auto highCutCoefficients = makeHighCutFilter(chainSettings, audioProcessor.getSampleRate());

    updateCutFilter(monoChain.get<ChainPositions::LowCut>(), lowCutCoefficients, chainSettings.lowCutSlope);
    updateCutFilter(monoChain.get<ChainPositions::HighCut>(), highCutCoefficients, chainSettings.highCutSlope);
}

juce::Rectangle<int> ResponseCurveComponent::getRenderArea()
{
    auto bounds = getLocalBounds();
    bounds.removeFromTop(12);
    bounds.removeFromBottom(2);
    bounds.removeFromLeft(20);
    bounds.removeFromRight(20);
    return bounds;
}

juce::Rectangle<int> ResponseCurveComponent::getAnalysisArea()
{
    auto bounds = getRenderArea();
    bounds.removeFromTop(4);
    bounds.removeFromBottom(4);
    return bounds;
}

// PathProducer
void PathProducer::process(juce::Rectangle<float> fftBounds, double sampleRate)
{
    juce::AudioBuffer<float> tempIncomingBuffer;

    while (leftChannelFifo->getNumCompleteBuffersAvailable() > 0)
    {
        if (leftChannelFifo->getAudioBuffer(tempIncomingBuffer))
        {
            auto size = tempIncomingBuffer.getNumSamples();

            juce::FloatVectorOperations::copy(monoBuffer.getWritePointer(0, 0),
                monoBuffer.getReadPointer(0, size),
                monoBuffer.getNumSamples() - size);

            juce::FloatVectorOperations::copy(monoBuffer.getWritePointer(0, monoBuffer.getNumSamples() - size),
                tempIncomingBuffer.getReadPointer(0, 0),
                size);

            leftChannelFFTDataGenerator.produceFFTDataForRendering(monoBuffer, -48.f);
        }
    }

    const auto fftSize = leftChannelFFTDataGenerator.getFFTSize();
    const auto binWidth = sampleRate / double(fftSize);

    while (leftChannelFFTDataGenerator.getNumAvailableFFTDataBlocks() > 0)
    {
        std::vector<float> fftData;
        if (leftChannelFFTDataGenerator.getFFTData(fftData))
            pathProducer.generatePath(fftData, fftBounds, fftSize, (float)binWidth, -48.f);
    }

    while (pathProducer.getNumPathsAvailable() > 0)
        pathProducer.getPath(leftChannelFFTPath);
}

// Editor 
MasterSlightAudioProcessorEditor::MasterSlightAudioProcessorEditor(MasterSlightAudioProcessor& p)
    : AudioProcessorEditor(&p),
    audioProcessor(p),

    freqSlider(*audioProcessor.apvts.getParameter("Peak Freq"), "Hz"),
    gainSlider(*audioProcessor.apvts.getParameter("Peak Gain"), "dB"),
    qSlider(*audioProcessor.apvts.getParameter("Peak Quality"), ""),

    responseCurveComponent(audioProcessor),

    freqAttachment(audioProcessor.apvts, "Peak Freq", freqSlider),
    gainAttachment(audioProcessor.apvts, "Peak Gain", gainSlider),
    qAttachment(audioProcessor.apvts, "Peak Quality", qSlider),

    analyzerEnabledButtonAttachment(audioProcessor.apvts, "Analyzer Enabled", analyzerEnabledButton),
    aiAnalyzeButtonAttachment(audioProcessor.apvts, "AI Analyze", aiAnalyzeButton)
{
    // Labels
    freqSlider.labels.add({ 0.f, "20Hz" });
    freqSlider.labels.add({ 1.f, "20kHz" });

    gainSlider.labels.add({ 0.f, "-12dB" });
    gainSlider.labels.add({ 0.5f, "0" });
    gainSlider.labels.add({ 1.f, "+12dB" });

    qSlider.labels.add({ 0.f, "0.2" });
    qSlider.labels.add({ 1.f, "4.0" });

    addAndMakeVisible(responseCurveComponent);

    addAndMakeVisible(freqSlider);
    addAndMakeVisible(gainSlider);
    addAndMakeVisible(qSlider);

    addAndMakeVisible(analyzerEnabledButton);
    analyzerEnabledButton.setLookAndFeel(&lnf);

    addAndMakeVisible(aiAnalyzeButton);

    auto safePtr = juce::Component::SafePointer<MasterSlightAudioProcessorEditor>(this);

    analyzerEnabledButton.onClick = [safePtr]()
        {
            if (auto* comp = safePtr.getComponent())
                comp->responseCurveComponent.toggleAnalysisEnablement(comp->analyzerEnabledButton.getToggleState());
        };

    aiAnalyzeButton.onClick = [safePtr]()
        {
            if (auto* comp = safePtr.getComponent())
            {
                comp->audioProcessor.startCapture10s();
                comp->aiAnalyzeButton.setToggleState(false, juce::dontSendNotification); // momentary
            }
        };

    setSize(520, 460);
}

MasterSlightAudioProcessorEditor::~MasterSlightAudioProcessorEditor()
{
    analyzerEnabledButton.setLookAndFeel(nullptr);
}

void MasterSlightAudioProcessorEditor::paint(juce::Graphics& g)
{
    using namespace juce;

    g.fillAll(Colours::black);

    g.setColour(Colours::white);
    g.setFont(Font(26.0f, Font::bold));
    g.drawFittedText("MasterSlight", getLocalBounds().removeFromTop(35), Justification::centred, 1);
}

void MasterSlightAudioProcessorEditor::resized()
{
    auto bounds = getLocalBounds();
    bounds.removeFromTop(34);

    auto topRow = bounds.removeFromTop(30);
    aiAnalyzeButton.setBounds(topRow.removeFromLeft(120).reduced(2));

    auto analyzerArea = topRow.removeFromLeft(50).reduced(2);
    analyzerEnabledButton.setBounds(analyzerArea);

    bounds.removeFromTop(6);

    auto responseArea = bounds.removeFromTop(140);
    responseCurveComponent.setBounds(responseArea);

    bounds.removeFromTop(8);

    // 3 knobs (Freq / Gain / Q)
    auto knobArea = bounds.reduced(20, 10);
    auto w = knobArea.getWidth() / 3;

    freqSlider.setBounds(knobArea.removeFromLeft(w).reduced(10));
    gainSlider.setBounds(knobArea.removeFromLeft(w).reduced(10));
    qSlider.setBounds(knobArea.reduced(10));
}