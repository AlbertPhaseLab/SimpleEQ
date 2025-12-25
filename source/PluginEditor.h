/*
  ==============================================================================

    This file contains the basic framework code for a JUCE plugin editor.

  ==============================================================================
*/

#pragma once

// #include <JuceHeader.h>
#include "PluginProcessor.h"
#include <juce_dsp/juce_dsp.h>

enum FFTOrder
{
    order2048 = 11,
    order4096 = 12,
    order8192 = 13
};

template<typename BlockType>
struct FFTDataGenerator
{
    /**
    * Produces the FFT data from an audio buffer
    */
    void produceFFTDataForRendering(const juce::AudioBuffer<float>& audioData, const float negativeInfinity) // Feed audio into it
    {
        const auto fftSize = getFFTSize();

        fftData.assign(fftData.size(), 0);
        auto* readIndex = audioData.getReadPointer(0);
        //std::copy(readIndex, +fftSize, fftData.begin());
        std::copy(readIndex, readIndex + fftSize, fftData.begin());
        

        // First apply a windowing function to our data
        window->multiplyWithWindowingTable(fftData.data(), fftSize);        // [1]

        // Then render out FFT data...
        forwardFFT->performFrequencyOnlyForwardTransform(fftData.data());   // [2]

        int numBins = (int)fftSize / 2;

        // Normalize the fft values.
        for (int i = 0; i < numBins; i++)
        {
            fftData[i] /= (float) numBins;
        }

        // Convert them to decibels
        for (int i = 0; i < numBins; i++)
        {
            fftData[i] = juce::Decibels::gainToDecibels(fftData[i], negativeInfinity);
        }

        fftDataFifo.push(fftData);
    }

    void changeOrder(FFTOrder newOrder)
    {
        // When you change order, recreate the window, forwardFFT, fifo, fftData
        // also reset the fifoIndex
        // things that need recreating should be created on the heap via std::make_unique<>

        order = newOrder;
        auto fftSize = getFFTSize();

        forwardFFT = std::make_unique<juce::dsp::FFT>(order);
        window = std::make_unique<juce::dsp::WindowingFunction<float>>(fftSize, juce::dsp::WindowingFunction<float>::blackmanHarris);

        fftData.clear();
        fftData.resize(fftSize * 2, 0);

        fftDataFifo.prepare(fftData.size());
    }
    //======================================================================================
    int getFFTSize() const { return 1 << order; }
    int getNumAvailableFFTDataBlocks() const { return fftDataFifo.getNumAvailableForReading(); } // See how much FFT data we have available
    //======================================================================================
    bool getFFTData(BlockType& fftData) { return fftDataFifo.pull(fftData); } // How we get FFT data
private:
    FFTOrder order;
    BlockType fftData;
    std::unique_ptr<juce::dsp::FFT> forwardFFT;
    std::unique_ptr<juce::dsp::WindowingFunction<float>> window;

    Fifo<BlockType> fftDataFifo;
};

template<typename PathType>
struct AnalyzerPathGenerator
{
    /*
    Converts 'renderData[] into a juce::Path'
    */
    void generatePath(const std::vector<float>& renderData,
                      juce::Rectangle<float> fftBounds,
                      int fftSize,
                      float binWidth,
                      float negativeInfinity)
    {
        auto top = fftBounds.getY();
        auto bottom = fftBounds.getHeight();
        auto width = fftBounds.getWidth();

        int numBins = (int)fftSize / 2;

        PathType p;
        p.preallocateSpace(3 * (int)fftBounds.getWidth());

        auto map = [bottom, top, negativeInfinity](float v)
        {
            return juce::jmap(v,
                              negativeInfinity, 0.f,
                              float(bottom),
                              top);
        };

        auto y = map(renderData[0]);

        jassert( !std::isnan(y) && !std::isinf(y) );

        p.startNewSubPath(0, y);

        const int pathResolution = 2; // We can draw line-to's every 'pathResolution' pixels.

        for (int binNum = 1; binNum < numBins; binNum += pathResolution)
        {
            y = map(renderData[binNum]);

            jassert( !std::isnan(y) && !std::isinf(y));

            if ( !std::isnan(y) && !std::isinf(y) )
            {
                auto binFreq = binNum * binWidth;
                auto normalizedBinX = juce::mapFromLog10(binFreq, 20.f, 20000.f);
                int binX = std::floor(normalizedBinX * width);
                p.lineTo(binX, y);
            }
        }
        pathFifo.push(p);
    }
    
    int getNumPathsAvailable() const
    {
        return pathFifo.getNumAvailableForReading();
    }

    bool getPath(PathType& path)
    {
        return pathFifo.pull(path);
    }
private:
    Fifo<PathType> pathFifo;
};

struct LookAndFeel : juce::LookAndFeel_V4
{
    void drawRotarySlider(juce::Graphics&,
                          int x, int y, int width, int height,
                          float sliderPosProportional,
                          float rotaryStartAngle,
                          float rotaryEndAngle,
                          juce::Slider&) override;

    void drawToggleButton(juce::Graphics &g,
                          juce::ToggleButton & toggleButton,
                          bool shouldDrawButtonAsHighlighted,
                          bool shouldDrawButtonAsDown) override;
};

struct RotarySliderWithLabels : juce::Slider
{
    // Anything you want to draw on the actual Slider part component is drawn with the LookAndFeel member function. 
    // Everything outside of it, is drawn in the Components Paint function.
    RotarySliderWithLabels(juce::RangedAudioParameter& rap, const juce::String& unitSuffix) : 
        juce::Slider(juce::Slider::SliderStyle::RotaryHorizontalVerticalDrag,
                     juce::Slider::TextEntryBoxPosition::NoTextBox),
        param(&rap),
        suffix(unitSuffix)
    {
        setLookAndFeel(&lnf);
    }

