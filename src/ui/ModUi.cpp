#include "ui/ModUi.h"

#include "state/NumberText.h"

namespace polybrisk::ui
{

namespace
{
namespace ids = polybrisk::params::id;

float raw (juce::AudioProcessorValueTreeState& apvts, const char* parameterId)
{
    const auto* value = apvts.getRawParameterValue (parameterId);
    return value != nullptr ? value->load() : 0.0f;
}

bool isOn (juce::AudioProcessorValueTreeState& apvts, const char* parameterId) { return raw (apvts, parameterId) >= 0.5f; }

juce::String valueText (juce::AudioProcessorValueTreeState& apvts, const char* parameterId)
{
    const auto* definition = params::find (parameterId);
    return definition != nullptr ? formatParameterValue (*definition, static_cast<double> (raw (apvts, parameterId))) : juce::String();
}

constexpr int pulseWave = 2, noiseWave = 6;     // osc.*.wave の選択肢の番号 (Saw / SuperSAW / Pulse / Square / Triangle / Sine / Noise)

/** FX の行き先が属するモジュールの Power のパラメーター (FX でなければ nullptr)。 */
const char* fxPowerFor (mod::Dest dest, const char*& moduleName)
{
    // 行き先の ID の先頭 ("fx.drive." など) でモジュールを決める
    struct Module { const char* prefix; const char* name; const char* power; };
    constexpr Module modules[] = { { "fx.drive.", "Drive", ids::driveEnabled },   { "fx.phaser.", "Phaser", ids::phaserEnabled },
                                   { "fx.chorus.", "Chorus", ids::chorusEnabled }, { "fx.eq.", "EQ", ids::eqEnabled },
                                   { "fx.imager.", "Imager", ids::imagerEnabled }, { "fx.delay.", "Delay", ids::delayEnabled },
                                   { "fx.reverb.", "Reverb", ids::reverbEnabled } };
    const juce::String destId = mod::info (dest).id;

    for (const auto& module : modules)
    {
        if (destId.startsWith (module.prefix))
        {
            moduleName = module.name;
            return module.power;
        }
    }

    return nullptr;
}

void styleSmallButton (juce::TextButton& button)
{
    button.setColour (juce::TextButton::buttonColourId, colours::panelLight);
    button.setColour (juce::TextButton::buttonOnColourId, colours::accent);
    button.setColour (juce::TextButton::textColourOffId, colours::textDim);
    button.setColour (juce::TextButton::textColourOnId, juce::Colours::white);
}
} // namespace

juce::String modRouteProblem (const mod::Route& route, juce::AudioProcessorValueTreeState& apvts)
{
    using mod::Dest;

    if (route.source == mod::Source::none)  return "Choose a source";
    if (route.dest == Dest::none)           return "Choose a destination";

    if (mod::isMacroSource (route.source) && mod::isMacroDest (route.dest))
        return "Macro to Macro would loop: not applied";

    if (! route.enabled)                    return "Off";
    if (! (route.amount < 0.0f) && ! (route.amount > 0.0f)) return "Amount is 0";

    const auto oscProblem = [&apvts] (const params::OscIds& osc, const char* name, bool needsPitch, bool needsPulse) -> juce::String
    {
        const int wave = juce::roundToInt (raw (apvts, osc.wave));

        if (! isOn (apvts, osc.enabled))        return juce::String (name) + " is off";
        if (needsPitch && wave == noiseWave)    return juce::String (name) + " is Noise: it has no pitch";
        if (needsPulse && wave != pulseWave)    return juce::String (name) + " is not a Pulse wave";
        return {};
    };

    const auto dest = route.dest;

    if (dest == Dest::oscAPitch)       return oscProblem (ids::oscA, "OSC A", true, false);
    if (dest == Dest::oscBPitch)       return oscProblem (ids::oscB, "OSC B", true, false);
    if (dest == Dest::oscAPulseWidth)  return oscProblem (ids::oscA, "OSC A", false, true);
    if (dest == Dest::oscBPulseWidth)  return oscProblem (ids::oscB, "OSC B", false, true);
    if (dest == Dest::oscALevel)       return oscProblem (ids::oscA, "OSC A", false, false);
    if (dest == Dest::oscBLevel)       return oscProblem (ids::oscB, "OSC B", false, false);

    if (dest == Dest::oscADetune || dest == Dest::oscBDetune)
    {
        const auto& osc = dest == Dest::oscADetune ? ids::oscA : ids::oscB;
        const char* name = dest == Dest::oscADetune ? "OSC A" : "OSC B";

        if (const auto problem = oscProblem (osc, name, true, false); problem.isNotEmpty())
            return problem;

        return juce::roundToInt (raw (apvts, osc.unisonVoices)) <= 1 ? juce::String (name) + " has 1 unison voice: no detune" : juce::String();
    }

    const char* moduleName = "";

    if (const char* power = fxPowerFor (route.dest, moduleName))
    {
        if (isOn (apvts, ids::fxBypass))    return "FX Bypass is on";
        if (! isOn (apvts, power))          return juce::String (moduleName) + " is off";
    }

    return {};
}

// ---------------------------------------------------------------------------
LfoDisplay::LfoDisplay (juce::AudioProcessorValueTreeState& apvts, const char* waveParameterId)
    : wave (apvts.getRawParameterValue (waveParameterId))
{
    setInterceptsMouseClicks (false, false);
}

void LfoDisplay::refresh (float live)
{
    const int current = wave != nullptr ? juce::roundToInt (wave->load()) : 0;

    if (current != shownWave || std::abs (live - shownLive) > 0.01f)
    {
        shownWave = current;
        shownLive = live;
        repaint();
    }
}

void LfoDisplay::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (colours::background);
    g.fillRoundedRectangle (bounds, 5.0f);
    g.setColour (colours::outline.withAlpha (0.7f));
    g.drawRoundedRectangle (bounds, 5.0f, 1.0f);

