#include "PluginEditor.h"

namespace
{
constexpr float specMin = -100.0f;   // нижняя граница спектра на графике, дБ
constexpr float specMax = -10.0f;    // верхняя граница
constexpr float eqRange = 18.0f;     // диапазон усиления узлов, дБ

juce::Colour colourFor (int slot)
{
    return juce::Colour::fromHSV (std::fmod ((float) slot * 0.17f + 0.05f, 1.0f), 0.6f, 0.95f, 1.0f);
}
} // namespace

ConflictEQEditor::ConflictEQEditor (ConflictEQProcessor& p)
    : juce::AudioProcessorEditor (&p), proc (p)
{
    setSize (900, 520);

    nameBox.setText (proc.getInstanceName(), false);
    nameBox.setTextToShowWhenEmpty (RU ("Имя канала"), juce::Colours::grey);
    nameBox.onTextChange = [this]
    {
        proc.apvts.state.setProperty ("instName", nameBox.getText(), nullptr);
    };
    addAndMakeVisible (nameBox);

    groupLabel.setText (RU ("Группа"), juce::dontSendNotification);
    sensLabel.setText (RU ("Чувствит."), juce::dontSendNotification);
    addAndMakeVisible (groupLabel);
    addAndMakeVisible (sensLabel);

    groupBox.addItemList ({ "1", "2", "3", "4" }, 1);
    addAndMakeVisible (groupBox);
    groupAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "group", groupBox);

    sensSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    sensSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    addAndMakeVisible (sensSlider);
    sensAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "sens", sensSlider);

    fixBtn.setButtonText (RU ("Убрать главный конфликт"));
    fixBtn.onClick = [this] { fixMainConflict(); };
    addAndMakeVisible (fixBtn);

    resetBtn.setButtonText (RU ("Сброс EQ"));
    resetBtn.onClick = [this] { resetEq(); };
    addAndMakeVisible (resetBtn);

    helpBtn.setButtonText (RU ("Справка"));
    helpBtn.onClick = [this] { showHelp = ! showHelp; repaint(); };
    addAndMakeVisible (helpBtn);

    statusText = RU ("Поставь плагин на другие каналы в той же группе - конфликты появятся на графике. Подробнее: кнопка «Справка».");
    startTimerHz (30);
}

ConflictEQEditor::~ConflictEQEditor()
{
    stopTimer();
}

void ConflictEQEditor::resized()
{
    auto area = getLocalBounds().reduced (8);
    auto top = area.removeFromTop (28);

    nameBox.setBounds (top.removeFromLeft (130));        top.removeFromLeft (8);
    groupLabel.setBounds (top.removeFromLeft (50));
    groupBox.setBounds (top.removeFromLeft (60));        top.removeFromLeft (8);
    sensLabel.setBounds (top.removeFromLeft (80));
    sensSlider.setBounds (top.removeFromLeft (120));     top.removeFromLeft (8);
    fixBtn.setBounds (top.removeFromLeft (190));         top.removeFromLeft (8);
    resetBtn.setBounds (top.removeFromLeft (80));        top.removeFromLeft (8);
    helpBtn.setBounds (top.removeFromLeft (80));

    area.removeFromTop (6);
    footer = area.removeFromBottom (40).toFloat();
    graph = area.toFloat();
}

// ---------- геометрия ----------

float ConflictEQEditor::xForFreq (float f) const
{
    return graph.getX() + graph.getWidth() * std::log (f / 20.0f) / std::log (1000.0f);
}

float ConflictEQEditor::freqForX (float x) const
{
    return 20.0f * std::pow (1000.0f, (x - graph.getX()) / graph.getWidth());
}

float ConflictEQEditor::yForGain (float g) const
{
    return graph.getCentreY() - g / eqRange * graph.getHeight() * 0.5f;
}

float ConflictEQEditor::gainForY (float y) const
{
    return (graph.getCentreY() - y) / (graph.getHeight() * 0.5f) * eqRange;
}

