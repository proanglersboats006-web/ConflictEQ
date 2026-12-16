#include "PluginProcessor.h"
#include "PluginEditor.h"

using Coeffs = juce::dsp::IIR::Coefficients<float>;

static juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    const float defF[6] = { 80.f, 250.f, 800.f, 2500.f, 6000.f, 12000.f };

    NormalisableRange<float> freqRange (
        20.f, 20000.f,
        [] (float s, float e, float v) { return s * std::pow (e / s, v); },
        [] (float s, float e, float v) { return std::log (v / s) / std::log (e / s); },
        [] (float s, float e, float v) { return juce::jlimit (s, e, v); });

    for (int i = 0; i < 6; ++i)
    {
        auto n = String (i + 1);
        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "f" + n, 1 }, "Freq " + n, freqRange, defF[i]));
        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "g" + n, 1 }, "Gain " + n,
                                                           NormalisableRange<float> (-18.f, 18.f, 0.1f), 0.f));
        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "q" + n, 1 }, "Q " + n,
                                                           NormalisableRange<float> (0.3f, 10.f, 0.01f, 0.4f),
                                                           (i == 0 || i == 5) ? 0.7f : 1.f));
    }

    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "group", 1 }, "Group",
                                                        StringArray { "1", "2", "3", "4" }, 0));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "sens", 1 }, "Sensitivity",
                                                       NormalisableRange<float> (6.f, 30.f, 0.5f), 15.f));
    return layout;
}

ConflictEQProcessor::ConflictEQProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    for (int i = 0; i < numEqBands; ++i)
    {
        auto n = juce::String (i + 1);
        rawF[(size_t) i] = apvts.getRawParameterValue ("f" + n);
        rawG[(size_t) i] = apvts.getRawParameterValue ("g" + n);
        rawQ[(size_t) i] = apvts.getRawParameterValue ("q" + n);
    }
    rawGroup = apvts.getRawParameterValue ("group");

    for (auto& b : published) b = ceq::floorDb;
    smoothed.fill (ceq::floorDb);

    instanceId = (juce::uint32) juce::Random::getSystemRandom().nextInt() | 1u;
    startTimerHz (30);
}

ConflictEQProcessor::~ConflictEQProcessor()
{
    stopTimer();
    bus->release (slot.load(), instanceId);
}

juce::String ConflictEQProcessor::getInstanceName() const
{
    return apvts.state.getProperty ("instName", RU ("Канал")).toString();
}

int ConflictEQProcessor::getGroup() const
{
    return (int) rawGroup->load();
}

std::array<float, ceq::numBands> ConflictEQProcessor::getMyBands() const
{
    std::array<float, ceq::numBands> out {};
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = published[i].load();
    return out;
}

std::vector<ceq::Peer> ConflictEQProcessor::getPeers() const
{
    return bus->getPeers (slot.load(), getGroup());
}

Coeffs::Ptr ConflictEQProcessor::makeCoeffs (int band, double sr, float f, float gainDb, float q)
{
    f = juce::jlimit (20.0f, (float) (sr * 0.45), f);
    const float gain = juce::Decibels::decibelsToGain (gainDb);

    if (band == 0)               return Coeffs::makeLowShelf (sr, f, q, gain);
    if (band == numEqBands - 1)  return Coeffs::makeHighShelf (sr, f, q, gain);
    return Coeffs::makePeakFilter (sr, f, q, gain);
}

void ConflictEQProcessor::prepareToPlay (double sr, int)
{
    sampleRate = sr;
    for (auto& ch : filters)
        for (auto& f : ch)
            f.reset();

    ring.fill (0.0f);
    ringPos = sinceLast = 0;
    updateFilters (true);
}

bool ConflictEQProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo())
           && out == layouts.getMainInputChannelSet();
}

void ConflictEQProcessor::updateFilters (bool force)
{
    for (size_t b = 0; b < (size_t) numEqBands; ++b)
    {
        const std::array<float, 3> now { rawF[b]->load(), rawG[b]->load(), rawQ[b]->load() };

        if (! force && now == cache[b])
            continue;

        cache[b] = now;
        auto c = makeCoeffs ((int) b, sampleRate, now[0], now[1], now[2]);
        for (auto& ch : filters)
            ch[b].coefficients = c;
    }
}

void ConflictEQProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    updateFilters (false);

    const int nCh = juce::jmin (2, buffer.getNumChannels());
    const int n = buffer.getNumSamples();

    for (int ch = 0; ch < nCh; ++ch)
    {
        auto* d = buffer.getWritePointer (ch);
        for (int i = 0; i < n; ++i)
        {
            float s = d[i];
            for (size_t b = 0; b < (size_t) numEqBands; ++b)
                s = filters[(size_t) ch][b].processSample (s);
            d[i] = s;
        }
    }

    if (nCh > 0)
    {
        for (int i = 0; i < n; ++i)
        {
            float m = 0.0f;
            for (int ch = 0; ch < nCh; ++ch)
                m += buffer.getSample (ch, i);
            pushSample (m / (float) nCh);
        }
        lastAudio = juce::Time::getMillisecondCounter();
    }
}

void ConflictEQProcessor::pushSample (float s)
{
    ring[(size_t) ringPos] = s;
    ringPos = (ringPos + 1) % fftSize;

    if (++sinceLast >= hopSize)
    {
        sinceLast = 0;
        analyse();
    }
}

void ConflictEQProcessor::analyse()
{
    for (int i = 0; i < fftSize; ++i)
        fftData[(size_t) i] = ring[(size_t) ((ringPos + i) % fftSize)];
    std::fill (fftData.begin() + fftSize, fftData.end(), 0.0f);

    window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
    fft.performFrequencyOnlyForwardTransform (fftData.data());

    const float binHz = (float) sampleRate / (float) fftSize;
    const float norm = 4.0f / (float) fftSize;   // амплитуда с учётом окна Ханна

    for (int b = 0; b < ceq::numBands; ++b)
    {
        const float lo = ceq::bandFreq ((float) b);
        const float hi = ceq::bandFreq ((float) b + 1.0f);
        const float fc = std::sqrt (lo * hi);

        int i0 = juce::jlimit (1, fftSize / 2 - 1, (int) std::floor (lo / binHz));
        int i1 = juce::jlimit (i0 + 1, fftSize / 2, (int) std::ceil (hi / binHz));

        float mag;
        if (i1 - i0 <= 2)
        {
            // низкие полосы уже, чем один бин: интерполяция
            const float pos = fc / binHz;
            const int k = juce::jlimit (1, fftSize / 2 - 1, (int) pos);
            const float fr = juce::jlimit (0.0f, 1.0f, pos - (float) k);
            mag = fftData[(size_t) k] * (1.0f - fr) + fftData[(size_t) k + 1] * fr;
        }
        else
        {
            double sum = 0.0;
            for (int i = i0; i < i1; ++i)
                sum += (double) fftData[(size_t) i] * fftData[(size_t) i];
            mag = (float) std::sqrt (sum / (double) (i1 - i0));
        }

        // +4.5 дБ/окт: компенсация наклона, чтобы спектр музыки выглядел ровнее
        float db = 20.0f * std::log10 (mag * norm + 1.0e-9f) + 4.5f * std::log2 (fc / 1000.0f);
        db = juce::jmax (ceq::floorDb, db);

        float& s = smoothed[(size_t) b];
        s += (db - s) * (db > s ? 0.6f : 0.2f);
        published[(size_t) b].store (s);
    }
}

void ConflictEQProcessor::timerCallback()
{
    if (! bus->isValid())
        return;

    if (slot.load() < 0 || ! bus->ownedBy (slot.load(), instanceId))
        slot = bus->claimSlot (instanceId);

    const int s = slot.load();
    if (s < 0)
        return;

    const bool alive = (juce::Time::getMillisecondCounter() - lastAudio.load()) < 600;

    std::array<float, ceq::numBands> b {};
    for (size_t i = 0; i < b.size(); ++i)
        b[i] = alive ? published[i].load() : ceq::floorDb;

    bus->publish (s, getInstanceName(), getGroup(), b);
}

juce::AudioProcessorEditor* ConflictEQProcessor::createEditor()
{
    return new ConflictEQEditor (*this);
}

void ConflictEQProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void ConflictEQProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ConflictEQProcessor();
}
