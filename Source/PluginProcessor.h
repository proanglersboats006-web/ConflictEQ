#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "SharedBus.h"

class ConflictEQProcessor : public juce::AudioProcessor,
                            private juce::Timer
{
public:
    static constexpr int numEqBands = 6;

    ConflictEQProcessor();
    ~ConflictEQProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Conflict EQ"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // Коэффициенты полосы: 0 = low shelf, 1..4 = peak, 5 = high shelf
    static juce::dsp::IIR::Coefficients<float>::Ptr makeCoeffs (int band, double sr, float freq, float gainDb, float q);

    juce::String getInstanceName() const;
    int getGroup() const;
    std::array<float, ceq::numBands> getMyBands() const;
    std::vector<ceq::Peer> getPeers() const;

    juce::AudioProcessorValueTreeState apvts;

private:
    void timerCallback() override;
    void updateFilters (bool force);
    void pushSample (float s);
    void analyse();

    std::array<std::atomic<float>*, numEqBands> rawF {}, rawG {}, rawQ {};
    std::atomic<float>* rawGroup = nullptr;

    juce::SharedResourcePointer<ceq::SharedBus> bus;
    juce::uint32 instanceId = 0;
    std::atomic<int> slot { -1 };
    std::atomic<juce::uint32> lastAudio { 0 };

    double sampleRate = 44100.0;
    std::array<std::array<juce::dsp::IIR::Filter<float>, numEqBands>, 2> filters;
    std::array<std::array<float, 3>, numEqBands> cache {};

    // Анализ спектра (после EQ)
    static constexpr int fftOrder = 11;
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int hopSize = fftSize / 2;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, fftSize> ring {};
    std::array<float, fftSize * 2> fftData {};
    int ringPos = 0, sinceLast = 0;
    std::array<float, ceq::numBands> smoothed {};
    std::array<std::atomic<float>, ceq::numBands> published;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ConflictEQProcessor)
};