float ConflictEQEditor::yForSpec (float db) const
{
    const float t = juce::jlimit (0.0f, 1.0f, (db - specMin) / (specMax - specMin));
    return graph.getBottom() - t * graph.getHeight();
}

juce::Point<float> ConflictEQEditor::nodePos (int band) const
{
    const auto n = juce::String (band + 1);
    return { xForFreq (getParam ("f" + n)), yForGain (getParam ("g" + n)) };
}

int ConflictEQEditor::nodeAt (juce::Point<float> p) const
{
    int best = -1;
    float bestDist = 14.0f;
    for (int b = 0; b < ConflictEQProcessor::numEqBands; ++b)
    {
        const float d = nodePos (b).getDistanceFrom (p);
        if (d < bestDist) { bestDist = d; best = b; }
    }
    return best;
}

// ---------- параметры ----------

float ConflictEQEditor::getParam (const juce::String& id) const
{
    return proc.apvts.getRawParameterValue (id)->load();
}

void ConflictEQEditor::setParam (const juce::String& id, float plainValue)
{
    if (auto* p = proc.apvts.getParameter (id))
        p->setValueNotifyingHost (p->convertTo0to1 (plainValue));
}

void ConflictEQEditor::beginGesture (int band, bool begin)
{
    const auto n = juce::String (band + 1);
    for (auto id : { "f" + n, "g" + n })
    {
        if (auto* p = proc.apvts.getParameter (id))
        {
            if (begin) p->beginChangeGesture();
            else       p->endChangeGesture();
        }
    }
}

// ---------- расчёт конфликтов ----------

void ConflictEQEditor::timerCallback()
{
    mine = proc.getMyBands();
    peers = proc.getPeers();

    const float T = getParam ("sens");   // насколько близко к своему пику считаем «громко», дБ

    auto relative = [] (const std::array<float, ceq::numBands>& a, std::array<float, ceq::numBands>& rel)
    {
        const float peak = *std::max_element (a.begin(), a.end());
        const bool silent = peak < -100.0f;
        for (size_t i = 0; i < a.size(); ++i)
            rel[i] = silent ? -1000.0f : a[i] - peak;
    };

    std::array<float, ceq::numBands> relMine {}, relPeer {}, raw {};
    relative (mine, relMine);

    for (auto& p : peers)
    {
        relative (p.bands, relPeer);
        for (size_t i = 0; i < raw.size(); ++i)
        {
            const float weaker = juce::jmin (relMine[i], relPeer[i]);
            const float s = juce::jlimit (0.0f, 1.0f, (weaker + T) / T);
            raw[i] = juce::jmax (raw[i], s);
        }
    }

    // лёгкое сглаживание по соседним полосам и во времени
    for (size_t i = 0; i < raw.size(); ++i)
    {
        const float l = raw[i > 0 ? i - 1 : i];
        const float r = raw[i + 1 < raw.size() ? i + 1 : i];
        const float blurred = 0.25f * l + 0.5f * raw[i] + 0.25f * r;
        conflict[i] = conflict[i] * 0.7f + blurred * 0.3f;
    }

    repaint();
}

void ConflictEQEditor::fixMainConflict()
{
    int best = -1;
    float bestStrength = 0.15f;
    for (int i = 0; i < ceq::numBands; ++i)
        if (conflict[(size_t) i] > bestStrength) { bestStrength = conflict[(size_t) i]; best = i; }

    if (best < 0)
    {
        statusText = RU ("Заметных конфликтов сейчас нет.");
        return;
    }

    const float f = std::sqrt (ceq::bandFreq ((float) best) * ceq::bandFreq ((float) best + 1.0f));

    // выбираем среднюю полосу (2..5): свободную, а если свободных нет — ближайшую по частоте
    int target = -1;
    for (int b = 1; b <= 4; ++b)
        if (std::abs (getParam ("g" + juce::String (b + 1))) < 0.05f) { target = b; break; }

    bool fresh = target >= 0;
    if (target < 0)
    {
        float bestDist = 1.0e9f;
        for (int b = 1; b <= 4; ++b)
        {
            const float d = std::abs (std::log2 (f / getParam ("f" + juce::String (b + 1))));
            if (d < bestDist) { bestDist = d; target = b; }
        }
    }

    const auto n = juce::String (target + 1);
    if (fresh)
    {
        setParam ("f" + n, f);
        setParam ("q" + n, 2.0f);
        setParam ("g" + n, -3.0f);
        statusText = RU ("Срез -3 дБ около ") + juce::String ((int) f) + RU (" Гц (полоса ") + n
                     + RU ("). Подстрой вручную: потяни узел или покрути колёсико для Q.");
    }
    else
    {
        const float g = juce::jmax (-eqRange, getParam ("g" + n) - 1.5f);
        setParam ("g" + n, g);
        statusText = RU ("Полоса ") + n + RU (" углублена до ") + juce::String (g, 1) + RU (" дБ.");
    }
}

