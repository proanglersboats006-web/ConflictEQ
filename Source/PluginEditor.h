#pragma once
#include "PluginProcessor.h"

class ConflictEQEditor : public juce::AudioProcessorEditor,
                         private juce::Timer
{
public:
    explicit ConflictEQEditor (ConflictEQProcessor&);
    ~ConflictEQEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void timerCallback() override;
    void fixMainConflict();
    void resetEq();
    void drawHelp (juce::Graphics&);
    void drawSpectrum (juce::Graphics&, const std::array<float, ceq::numBands>&, juce::Colour, bool isMine);

    float xForFreq (float f) const;
    float freqForX (float x) const;
    float yForGain (float g) const;
    float gainForY (float y) const;
    float yForSpec (float db) const;
    juce::Point<float> nodePos (int band) const;
    int nodeAt (juce::Point<float> p) const;

    float getParam (const juce::String& id) const;
    void setParam (const juce::String& id, float plainValue);
    void beginGesture (int band, bool begin);

    ConflictEQProcessor& proc;

    juce::TextEditor nameBox;
    juce::Label groupLabel, sensLabel;
    juce::ComboBox groupBox;
    juce::Slider sensSlider;
    juce::TextButton fixBtn, resetBtn, helpBtn;
    bool showHelp = false;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> groupAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sensAtt;

    juce::Rectangle<float> graph, footer;

    std::array<float, ceq::numBands> mine {};
    std::vector<ceq::Peer> peers;
    std::array<float, ceq::numBands> conflict {};
    juce::String statusText;
    int dragBand = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ConflictEQEditor)
};
