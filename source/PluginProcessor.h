/*
  ==============================================================================

    This file contains the basic framework code for a JUCE plugin processor.

  ==============================================================================
*/

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
template<typename T>
struct Fifo
{
    void prepare(int numChannels, int numSamples)
    {
        static_assert(std::is_same_v<T, juce::AudioBuffer<float>>,
                      "prepare(numChannels, numSamples) should only be used when the Fifo is holding juce::ºudioBuffer<float>");
        for ( auto& buffer : buffers )
        {
            buffer.setSize(numChannels,
                           numSamples,
                           false, // Clear everything ?
                           true, // Including extra space ?
                           true); // Avoid reallocating if you can?
            buffer.clear();
        }
    }

    void prepare(size_t numElements)
    {
        static_assert(std::is_same_v<T, std::vector<float>>,
                      "prepare(numElements) should only be used when the Fifo is holding std::vector<float>");
        for ( auto& buffer : buffers )
        {
            buffer.clear();
            buffer.resize(numElements, 0);
        }
    }

    bool push(const T& t)
    {
        auto write = fifo.write(1);
        if ( write.blockSize1 > 0 )
        {
            buffers[write.startIndex1] = t;
            return true;
        }
        return false;
    }

    bool pull(T& t)
    {
        auto read = fifo.read(1);
        if (read.blockSize1 > 0)
        {
            t = buffers[read.startIndex1];
            return true;
        }
        return false;
    }

    int getNumAvailableForReading() const
    {
        return fifo.getNumReady();
    }
private:
    static constexpr int Capacity = 30;
    std::array<T, Capacity> buffers;
    juce::AbstractFifo fifo{ Capacity };
};

enum Channel
{
    // The analyser will display two FFT curves, one for each audio channel.
    // That is because the FFT algorithm operates on a single channel of audio.
    Right, // effectively 0
    Left // effectively 1
};

// The FFT algorithm operates on a fix number of samples. 
// The host is passing it into the buffer which can have a variaty of different 
// sizes. We need a way to collect them into blocks of fix sizes.

template<typename BlockType>
struct SingleChannelSampleFifo
{
    SingleChannelSampleFifo(Channel ch) : channelToUse(ch)
    {
        prepared.set(false);
    }

    void update(const BlockType& buffer) // How do we feed the buffers
    {
        jassert(prepared.get());
        jassert(buffer.getNumChannels() > channelToUse);
        auto* channelPtr = buffer.getReadPointer(channelToUse);

        for (int i = 0; i < buffer.getNumSamples(); i++)
        {
            //pushNextSampleIntoFifo(channelPtr[i]);
            pushNextSampleToFifo(channelPtr[i]);
        }
    }

    void prepare(int bufferSize) // How do we prepare the buffers
    {
        prepared.set(false);
        size.set(bufferSize);

        bufferToFill.setSize(1, // Channel
                             bufferSize, // Num samples
                             false, // Keeping existing content
                             true, // Clear extra space
                             true); // Avoid reallocating
        audioBufferFifo.prepare(1, bufferSize);
        fifoIndex = 0;
        prepared.set(true);
    }
    //==============================================================================
    // How do we get buffers from it
    int getNumCompleteBuffersAvailable() const { return audioBufferFifo.getNumAvailableForReading(); } // How many we have
    bool isPrepared() const { return prepared.get(); }
    int getSize() const { return size.get(); }
    //==============================================================================
    bool getAudioBuffer(BlockType& buf) { return audioBufferFifo.pull(buf); } // How we get a buffer from it
private:
    Channel channelToUse;
    int fifoIndex = 0;
    Fifo<BlockType> audioBufferFifo;
    BlockType bufferToFill;
    juce::Atomic<bool> prepared = false;
    juce::Atomic<int> size = 0;

    void pushNextSampleToFifo(float sample)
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

// Next, while our single sample Fifo is collecting individual samples from the buffers into blocks 
// we need a Fifo that the GUI thread can use to retrieve this blocks that the simple channel sample 
// Fifo has produced. 

enum Slope
{
    Slope_12,
    Slope_24,
    Slope_36,
    Slope_48
};

struct ChainSettings
{
    float peakFreq { 0 }, peakGainInDecibels { 0 }, peakQuality { 1.f };
    float lowCutFreq { 0 }, highCutFreq { 0 };

    Slope lowCutSlope { Slope::Slope_12 }, highCutSlope { Slope::Slope_12 };