void ConflictEQEditor::resetEq()
{
    const float defF[6] = { 80.f, 250.f, 800.f, 2500.f, 6000.f, 12000.f };
    for (int b = 0; b < ConflictEQProcessor::numEqBands; ++b)
    {
        const auto n = juce::String (b + 1);
        setParam ("f" + n, defF[b]);
        setParam ("g" + n, 0.0f);
        setParam ("q" + n, (b == 0 || b == 5) ? 0.7f : 1.0f);
    }
    statusText = RU ("EQ сброшен.");
}

// ---------- мышь ----------

void ConflictEQEditor::mouseDown (const juce::MouseEvent& e)
{
    if (showHelp)
    {
        showHelp = false;
        dragBand = -1;
        repaint();
        return;
    }

    dragBand = nodeAt (e.position);
    if (dragBand >= 0)
        beginGesture (dragBand, true);
}

void ConflictEQEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (dragBand < 0)
        return;

    const auto n = juce::String (dragBand + 1);
    const float f = juce::jlimit (20.0f, 20000.0f, freqForX (e.position.x));
    const float g = juce::jlimit (-eqRange, eqRange, gainForY (e.position.y));
    setParam ("f" + n, f);
    setParam ("g" + n, g);
}

void ConflictEQEditor::mouseUp (const juce::MouseEvent&)
{
    if (dragBand >= 0)
        beginGesture (dragBand, false);
    dragBand = -1;
}

void ConflictEQEditor::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int b = nodeAt (e.position);
    if (b >= 0)
        setParam ("g" + juce::String (b + 1), 0.0f);
}

void ConflictEQEditor::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const int b = nodeAt (e.position);
    if (b < 0)
        return;

    const auto id = "q" + juce::String (b + 1);
    setParam (id, juce::jlimit (0.3f, 10.0f, getParam (id) * std::exp (w.deltaY * 1.5f)));
}

// ---------- отрисовка ----------

void ConflictEQEditor::drawSpectrum (juce::Graphics& g, const std::array<float, ceq::numBands>& bands,
                                     juce::Colour colour, bool isMine)
{
    juce::Path line;
    for (int i = 0; i < ceq::numBands; ++i)
    {
        const float fc = std::sqrt (ceq::bandFreq ((float) i) * ceq::bandFreq ((float) i + 1.0f));
        const float x = xForFreq (fc);
        const float y = yForSpec (bands[(size_t) i]);
        if (i == 0) line.startNewSubPath (x, y);
        else        line.lineTo (x, y);
    }

    juce::Path fill (line);
    fill.lineTo (graph.getRight(), graph.getBottom());
    fill.lineTo (graph.getX(), graph.getBottom());
    fill.closeSubPath();

    g.setColour (colour.withAlpha (isMine ? 0.22f : 0.10f));
    g.fillPath (fill);
    g.setColour (colour.withAlpha (isMine ? 0.95f : 0.8f));
    g.strokePath (line, juce::PathStrokeType (isMine ? 2.0f : 1.4f));
}

void ConflictEQEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff15181d));
    g.setColour (juce::Colour (0xff1d2128));
    g.fillRect (graph);

    // зоны конфликтов
    for (int i = 0; i < ceq::numBands; ++i)
    {
        const float s = conflict[(size_t) i];
        if (s < 0.03f)
            continue;
        const float x0 = xForFreq (ceq::bandFreq ((float) i));
        const float x1 = xForFreq (ceq::bandFreq ((float) i + 1.0f));
        g.setColour (juce::Colours::red.withAlpha (s * 0.55f));
        g.fillRect (x0, graph.getY(), x1 - x0 + 0.6f, graph.getHeight());
    }

    // сетка по частоте
    g.setFont (11.0f);
    for (float f : { 30.f, 50.f, 100.f, 200.f, 500.f, 1000.f, 2000.f, 5000.f, 10000.f })
    {
        const float x = xForFreq (f);
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawVerticalLine (juce::roundToInt (x), graph.getY(), graph.getBottom());
        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.drawText (f >= 1000.f ? juce::String (f / 1000.f, f == 1000.f || f == 2000.f || f == 5000.f || f == 10000.f ? 0 : 1) + "k"
                                : juce::String ((int) f),
                    juce::Rectangle<float> (x - 20.0f, footer.getY(), 40.0f, 14.0f), juce::Justification::centred);
    }
    g.setColour (juce::Colours::white.withAlpha (0.15f));
    g.drawHorizontalLine (juce::roundToInt (yForGain (0.0f)), graph.getX(), graph.getRight());

    // спектры других каналов и свой
    for (auto& p : peers)
        drawSpectrum (g, p.bands, colourFor (p.slot), false);
    drawSpectrum (g, mine, juce::Colour (0xff4fc3f7), true);

    // кривая EQ
    {
        const double sr = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 44100.0;
        juce::ReferenceCountedArray<juce::dsp::IIR::Coefficients<float>> coeffs;
        for (int b = 0; b < ConflictEQProcessor::numEqBands; ++b)
        {
            const auto n = juce::String (b + 1);
            coeffs.add (ConflictEQProcessor::makeCoeffs (b, sr, getParam ("f" + n), getParam ("g" + n), getParam ("q" + n)));
        }

        juce::Path eq;
        bool first = true;
        for (float x = graph.getX(); x <= graph.getRight(); x += 3.0f)
        {
            const float f = freqForX (x);
            double mag = 1.0;
            for (auto* c : coeffs)
                mag *= c->getMagnitudeForFrequency ((double) f, sr);
            const float db = juce::jlimit (-eqRange, eqRange, juce::Decibels::gainToDecibels ((float) mag));
            const float y = yForGain (db);
            if (first) { eq.startNewSubPath (x, y); first = false; }
            else       eq.lineTo (x, y);
        }
        g.setColour (juce::Colour (0xffffb74d));
        g.strokePath (eq, juce::PathStrokeType (2.0f));
    }

    // узлы
    for (int b = 0; b < ConflictEQProcessor::numEqBands; ++b)
    {
        const auto p = nodePos (b);
        const bool active = std::abs (getParam ("g" + juce::String (b + 1))) > 0.05f;
        g.setColour (juce::Colour (0xffffb74d).withAlpha (active || b == dragBand ? 1.0f : 0.55f));
        g.fillEllipse (p.x - 8.0f, p.y - 8.0f, 16.0f, 16.0f);
        g.setColour (juce::Colours::black);
        g.setFont (11.0f);
        g.drawText (juce::String (b + 1), juce::Rectangle<float> (p.x - 8.0f, p.y - 8.0f, 16.0f, 16.0f),
                    juce::Justification::centred);
    }

    // легенда: свой канал + другие
    {
        float y = graph.getY() + 6.0f;
        auto row = [&] (juce::Colour c, const juce::String& text)
        {
            g.setColour (c);
            g.fillRect (graph.getRight() - 170.0f, y + 3.0f, 10.0f, 10.0f);
            g.setColour (juce::Colours::white.withAlpha (0.85f));
            g.setFont (12.0f);
            g.drawText (text, juce::Rectangle<float> (graph.getRight() - 155.0f, y, 150.0f, 16.0f),
                        juce::Justification::centredLeft);
            y += 17.0f;
        };
        row (juce::Colour (0xff4fc3f7), nameBox.getText().isEmpty() ? RU ("Этот канал") : nameBox.getText());
        for (auto& p : peers)
            row (colourFor (p.slot), p.name.isEmpty() ? RU ("Канал") : p.name);
    }

    // подвал: статус
    g.setColour (juce::Colours::white.withAlpha (0.7f));
    g.setFont (13.0f);
    g.drawFittedText (statusText, footer.withTrimmedTop (16.0f).toNearestInt(), juce::Justification::centredLeft, 2);

    if (showHelp)
        drawHelp (g);
}