    auto plot = bounds.reduced (6.0f, 8.0f);
    const auto meter = plot.removeFromRight (5.0f);
    plot.removeFromRight (5.0f);
    const float midY = plot.getCentreY(), half = plot.getHeight() * 0.5f;

    g.setColour (colours::outline);
    g.drawHorizontalLine (juce::roundToInt (midY), plot.getX(), plot.getRight());

    // 形だけを描く (DSP の計算は呼ばない)。S&H は、決まった段の並び
    constexpr float held[] = { 0.55f, -0.35f, 0.9f, -0.75f, 0.2f, -0.1f, 0.7f, -0.6f };
    const auto valueAt = [this, &held] (float phase)
    {
        const float x = phase - std::floor (phase);

        switch (shownWave)
        {
            case 1:  return x < 0.25f ? 4.0f * x : (x < 0.75f ? 2.0f - 4.0f * x : 4.0f * x - 4.0f);     // Triangle
            case 2:  return 1.0f - 2.0f * x;                                                             // Saw
            case 3:  return x < 0.5f ? 1.0f : -1.0f;                                                     // Square
            case 4:  return held[static_cast<size_t> (std::floor (phase * 4.0f)) % std::size (held)];    // S&H
            default: return std::sin (juce::MathConstants<float>::twoPi * x);                            // Sine
        }
    };

    juce::Path shape;
    const int steps = juce::jmax (2, juce::roundToInt (plot.getWidth()));

    for (int i = 0; i <= steps; ++i)
    {
        const float phase = 2.0f * static_cast<float> (i) / static_cast<float> (steps) - (i == steps ? 1.0e-4f : 0.0f);
        const float x = plot.getX() + plot.getWidth() * static_cast<float> (i) / static_cast<float> (steps);
        const float y = midY - half * valueAt (phase);

        if (i == 0)
            shape.startNewSubPath (x, y);
        else
            shape.lineTo (x, y);
    }

    g.setColour (colours::cyan);
    g.strokePath (shape, juce::PathStrokeType (1.6f, juce::PathStrokeType::mitered));

    // 今の値
    g.setColour (colours::outline);
    g.fillRoundedRectangle (meter, 2.0f);
    const float liveY = midY - half * juce::jlimit (-1.0f, 1.0f, shownLive);
    g.setColour (colours::accentWarm);
    g.fillRoundedRectangle (juce::Rectangle<float> (meter.getX(), juce::jmin (midY, liveY), meter.getWidth(), juce::jmax (2.0f, std::abs (liveY - midY))), 2.0f);
}

// ---------------------------------------------------------------------------
ModSourceBar::Chip::Chip (ModSourceBar& o, mod::Source s) : owner (o), source (s)
{
    setTooltip (s == mod::Source::none ? juce::String ("Show every source's routes (Esc)")
                                       : juce::String (mod::info (s).name) + ": click to show and edit only its routes, drag to a knob to add a route, "
                                             "right-click for the destinations. The number is its routes: click it to list and edit them");
}

ModSourceBar::ModSourceBar (PolyBriskAudioProcessor& p) : processor (p), all (*this, mod::Source::none)
{
    addAndMakeVisible (all);

    for (int s = 1; s < mod::numSources; ++s)
    {
        chips.push_back (std::make_unique<Chip> (*this, static_cast<mod::Source> (s)));
        addAndMakeVisible (*chips.back());
    }
}