    bool lowCutBypassed { false }, highCutBypassed { false }, peakBypassed { false };
};

ChainSettings getChainSettings(juce::AudioProcessorValueTreeState& apvts);

// To display the response curve of the filter, we need to give the editor its own instance of the mono chain,
// And to do that we need to make the stuff that makes the mono chain public.
// So we will move all of the type aliases out of the audio processor and also make the enum chain positions public.

using Filter = juce::dsp::IIR::Filter<float>;

// The cut filters are build with their own ProcessorChain filters, and that instance have four filters within it.
// Each of this filters has a 12db/oct response that is configured as a lowpass or highpass filter.
// We are going to use a helper function from JUCE that allows us to define IIR filters with custom orders.
// We've been describing the slope in terms of db/oct, but the slope of cut filters it's also known by its order.
// A LowCut filter is also known as a HighPass filter.
// A HighCut filter is also known as a LowPass filter.

using CutFilter = juce::dsp::ProcessorChain<Filter, Filter, Filter, Filter>;

using MonoChain = juce::dsp::ProcessorChain<CutFilter, Filter, CutFilter>;

enum ChainPositions
{
    LowCut,
    Peak,
    HighCut
};

using Coefficients = Filter::CoefficientsPtr; // Alias to the Coefficients to update them

void updateCoefficents(Coefficients& old, const Coefficients& replacements);

Coefficients makePeakFilter(const ChainSettings& chainSettings, double sampleRate);

// Set bypassed false function on each index
template<int Index, typename ChainType, typename CoefficientType>
void update(ChainType& chain, const CoefficientType& coefficients)
{
    updateCoefficents(chain.template get<Index>().coefficients, coefficients[Index]);
    chain.template setBypassed<Index>(false);
}

// Function to update Cut Filter coefficients
template<typename ChainType, typename CoefficientType>
void updateCutFilter(ChainType& chain,
                     const CoefficientType& coefficents,
                     const Slope& slope)
{
    chain.template setBypassed<0>(true);
    chain.template setBypassed<1>(true);
    chain.template setBypassed<2>(true);
    chain.template setBypassed<3>(true);

    // We start with Slope_48 becase we are going to run through all the slopes (3,2,1,0).
    // That is why we don't add a brake at the end of the cases.
    switch (slope)
    {
        case Slope_48:
            {
                update<3>(chain, coefficents);
            }
        case Slope_36:
            {
                update<2>(chain, coefficents);
            }
        case Slope_24:
            {
                update<1>(chain, coefficents);
            }
        case Slope_12:
            {
                update<0>(chain, coefficents);
            }
    }
}

// We use the "inline" declaration, otherwise the compiler will produce a definition of this function 
// everywhere that this header file is included and the linker will not know which compile cpp 
// to use for the definition.
inline auto makeLowCutFilter(const ChainSettings& chainSettings, double sampleRate)
{
    return juce::dsp::FilterDesign<float>::designIIRHighpassHighOrderButterworthMethod(chainSettings.lowCutFreq,
                                                                                sampleRate,
                                                                                2 * (chainSettings.lowCutSlope + 1));
}

inline auto makeHighCutFilter(const ChainSettings& chainSettings, double sampleRate)
{
    return juce::dsp::FilterDesign<float>::designIIRLowpassHighOrderButterworthMethod(chainSettings.highCutFreq,
                                                                               sampleRate,
                                                                               2 * (chainSettings.highCutSlope + 1));
}

//==============================================================================
/**
*/
class SimpleEQAudioProcessor  : public juce::AudioProcessor
{
public:
    //==============================================================================
    SimpleEQAudioProcessor();
    ~SimpleEQAudioProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

   #ifndef JucePlugin_PreferredChannelConfigurations
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
   #endif

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    //==============================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    //==============================================================================
    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    //==============================================================================
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    //==============================================================================
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    juce::AudioProcessorValueTreeState apvts {*this, nullptr, "Parameters", createParameterLayout()};

    using BlockType = juce::AudioBuffer<float>;
    SingleChannelSampleFifo<BlockType> leftChannelFifo{ Channel::Left };
    SingleChannelSampleFifo<BlockType> rightChannelFifo{ Channel::Right };
private:
    MonoChain leftChain, rightChain;

    // In C++, the "&" symbol after a function parameter means that the parameter 
    // is being passed by reference rather than by value. 
    // This means it's not a copy of the original value but a reference, and therefore, 
    // if the reference is changed, the original value is also changed.

    void updatePeakFilter(const ChainSettings& chainSettings);
    
    void updateLowCutFilters(const ChainSettings& chainSettings);
    void updateHighCutFilters(const ChainSettings& chainSettings);

    void updateFilters();

    juce::dsp::Oscillator<float> osc; // Will produce a sound wave at a particular frequency and we want it to line it up in our grid.
    //==============================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SimpleEQAudioProcessor)
};