void ConflictEQEditor::drawHelp (juce::Graphics& g)
{
    auto area = getLocalBounds().withTrimmedTop (44).reduced (8).toFloat();
    g.setColour (juce::Colour (0xf2101318));
    g.fillRoundedRectangle (area, 8.0f);
    g.setColour (juce::Colours::white.withAlpha (0.25f));
    g.drawRoundedRectangle (area, 8.0f, 1.0f);

    struct Line { bool heading; const char* text; };
    static const Line lines[] = {
        { true,  "Как пользоваться Conflict EQ" },
        { false, "1. Поставь плагин на каналы, которые нужно сравнить (вокал, гитара), и дай им имена." },
        { false, "2. Эти каналы должны быть в одной «Группе» (1-4). Каналы из других групп не учитываются." },
        { false, "3. Включи воспроизведение: голубая кривая - этот канал, цветные - остальные каналы группы." },
        { true,  "Что значит красный цвет" },
        { false, "Красные зоны - частоты, где оба канала громкие одновременно, и они мешают друг другу." },
        { false, "Чем краснее, тем сильнее конфликт. «Чувствит.» вправо - красных зон больше, влево - меньше." },
        { true,  "Как убрать конфликт" },
        { false, "- «Убрать главный конфликт» ставит срез -3 дБ на самой красной частоте." },
        { false, "  Нажми ещё раз - срез станет глубже на 1,5 дБ." },
        { false, "- Или правь вручную: тяни оранжевый узел (влево-вправо - частота, вверх-вниз - усиление)." },
        { false, "- Колёсико мыши над узлом - ширина полосы (Q). Двойной клик по узлу - обнулить его." },
        { false, "- «Сброс EQ» возвращает все узлы в исходное положение." },
        { true,  "Советы" },
        { false, "- Режь на менее важном канале: обычно гитару под вокалом, а не наоборот." },
        { false, "- Небольшие срезы (2-4 дБ) звучат естественнее, чем глубокие." },
        { false, "- Спектр считается после EQ: красная зона исчезает, когда срез сработал." },
        { false, "- Других каналов нет на графике? Проверь группу и что на них идёт звук." },
        { false, "- Имя, группа и все настройки EQ сохраняются вместе с проектом." },
    };

    float y = area.getY() + 14.0f;
    for (auto& l : lines)
    {
        if (l.heading)
        {
            y += 6.0f;
            g.setFont (15.0f);
            g.setFont (g.getCurrentFont().boldened());
            g.setColour (juce::Colour (0xffffb74d));
        }
        else
        {
            g.setFont (13.5f);
            g.setColour (juce::Colours::white.withAlpha (0.88f));
        }
        g.drawText (RU (l.text), juce::Rectangle<float> (area.getX() + 16.0f, y, area.getWidth() - 32.0f, 18.0f),
                    juce::Justification::centredLeft);
        y += l.heading ? 22.0f : 19.0f;
    }

    g.setFont (12.0f);
    g.setColour (juce::Colours::white.withAlpha (0.5f));
    g.drawText (RU ("Нажми в любом месте, чтобы закрыть справку."),
                juce::Rectangle<float> (area.getX() + 16.0f, area.getBottom() - 24.0f, area.getWidth() - 32.0f, 18.0f),
                juce::Justification::centredLeft);
}