ModHost* ModSourceBar::findHost()
{
    for (auto* parent = getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
        if (auto* host = dynamic_cast<ModHost*> (parent))
            return host;

    return nullptr;
}

juce::Component* ModSourceBar::chipFor (mod::Source source)
{
    for (auto& chip : chips)
        if (chip->source == source)
            return chip.get();

    return nullptr;
}

void ModSourceBar::clickSource (mod::Source source)
{
    if (auto* host = findHost())
        host->modFocus().toggle (mod::info (source).id);     // 同じソースをもう一度: 解除
}

void ModSourceBar::clickAll()
{
    if (auto* host = findHost())
        host->modFocus().clear();
}

void ModSourceBar::clickBadge (mod::Source source)
{
    auto* chip = chipFor (source);

    if (chip != nullptr && routeCount (source) > 0)
        if (auto* host = findHost())
            host->showModSourceRoutes (source, *chip);
}

int ModSourceBar::routeCount (mod::Source source) const
{
    int count = 0;

    for (const auto& route : processor.getMetaState().getModRoutes())
        count += route.source == source ? 1 : 0;

    return count;
}

juce::Rectangle<int> ModSourceBar::badgeHitArea (mod::Source source)
{
    auto* chip = chipFor (source);
    return chip != nullptr ? kit::modChipBadge::hitArea (chip->getLocalBounds(), routeCount (source)) : juce::Rectangle<int>();
}

void ModSourceBar::setDragStatus (const juce::String& text)
{
    if (text != status)
    {
        status = text;
        repaint();
    }
}

void ModSourceBar::paintOverChildren (juce::Graphics& g)
{
    if (status.isEmpty())
        return;

    // ドラッグ中: チップの上に 1 行の文 (チップは、ドラッグが終わるまで使わない)
    const auto area = getLocalBounds().withTrimmedTop (1);
    g.setColour (colours::panel.withAlpha (0.94f));
    g.fillRect (area);
    g.setColour (status.startsWith ("Cannot") || status.startsWith ("All ") ? colours::accentWarm : colours::text);
    g.setFont (font (12.5f, true));
    g.drawFittedText (status, area.reduced (12, 0), juce::Justification::centredLeft, 1, 0.8f);
}

void ModSourceBar::paint (juce::Graphics& g)
{
    g.setColour (colours::panel);
    g.fillRect (getLocalBounds());
    g.setColour (colours::outline.withAlpha (0.6f));
    g.drawHorizontalLine (0, 0.0f, static_cast<float> (getWidth()));
}

void ModSourceBar::resized()
{
    auto area = getLocalBounds().reduced (4, 5);
    all.setBounds (area.removeFromLeft (34));
    area.removeFromLeft (4);
    const int gap = 4;
    const int width = (area.getWidth() - gap * (static_cast<int> (chips.size()) - 1)) / juce::jmax (1, static_cast<int> (chips.size()));

    for (auto& chip : chips)
    {
        chip->setBounds (area.removeFromLeft (width));
        area.removeFromLeft (gap);
    }
}

void ModSourceBar::refresh()
{
    const auto routes = processor.getMetaState().getModRoutes();

    for (auto& chip : chips)
    {
        bool used = false;
        int count = 0;      // 件数の印: このソースの全部のルート (Off も、どのタブの行き先も)

        for (const auto& route : routes)
        {
            used = used || (route.source == chip->source && mod::isEffective (route));
            count += route.source == chip->source ? 1 : 0;
        }

        // ソースの今の値 (オーディオスレッドが書いた値)。使われていないソースは 0
        const float live = used ? processor.getModSource (chip->source) : 0.0f;

        if (used != chip->used || count != chip->count || std::abs (live - chip->live) > 0.01f)
        {
            chip->used = used;
            chip->count = count;
            chip->live = live;
            chip->repaint();
        }
    }
}

juce::PopupMenu ModSourceBar::buildDestinationMenu (mod::Source source)
{
    juce::PopupMenu menu;
    auto& meta = processor.getMetaState();
    const bool full = static_cast<int> (meta.getModRoutes().size()) >= mod::maxRoutes;
    menu.addSectionHeader (juce::String (mod::info (source).name) + (full ? " (all 16 routes are in use)" : " to..."));

    juce::String group;
    juce::PopupMenu sub;

    const auto flush = [&]
    {
        if (group.isNotEmpty())
            menu.addSubMenu (group, sub, ! full);

        sub = {};
    };

    for (int d = 1; d < mod::numDests; ++d)
    {
        const auto& info = mod::dests[static_cast<size_t> (d)];

        if (group != info.group)
        {
            flush();
            group = info.group;
        }

        MetaState* const metaPointer = &meta;
        const auto dest = info.dest;
        sub.addItem (info.name, mod::canRoute (source, dest) && ! full, false, [metaPointer, source, dest] { addModRoute (*metaPointer, source, dest); });
    }

    flush();
    return menu;
}

void ModSourceBar::Chip::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    const bool over = isMouseOver();
    const auto* host = owner.findHost();

    if (source == mod::Source::none)
    {
        // ALL: ソースを選んでいないとき (全部のソースのルートを見せている) に点く
        const bool on = host == nullptr || ! host->modFocus().active();
        g.setColour (on ? colours::cyan.withAlpha (0.30f) : colours::panelLight);
        g.fillRoundedRectangle (bounds, 5.0f);
        g.setColour (on ? colours::cyan : colours::outline.brighter (over ? 0.5f : 0.1f));
        g.drawRoundedRectangle (bounds, 5.0f, 1.0f);
        g.setColour (on ? colours::text : colours::textDim);
        g.setFont (font (10.5f, true));
        g.drawText ("ALL", getLocalBounds(), juce::Justification::centred);
        return;
    }

    // 選んだソース (フォーカス): 濃く塗り、太い枠
    const bool selected = host != nullptr && host->modFocus().isSource (mod::info (source).id);
    g.setColour (selected ? colours::cyan.withAlpha (0.42f) : (used ? colours::cyan.withAlpha (0.16f) : colours::panelLight));
    g.fillRoundedRectangle (bounds, 5.0f);
    g.setColour (selected ? colours::text : (used ? colours::cyan.withAlpha (over ? 1.0f : 0.75f) : colours::outline.brighter (over ? 0.5f : 0.1f)));
    g.drawRoundedRectangle (selected ? bounds.reduced (0.5f) : bounds, 5.0f, selected ? 2.0f : 1.0f);

    // 件数の印があるチップは、名前を印の左に寄せる (重ねない)
    const auto badge = kit::modChipBadge::bounds (getLocalBounds(), count);
    auto nameArea = getLocalBounds().reduced (3, 0).withTrimmedBottom (3);

    if (! badge.isEmpty())
        nameArea = nameArea.withRight (juce::roundToInt (badge.getX()) - 1);

    g.setColour (used || selected ? colours::text : colours::textDim);
    g.setFont (font (10.5f, used || selected));
    g.drawFittedText (mod::info (source).name, nameArea, juce::Justification::centred, 1, 0.7f);

    // 今の値: 下端の細い棒 (両極のソースは中央から)
    if (used)
    {
        const auto track = bounds.reduced (5.0f, 0.0f).removeFromBottom (4.0f).translated (0.0f, -1.5f);
        const bool bipolar = mod::info (source).bipolar;
        const float value = juce::jlimit (bipolar ? -1.0f : 0.0f, 1.0f, live);
        const float from = bipolar ? track.getCentreX() : track.getX();
        const float to = bipolar ? track.getCentreX() + value * track.getWidth() * 0.5f : track.getX() + value * track.getWidth();
        g.setColour (colours::accentWarm);
        g.fillRect (juce::Rectangle<float> (juce::jmin (from, to), track.getY(), juce::jmax (1.5f, std::abs (to - from)), 2.0f));
    }

    // 件数の印 (シリーズ共通の部品): 全部のルートが Off なら薄い色
    if (count > 0)
        kit::modChipBadge::paint (g, getLocalBounds(), count, used ? colours::cyan : colours::cyan.withMultipliedSaturation (0.45f).darker (0.25f),
                                  kit::themeOf (*this), overBadge, badgePress);
}