    ~RotarySliderWithLabels()
    {
        setLookAndFeel(nullptr);
    }

    struct LabelPos
    {
        float pos;
        juce::String label;
    };

    juce::Array<LabelPos> labels;

    void paint(juce::Graphics& g) override;
    juce::Rectangle<int> getSliderBounds() const;
    int getTextHeight() const { return 10;  } // Try smaller values like 10 or 8
    juce::String getDisplayString() const;

    private:
        LookAndFeel lnf;

        juce::RangedAudioParameter* param;
        juce::String suffix;
};

struct PathProducer
{
    PathProducer(SingleChannelSampleFifo<SimpleEQAudioProcessor::BlockType>& scsf) :
        leftChannelFifo(&scsf)
    {
        leftChannelFFTDataGenerator.changeOrder(FFTOrder::order2048);
        monoBuffer.setSize(1, leftChannelFFTDataGenerator.getFFTSize());
    }

    void process(juce::Rectangle<float> fftBounds, double sampleRate);
    juce::Path getPath() { return leftChannelFFTPath; }
private:
    // Convert samples into FFT data:
        // 1- Buffers of randomed size
        // 2- Single Channel Sample Fifo -> Fixed size blocks
        // 3- FFT Data Generator -> FFT data blocks
        // 4- Path producer -> juce::Path
        // 5- juce::Path's get rendered and consumed by the GUI

    SingleChannelSampleFifo<SimpleEQAudioProcessor::BlockType>* leftChannelFifo;

    // Buffer that feeds audio from the right to the left. That means that the blocks get shifted to 
    // the right (time direction) one position, and the closest to the right gets dicarted.
    juce::AudioBuffer<float> monoBuffer;

    FFTDataGenerator<std::vector<float>> leftChannelFFTDataGenerator;

    AnalyzerPathGenerator<juce::Path> pathProducer;

    juce::Path leftChannelFFTPath;
};

// To migrate the code from the editor to a separed component we need to inherit from the things 
// that the editor is inheriting and refactor what we already have.

struct ResponseCurveComponent : juce::Component,
    juce::AudioProcessorParameter::Listener,
    juce::Timer
{
    ResponseCurveComponent(SimpleEQAudioProcessor&);
    ~ResponseCurveComponent();

    void parameterValueChanged(int parameterIndex, float newValue) override;

    void parameterGestureChanged(int parameterIndex, bool gestureIsStarting) override {};

    void timerCallback() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    private:
        // This reference is provided as a quick way for your editor to
        // access the processor object that created it.
        SimpleEQAudioProcessor& audioProcessor;
        juce::Atomic<bool> parametersChanged{ false };

        MonoChain monoChain;

        void updateChain(); // Chain is going to be update during construction

        juce::Image background;

        juce::Rectangle<int> getRenderArea();

        juce::Rectangle<int> getAnalysisArea();

        PathProducer leftPathProducer, rightPathProducer;
};

//==============================================================================
struct PowerButton : juce::ToggleButton { };
struct AnalyzerButton : juce::ToggleButton 
{ 
    void resized() override
    {
        auto bounds = getLocalBounds();
        auto insetRect = bounds.reduced(4);
        
        randomPath.clear();

        juce::Random r;

        randomPath.startNewSubPath(insetRect.getX(),
                                   insetRect.getY() + insetRect.getHeight() * r.nextFloat());

        for (auto x = insetRect.getX() + 1; x < insetRect.getRight(); x += 2)
        {
            randomPath.lineTo(x,
                              insetRect.getY() + insetRect.getHeight() * r.nextFloat());
        }
    }

    juce::Path randomPath;
};
/**
*/
// The easiest way to respond to parameter changes is to register as a listener to all of them.
// Callbacks are going to happen on the audio thread and this means we cannot to any GUI stuff
// in this callbacks (like update the editors filter chain or trigger a repaint).
// But what we can do is set a timer flag that the timer can check and update based on that flags.
class SimpleEQAudioProcessorEditor  : public juce::AudioProcessorEditor
{
public:
    SimpleEQAudioProcessorEditor (SimpleEQAudioProcessor&);
    ~SimpleEQAudioProcessorEditor() override;

    //==============================================================================
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // This reference is provided as a quick way for your editor to
    // access the processor object that created it.
    SimpleEQAudioProcessor& audioProcessor;

    RotarySliderWithLabels peakFreqSlider,
        peakGainSlider,
        peakQualitySlider,
        lowCutFreqSlider,
        highCutFreqSlider,
        lowCutSlopeSlider,
        highCutSlopeSlider;

    ResponseCurveComponent responseCurveComponent;
    //RotarySliderWithLabels rotarySliderWIhtLabels;

    using APVTS = juce::AudioProcessorValueTreeState;
    using Attachment = APVTS::SliderAttachment;

    Attachment peakFreqSliderAttachment,
        peakGainSliderAttachment,
        peakQualitySliderAttachment,
        lowCutFreqSliderAttachment,
        highCutFreqSliderAttachment,
        lowCutSlopeSliderAttachment,
        highCutSlopeSliderAttachment;

    PowerButton lowcutBypassButton, highcutBypassButton, peakBypassButton; 
    AnalyzerButton analyzerEnabledButton;

    using ButtonAttachment = APVTS::ButtonAttachment;
    ButtonAttachment lowcutBypassedButtonAttachment, 
        highcutBypassedButtonAttachment, 
        peakBypassedButtonAttachment, 
        analyzerEnabledButtonAttachment;

    std::vector<juce::Component*> getComps(); // Function to dive all the sliders in a factor to iterate easily.

    LookAndFeel lnf;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SimpleEQAudioProcessorEditor)
};