void ModSourceBar::Chip::mouseMove (const juce::MouseEvent& e)
{
    const bool over = kit::modChipBadge::hit (getLocalBounds(), count, e.getPosition());

    if (over != overBadge)
    {
        overBadge = over;
        repaint();
    }
}

void ModSourceBar::Chip::mouseDown (const juce::MouseEvent& e)
{
    menuClick = e.mods.isPopupMenu();
    badgePress = ! menuClick && kit::modChipBadge::hit (getLocalBounds(), count, e.getPosition());

    if (badgePress)
        repaint();
}

void ModSourceBar::Chip::mouseDrag (const juce::MouseEvent& e)
{
    if (source == mod::Source::none || menuClick || dragging || e.getDistanceFromDragStart() < 5)
        return;

    if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this))
    {
        dragging = true;
        container->startDragging (kit::modSourceDrag::description (modSourceDragPrefix, mod::info (source).id), this);
    }
}

void ModSourceBar::Chip::mouseUp (const juce::MouseEvent& e)
{
    const bool onBadge = std::exchange (badgePress, false);

    if (onBadge)
        repaint();

    if (std::exchange (dragging, false) || ! e.mouseWasClicked())
        return;                                  // 印の上で押してから動かした: 一覧は出さない (ドラッグ)

    if (source == mod::Source::none)
        owner.clickAll();
    else if (menuClick)
        owner.showDestinationMenu (*this);       // 右クリック: 行き先のメニュー
    else if (onBadge && kit::modChipBadge::isClick (e) && kit::modChipBadge::hit (getLocalBounds(), count, e.getPosition()))
        owner.clickBadge (source);               // 件数の印: このソースのルートの一覧
    else
        owner.clickSource (source);              // クリック: このソースを選ぶ・解除する
}

void ModSourceBar::showDestinationMenu (Chip& chip)
{
    // エディター (ModHost) があれば、そこからメニューを出す (テストで差し替えられる)
    if (auto* host = findHost())
        host->presentModMenu (buildDestinationMenu (chip.source), chip);
    else
        buildDestinationMenu (chip.source).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&chip));
}

// ---------------------------------------------------------------------------
ModMatrixEditor::ModMatrixEditor (PolyBriskAudioProcessor& p) : processor (p)
{
    for (int i = 0; i < mod::maxRoutes; ++i)
    {
        rows[static_cast<size_t> (i)] = std::make_unique<Row>();
        auto& r = *rows[static_cast<size_t> (i)];

        for (int s = 0; s < mod::numSources; ++s)
            r.source.addItem (s == 0 ? "-" : mod::sources[static_cast<size_t> (s)].name, s + 1);

        juce::String group;
        r.dest.addItem ("-", 1);

        for (int d = 1; d < mod::numDests; ++d)
        {
            const auto& info = mod::dests[static_cast<size_t> (d)];

            if (group != info.group)
            {
                group = info.group;
                r.dest.addSectionHeading (group);
            }

            r.dest.addItem (info.name, d + 1);
        }

        r.on.setClickingTogglesState (true);
        r.on.setTooltip ("Turn this route on or off");
        r.polarity.setTooltip ("Polarity: Uni = 0..1, Bi = -1..+1");
        r.remove.setTooltip ("Remove this route");
        styleSmallButton (r.on);
        styleSmallButton (r.polarity);
        styleSmallButton (r.remove);

        r.amount.setSliderStyle (juce::Slider::LinearHorizontal);
        r.amount.setTextBoxStyle (juce::Slider::TextBoxRight, false, 60, 20);
        r.amount.setRange (-100.0, 100.0, 0.1);
        r.amount.setNumDecimalPlacesToDisplay (1);
        r.amount.setTextValueSuffix (" %");

        // 数値として読めない入力 ("abc"、"12abc"、空欄) では、量を動かさない (ほかの入力欄と同じ。LEGACY-004)
        r.amount.valueFromTextFunction = [&slider = r.amount] (const juce::String& typed)
        {
            const auto value = polybrisk::text::parseValueText (typed.toStdString(), "%");
            return value.has_value() ? *value : slider.getValue();
        };
        r.amount.setDoubleClickReturnValue (true, 0.0);
        r.amount.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        r.amount.onReset = [&r] { r.amount.setValue (0.0, juce::sendNotificationSync); };

        r.note.setFont (font (11.0f));
        r.note.setMinimumHorizontalScale (0.7f);
        r.note.setInterceptsMouseClicks (false, false);

        const auto commitRow = [this, i] { commit (i); };
        r.on.onClick = commitRow;
        r.source.onChange = commitRow;
        r.dest.onChange = commitRow;
        r.amount.onValueChange = commitRow;
        r.polarity.onClick = [this, i]
        {
            auto& row = *rows[static_cast<size_t> (i)];
            row.polarity.setButtonText (row.polarity.getButtonText() == "Bi" ? "Uni" : "Bi");
            commit (i);
        };
        r.remove.onClick = [this, i] { processor.getMetaState().removeModRoute (i); };

        for (auto* c : std::initializer_list<juce::Component*> { &r.on, &r.source, &r.dest, &r.amount, &r.polarity, &r.remove, &r.note })
            addChildComponent (c);
    }

    add.onClick = [this] { processor.getMetaState().addModRoute ({}); };
    clear.onClick = [this] { processor.getMetaState().clearModRoutes(); };
    clear.setTooltip ("Remove every route");
    count.setFont (font (11.0f));
    count.setColour (juce::Label::textColourId, colours::textDim);
    count.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (add);
    addAndMakeVisible (clear);
    addAndMakeVisible (count);

    processor.getMetaState().addChangeListener (this);
    sync();
}

ModMatrixEditor::~ModMatrixEditor()
{
    processor.getMetaState().removeChangeListener (this);
}

void ModMatrixEditor::commit (int index)
{
    if (syncing)
        return;

    auto& r = *rows[static_cast<size_t> (index)];
    mod::Route route;
    route.source = static_cast<mod::Source> (juce::jlimit (0, mod::numSources - 1, r.source.getSelectedId() - 1));
    route.dest = static_cast<mod::Dest> (juce::jlimit (0, mod::numDests - 1, r.dest.getSelectedId() - 1));
    route.amount = static_cast<float> (r.amount.getValue() * 0.01);
    route.bipolar = r.polarity.getButtonText() == "Bi";
    route.enabled = r.on.getToggleState();

    // ソースを選び直したら、Polarity をそのソースの自然な範囲にする (まだ選んでいなかった行だけ)
    const auto routes = processor.getMetaState().getModRoutes();

    if (index < static_cast<int> (routes.size()) && routes[static_cast<size_t> (index)].source == mod::Source::none && route.source != mod::Source::none)
        route.bipolar = mod::info (route.source).bipolar;

    processor.getMetaState().setModRoute (index, route);
    sync();
}

void ModMatrixEditor::sync()
{
    const juce::ScopedValueSetter<bool> guard (syncing, true);
    const int previousCount = shownCount;
    shown = processor.getMetaState().getModRoutes();
    shownCount = static_cast<int> (shown.size());

    // 1 本だけ増えた (ドラッグ、ノブやチップのメニュー、+ Add route): その行を短い間だけ明るくする。音色の読み込みなどで
    // まとめて変わったときは、明るくしない
    if (shownCount == previousCount + 1 && previousCount >= 0)
    {
        highlightRow = shownCount - 1;
        highlightStart = juce::Time::getMillisecondCounter();
    }
    else if (highlightRow >= shownCount || shownCount != previousCount)
    {
        highlightRow = -1;
    }

    for (int i = 0; i < mod::maxRoutes; ++i)
    {
        auto& r = *rows[static_cast<size_t> (i)];
        const bool visible = i < shownCount;

        for (auto* c : std::initializer_list<juce::Component*> { &r.on, &r.source, &r.dest, &r.amount, &r.polarity, &r.remove, &r.note })
            c->setVisible (visible);

        if (! visible)
            continue;

        const auto& route = shown[static_cast<size_t> (i)];
        r.on.setToggleState (route.enabled, juce::dontSendNotification);
        r.source.setSelectedId (static_cast<int> (route.source) + 1, juce::dontSendNotification);
        r.dest.setSelectedId (static_cast<int> (route.dest) + 1, juce::dontSendNotification);
        r.polarity.setButtonText (route.bipolar ? "Bi" : "Uni");

        if (std::abs (r.amount.getValue() - static_cast<double> (route.amount) * 100.0) > 0.049)
            r.amount.setValue (static_cast<double> (route.amount) * 100.0, juce::dontSendNotification);
    }

    add.setEnabled (shownCount < mod::maxRoutes);
    clear.setEnabled (shownCount > 0);
    count.setText (juce::String (shownCount) + " / " + juce::String (mod::maxRoutes) + " routes", juce::dontSendNotification);
    refresh();
    resized();
}

void ModMatrixEditor::refresh()
{
    if (highlightRow >= 0)
    {
        if (juce::Time::getMillisecondCounter() - highlightStart > highlightMs)
            highlightRow = -1;

        repaint (0, headerHeight, getWidth(), mod::maxRoutes * rowHeight);
    }

    for (int i = 0; i < shownCount; ++i)
    {
        auto& r = *rows[static_cast<size_t> (i)];
        const auto& route = shown[static_cast<size_t> (i)];
        const auto problem = modRouteProblem (route, processor.getValueTreeState());
        const auto text = problem.isNotEmpty() ? problem : describeModRoute (route);
        const auto colour = problem.isEmpty() ? colours::textDim : (route.enabled && problem != "Amount is 0" ? colours::accentHot : colours::textDim.withAlpha (0.7f));

        if (r.note.getText() != text || r.note.findColour (juce::Label::textColourId) != colour)
        {
            r.note.setColour (juce::Label::textColourId, colour);
            r.note.setText (text, juce::dontSendNotification);
        }
    }
}

void ModMatrixEditor::highlight (int row)
{
    highlightRow = row;
    highlightStart = juce::Time::getMillisecondCounter();
    repaint();
}

void ModMatrixEditor::paint (juce::Graphics& g)
{
    g.setColour (colours::textDim);
    g.setFont (font (10.5f, true));
    const int y = 0, h = headerHeight;
    int x = 0;

    const auto heading = [&] (const char* text, int width)
    {
        g.drawText (text, x, y, width, h, juce::Justification::centredLeft);
        x += width + 6;
    };

    heading ("", 40);
    heading ("SOURCE", 128);
    heading ("DESTINATION", 168);
    heading ("AMOUNT", 250);
    heading ("POL", 44);
    heading ("", 24);
    heading ("EFFECT", 200);

    if (highlightRow >= 0 && highlightRow < shownCount)
    {
        const float age = static_cast<float> (juce::Time::getMillisecondCounter() - highlightStart) / static_cast<float> (highlightMs);
        g.setColour (colours::cyan.withAlpha (0.22f * (1.0f - juce::jlimit (0.0f, 1.0f, age))));
        g.fillRect (0, headerHeight + highlightRow * rowHeight, getWidth(), rowHeight);
    }

    g.setColour (colours::outline.withAlpha (0.5f));

    for (int i = 0; i <= shownCount; ++i)
        g.drawHorizontalLine (headerHeight + i * rowHeight - 1, 0.0f, static_cast<float> (getWidth()));

    if (shownCount == 0)
    {
        g.setColour (colours::textDim);
        g.setFont (font (12.0f));
        g.drawText ("No routes yet. Drag a source chip onto a knob on the OSC, Filter & Mod, FX or Macros tab, right-click a knob, or press \"+ Add route\".",
                    0, headerHeight, getWidth(), rowHeight + 6, juce::Justification::centredLeft);
    }
}

void ModMatrixEditor::resized()
{
    for (int i = 0; i < mod::maxRoutes; ++i)
    {
        auto& r = *rows[static_cast<size_t> (i)];
        auto area = juce::Rectangle<int> (0, headerHeight + i * rowHeight, getWidth(), rowHeight).reduced (0, 2);
        r.on.setBounds (area.removeFromLeft (40));
        area.removeFromLeft (6);
        r.source.setBounds (area.removeFromLeft (128));
        area.removeFromLeft (6);
        r.dest.setBounds (area.removeFromLeft (168));
        area.removeFromLeft (6);
        r.amount.setBounds (area.removeFromLeft (250));
        area.removeFromLeft (6);
        r.polarity.setBounds (area.removeFromLeft (44));
        area.removeFromLeft (6);
        r.remove.setBounds (area.removeFromLeft (24));
        area.removeFromLeft (10);
        r.note.setBounds (area);
    }

    auto footer = juce::Rectangle<int> (0, headerHeight + juce::jmax (1, shownCount) * rowHeight + 8, getWidth(), 24);
    add.setBounds (footer.removeFromLeft (110));
    footer.removeFromLeft (8);
    clear.setBounds (footer.removeFromLeft (84));
    footer.removeFromLeft (12);
    count.setBounds (footer.removeFromLeft (160));
}

// ---------------------------------------------------------------------------
FixedRoutesView::FixedRoutesView (PolyBriskAudioProcessor& p) : processor (p)
{
    setInterceptsMouseClicks (false, false);
    shownLines = build();
}

std::vector<FixedRoutesView::Line> FixedRoutesView::build() const
{
    auto& apvts = processor.getValueTreeState();
    std::vector<Line> lines;
    const auto isZero = [&apvts] (const char* parameterId)
    {
        const float value = raw (apvts, parameterId);
        return ! (value < 0.0f) && ! (value > 0.0f);
    };

    // where: その量を決めるノブのある場所 (タブ › セクション › ノブ)。inactive: 量が 0 でなくても効かない理由 (効くなら空)
    const auto line = [&] (const char* route, const char* where, const char* parameterId, juce::String inactive = {})
    {
        Line l;
        l.route = route;
        l.where = where;
        l.value = valueText (apvts, parameterId);

        if (isZero (parameterId))
            l.status = "Off (0)";
        else if (inactive.isNotEmpty())
            l.status = inactive;
        else
        {
            l.status = "Active";
            l.active = true;
        }

        lines.push_back (std::move (l));
    };

    const auto isPulse = [&apvts] (const params::OscIds& osc)
    {
        return raw (apvts, osc.enabled) >= 0.5f && juce::roundToInt (raw (apvts, osc.wave)) == static_cast<int> (Waveform::pulse);
    };

    juce::String transientReason;

    if (raw (apvts, ids::transientEnabled) < 0.5f)
        transientReason = "Transient is off";
    else if (juce::roundToInt (raw (apvts, ids::transientMode)) == 0)
        transientReason = "Mode is Noise Burst";
    else if (isZero (ids::transientAmount))
        transientReason = "Transient Amount is 0";

    line ("Filter Env > Cutoff",       "Filter & Mod  >  Filter  >  Env Amount",      ids::filterEnvAmount);
    line ("Key > Cutoff",              "Filter & Mod  >  Filter  >  Key Track",       ids::filterKeyTrack);
    line ("Velocity > Cutoff",         "Filter & Mod  >  Filter  >  Velocity",        ids::filterVelocity);
    line ("Velocity > Amp",            "Filter & Mod  >  Amp Envelope  >  Velocity",  ids::ampVelocity);
    line ("LFO 1 > Cutoff",            "Filter & Mod  >  LFO  >  > Cutoff",           ids::lfoCutoff);
    line ("LFO 1 > Pulse Width",       "Filter & Mod  >  LFO  >  > Pulse W",          ids::lfoPulseWidth,
          isPulse (ids::oscA) || isPulse (ids::oscB) ? juce::String() : juce::String ("No OSC plays a Pulse wave"));
    line ("LFO 1 > Pitch",             "Filter & Mod  >  LFO  >  > Pitch",            ids::lfoPitch);
    line ("LFO 1 > Amp",               "Filter & Mod  >  LFO  >  > Amp",              ids::lfoAmp);
    line ("Mod Wheel > Vibrato",       "Performance  >  Vibrato  >  Depth",           ids::vibratoDepth);
    line ("Aftertouch > Vibrato",      "Performance  >  Aftertouch  >  > Vibrato",    ids::aftertouchVibrato);
    line ("Aftertouch > Cutoff",       "Performance  >  Aftertouch  >  > Cutoff",     ids::aftertouchCutoff);
    line ("Pitch Bend > Pitch (up)",   "Performance  >  Pitch Bend  >  Up",           ids::bendUp);
    line ("Pitch Bend > Pitch (down)", "Performance  >  Pitch Bend  >  Down",         ids::bendDown);
    line ("Transient > Pitch",         "OSC  >  Transient  >  Pitch Snap",            ids::transientPitchSnap, transientReason);

    // マクロの割当 (別のデータ。Macros タブで編集する)
    for (int m = 0; m < macro::numMacros; ++m)
    {
        const auto config = processor.getMetaState().getMacro (m);
        const int targets = static_cast<int> (config.mappings.size());
        Line l;
        l.route = "Macro " + juce::String (m + 1) + " > its targets";
        l.where = "Macros  >  " + (config.name.isNotEmpty() ? config.name : juce::String ("Macro ") + juce::String (m + 1));
        l.value = targets > 0 ? juce::String (targets) + (targets == 1 ? " target" : " targets") : juce::String ("no targets");
        l.active = targets > 0;
        l.status = l.active ? "Active" : "No targets";
        lines.push_back (std::move (l));
    }

    jassert (static_cast<int> (lines.size()) == numLines);
    return lines;
}

void FixedRoutesView::refresh()
{
    auto lines = build();

    if (lines != shownLines)
    {
        shownLines = std::move (lines);
        repaint();
    }
}

void FixedRoutesView::paint (juce::Graphics& g)
{
    // 列: 経路 | 設定の場所 | 値 | 状態
    constexpr int routeWidth = 190, whereWidth = 330, valueWidth = 130, gap = 12;
    const int width = getWidth();

    g.setColour (colours::textDim);
    g.setFont (font (12.0f));
    g.drawText ("Built-in modulation, set on the other tabs. It always works; Matrix routes to the same destination add to it.",
                0, 0, width, noteHeight - 6, juce::Justification::centredLeft);

    g.setFont (font (10.5f, true));
    int x = 0;
    const int headerY = noteHeight;

    for (const auto& [text, w] : { std::pair<const char*, int> { "ROUTE", routeWidth }, { "WHERE TO SET IT", whereWidth }, { "VALUE", valueWidth }, { "STATUS", 0 } })
    {
        g.drawText (text, x, headerY, w > 0 ? w : width - x, headerHeight, juce::Justification::centredLeft);
        x += w + gap;
    }

    for (int i = 0; i < static_cast<int> (shownLines.size()); ++i)
    {
        const auto& l = shownLines[static_cast<size_t> (i)];
        const int y = noteHeight + headerHeight + i * lineHeight;

        g.setColour (colours::outline.withAlpha (0.45f));
        g.drawHorizontalLine (y, 0.0f, static_cast<float> (width));

        const auto bright = l.active ? colours::text : colours::textDim.withAlpha (0.6f);
        const auto dim = l.active ? colours::textDim : colours::textDim.withAlpha (0.5f);
        x = 0;
        g.setFont (font (12.0f, l.active));
        g.setColour (bright);
        g.drawFittedText (l.route, x, y, routeWidth, lineHeight, juce::Justification::centredLeft, 1, 0.8f);
        x += routeWidth + gap;
        g.setFont (font (12.0f));
        g.setColour (dim);
        g.drawFittedText (l.where, x, y, whereWidth, lineHeight, juce::Justification::centredLeft, 1, 0.8f);
        x += whereWidth + gap;
        g.setColour (bright);
        g.drawFittedText (l.value, x, y, valueWidth, lineHeight, juce::Justification::centredLeft, 1, 0.8f);
        x += valueWidth + gap;

        // 状態: 効いていれば印つきで、効かなければ理由を薄く
        if (l.active)
        {
            g.setColour (colours::cyan);
            g.fillEllipse (static_cast<float> (x), static_cast<float> (y + lineHeight / 2 - 3), 6.0f, 6.0f);
        }

        g.setColour (l.active ? colours::text : dim);
        g.drawFittedText (l.status, x + 12, y, width - x - 12, lineHeight, juce::Justification::centredLeft, 1, 0.8f);
    }
}

} // namespace polybrisk::ui
