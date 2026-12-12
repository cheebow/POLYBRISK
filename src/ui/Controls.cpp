#include "ui/Controls.h"

#include "state/NumberText.h"

namespace polybrisk::ui
{

namespace
{
juce::String formatValue (const params::Definition& d, double value)
{
    const juce::String unit = d.unit;

    if (d.kind == params::Kind::integer)
        return juce::String (juce::roundToInt (value)) + (unit.isNotEmpty() ? " " + unit : juce::String());

    const double magnitude = std::abs (value);
    const int decimals = unit == "Hz" ? (magnitude >= 100.0 ? 0 : (magnitude >= 10.0 ? 1 : 2))
                       : unit == "ms" ? (magnitude >= 100.0 ? 0 : 1)
                       : unit == "s"  ? 2
                       : 1;

    if (unit == "Hz" && magnitude >= 1000.0)
        return juce::String (value / 1000.0, 2) + " kHz";

    return juce::String (value, decimals) + (unit.isNotEmpty() ? " " + unit : juce::String());
}

void styleLabel (juce::Label& label, const juce::String& text)
{
    label.setText (text, juce::dontSendNotification);
    label.setFont (font (11.5f));
    label.setColour (juce::Label::textColourId, colours::textDim);
    label.setJustificationType (juce::Justification::centred);
    label.setMinimumHorizontalScale (0.7f);
    label.setInterceptsMouseClicks (false, false);
}
} // namespace

// ---------------------------------------------------------------------------
// Mod Matrix の画面の入口
// ---------------------------------------------------------------------------
juce::String formatParameterValue (const params::Definition& definition, double value)
{
    return formatValue (definition, value);
}

void ModHost::presentModMenu (juce::PopupMenu menu, juce::Component& target)
{
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target));
}

mod::Dest modDestForParameter (juce::StringRef parameterId) noexcept
{
    for (const auto& d : mod::dests)
        if (d.parameterId != nullptr && parameterId == juce::StringRef (d.parameterId))
            return d.dest;

    return mod::Dest::none;
}

int addModRoute (MetaState& meta, mod::Source source, mod::Dest dest)
{
    if (! mod::canRoute (source, dest))
        return -1;

    const auto routes = meta.getModRoutes();

    for (size_t i = 0; i < routes.size(); ++i)
        if (routes[i].source == source && routes[i].dest == dest)
            return static_cast<int> (i);

    return meta.addModRoute ({ source, dest, defaultRouteAmount, mod::info (source).bipolar, true });
}

juce::String describeModRoute (const mod::Route& route)
{
    const auto amount = static_cast<double> (route.amount);
    const juce::String sign = route.bipolar ? juce::String::fromUTF8 ("\xc2\xb1") : (amount < 0.0 ? "-" : "+");
    const double magnitude = std::abs (amount);

    const auto dest = route.dest;

    if (dest == mod::Dest::pitch || dest == mod::Dest::oscAPitch || dest == mod::Dest::oscBPitch)
        return sign + juce::String (magnitude * mod::pitchDepthSemitones, 1) + " st";

    if (dest == mod::Dest::cutoff)
        return sign + juce::String (magnitude * mod::cutoffDepthOctaves, 1) + " oct";

    if (dest == mod::Dest::amp)
        return sign + juce::String (magnitude * 100.0, 0) + " % gain";

    if (dest == mod::Dest::pan)
        return sign + juce::String (magnitude * 100.0, 0) + " % L/R";

    return sign + juce::String (magnitude * 100.0, 0) + " % of range";
}

void ModHost::registerKnob (ParamKnob& knob)
{
    if (std::find (knobs.begin(), knobs.end(), &knob) == knobs.end())
        knobs.push_back (&knob);
}

void ModHost::unregisterKnob (ParamKnob& knob)
{
    knobs.erase (std::remove (knobs.begin(), knobs.end(), &knob), knobs.end());
}

void ModHost::refreshModKnobs() { refreshModKnobs (juce::Time::getMillisecondCounter()); }

void ModHost::refreshModKnobs (juce::uint32 nowMs)
{
    routes = modMeta().getModRoutes();
    liveNow = nowMs == 0 ? 1 : nowMs; // (0 は「まだ」)
    const auto ticks = modUiTicks();

    if (! ticksSeen || ticks != seenTicks)
    {
        if (ticksSeen)
            ticksChangedAt = liveNow;

        ticksSeen = true;
        seenTicks = ticks;
    }

    liveRunning = ticksChangedAt != 0 && liveNow - ticksChangedAt < 500;
    liveNote = modNoteSounds();

    for (auto* knob : knobs)
        knob->refreshModulation (*this);
}

void ModSlider::mouseDown (const juce::MouseEvent& e)
{
    usedForMenu = e.mods.isPopupMenu() && onContextMenu != nullptr && onContextMenu();

    if (! usedForMenu)
        kit::ValueSlider::mouseDown (e);
}

void ModSlider::mouseDrag (const juce::MouseEvent& e)
{
    if (! usedForMenu)
        kit::ValueSlider::mouseDrag (e);
}

void ModSlider::mouseUp (const juce::MouseEvent& e)
{
    if (! usedForMenu)
        kit::ValueSlider::mouseUp (e);

    usedForMenu = false;
}

namespace
{
/** メニューの中の Amount のスライダー (-100〜+100 %)。動かすと、そのルートの Amount をすぐ書き換える。 */
class AmountMenuItem final : public juce::PopupMenu::CustomComponent
{
public:
    AmountMenuItem (MetaState& m, int index, const mod::Route& shown)
        : juce::PopupMenu::CustomComponent (false), meta (m), routeIndex (index), route (shown)
    {
        slider.setSliderStyle (juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 20);
        slider.setRange (-100.0, 100.0, 0.1);
        slider.setTextValueSuffix (" %");
        slider.setNumDecimalPlacesToDisplay (1);

        // 数値として読めない入力 ("abc"、"12abc"、空欄) では、量を動かさない (ほかの入力欄と同じ。LEGACY-004)
        slider.valueFromTextFunction = [this] (const juce::String& typed)
        {
            const auto value = polybrisk::text::parseValueText (typed.toStdString(), "%");
            return value.has_value() ? *value : slider.getValue();
        };
        slider.setValue (static_cast<double> (route.amount) * 100.0, juce::dontSendNotification);
        slider.setDoubleClickReturnValue (true, 0.0);
        slider.onReset = [this] { slider.setValue (0.0, juce::sendNotificationSync); };
        slider.onValueChange = [this]
        {
            // ほかの入口が同じ位置のルートを別のものにしていたら、書かない
            const auto routes = meta.getModRoutes();

            if (routeIndex < static_cast<int> (routes.size()) && routes[static_cast<size_t> (routeIndex)].source == route.source
                && routes[static_cast<size_t> (routeIndex)].dest == route.dest)
            {
                auto changed = routes[static_cast<size_t> (routeIndex)];
                changed.amount = static_cast<float> (slider.getValue() * 0.01);
                meta.setModRoute (routeIndex, changed);
            }
        };
        addAndMakeVisible (slider);
    }

    void getIdealSize (int& idealWidth, int& idealHeight) override
    {
        idealWidth = 230;
        idealHeight = 30;
    }

    void resized() override { slider.setBounds (getLocalBounds().reduced (10, 3)); }

private:
    MetaState& meta;
    int routeIndex;
    mod::Route route;
    kit::ValueSlider slider;
};
} // namespace

// ---------------------------------------------------------------------------
// ノブの上に重ね、ルートのつまみの上でだけマウスを受ける (ほかの場所は、これまでどおりスライダーが受ける)。
struct ParamKnob::HandleLayer final : public juce::Component, public juce::TooltipClient
{
    explicit HandleLayer (ParamKnob& o) : owner (o)
    {
        setInterceptsMouseClicks (true, false);
        setAlwaysOnTop (true);
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    }

    bool hitTest (int x, int y) override
    {
        return owner.handleAt (owner.getLocalPoint (this, juce::Point<float> (static_cast<float> (x), static_cast<float> (y)))) >= 0;
    }

    juce::String getTooltip() override
    {
        const int route = owner.activeHandle();
        return route >= 0 ? owner.handleText (route) + "  (drag up / down to change; Shift = fine)" : juce::String();
    }

    void mouseMove (const juce::MouseEvent& e) override { setHover (owner.handleAt (e.getEventRelativeTo (&owner).position)); }
    void mouseExit (const juce::MouseEvent&) override { setHover (-1); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (owner.slider.onContextMenu != nullptr)
                owner.slider.onContextMenu();
            return;
        }

        owner.beginHandleDrag (owner.handleAt (e.getEventRelativeTo (&owner).position));
    }

    void mouseDrag (const juce::MouseEvent& e) override { owner.handleDragged (static_cast<float> (e.getDistanceFromDragStartY()), e.mods.isShiftDown()); }
    void mouseUp (const juce::MouseEvent&) override { owner.endHandleDrag(); }

    void setHover (int route)
    {
        if (route != owner.hoverRoute)
        {
            owner.hoverRoute = route;
            owner.repaint();
        }
    }

    ParamKnob& owner;
};

ParamKnob::ParamKnob (juce::AudioProcessorValueTreeState& apvts, const char* parameterIdToUse, const juce::String& labelText, int size)
    : knobSize (size), parameterId (parameterIdToUse), dest (modDestForParameter (parameterIdToUse))
{
    handleLayer = std::make_unique<HandleLayer> (*this);
    addChildComponent (*handleLayer);

    styleLabel (label, labelText);
    addAndMakeVisible (label);

    setStyle (slider, juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, preferredWidth(), 18);
    slider.setColour (juce::Slider::textBoxTextColourId, colours::text);
    slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    slider.setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    addAndMakeVisible (slider);

    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, parameterId, slider);

    if (const auto* d = params::find (parameterId))
    {
        const auto definition = *d;
        slider.textFromValueFunction = [definition] (double v) { return formatValue (definition, v); };

        // 数値として読めない入力 ("12abc34"、空欄) では、値を動かさない (LEGACY-004)
        if (auto* parameter = apvts.getParameter (parameterId))
            params::useCheckedTextEntry (slider, *parameter);

        // ダブルクリックと Option クリック: 既定値へ (Option クリックは JUCE の規則。interaction() の説明)
        const auto defaultValue = static_cast<double> (definition.defaultValue);
        slider.setDoubleClickReturnValue (true, defaultValue);
        slider.onReset = [this, defaultValue] { resetLikeJuce (slider, defaultValue); };
        slider.updateText();
    }

    // 右クリック: 既定値・値の入力・このノブへのモジュレーション (ModHost のある画面の中だけ。なければ、これまでどおり)
    slider.onContextMenu = [this]
    {
        if (host == nullptr)
            return false;

        host->presentModMenu (buildContextMenu(), slider);
        return true;
    };
}

ParamKnob::~ParamKnob()
{
    if (host != nullptr)
        host->unregisterKnob (*this);
}

void ParamKnob::parentHierarchyChanged()
{
    ModHost* found = nullptr;

    for (auto* parent = getParentComponent(); parent != nullptr && found == nullptr; parent = parent->getParentComponent())
        found = dynamic_cast<ModHost*> (parent);

    if (found == host)
        return;

    if (host != nullptr)
        host->unregisterKnob (*this);

    host = found;

    if (host != nullptr)
    {
        host->registerKnob (*this);
        refreshModulation (*host);
    }
}

void ParamKnob::refreshModulation (const ModHost& modHost)
{
    Ring next;

    if (dest != mod::Dest::none)
    {
        const auto& routes = modHost.modRoutes();

        for (size_t i = 0; i < routes.size(); ++i)
        {
            const auto& route = routes[i];

            if (route.dest != dest || ! mod::isEffective (route))
                continue;

            next.shown = true;

            if (modHost.modEditable())
                next.handles.push_back ({ static_cast<int> (i), route.amount });

            if (route.bipolar)
            {
                next.low -= std::abs (route.amount);
                next.high += std::abs (route.amount);
            }
            else if (route.amount > 0.0f)
                next.high += route.amount;
            else
                next.low += route.amount;
        }

        if (next.shown)
        {
            next.live = modHost.modLiveSum (dest);
            const auto now = modHost.modLiveNow();

            if (modHost.modLiveRunning() && (modHost.modLiveNote() || std::abs (next.live) >= 2.0e-3f))
                liveMovedAt = now;

            next.liveShown = modHost.modLiveRunning() && liveMovedAt != 0 && now - liveMovedAt < 300;
        }
    }

    bool handlesChanged = next.handles.size() != shownRing.handles.size();

    for (size_t i = 0; ! handlesChanged && i < next.handles.size(); ++i)
        handlesChanged = next.handles[i].route != shownRing.handles[i].route || std::abs (next.handles[i].amount - shownRing.handles[i].amount) > 1.0e-5f;

    const bool changed = handlesChanged || next.liveShown != shownRing.liveShown || next.shown != shownRing.shown || std::abs (next.low - shownRing.low) > 1.0e-4f
                      || std::abs (next.high - shownRing.high) > 1.0e-4f || std::abs (next.live - shownRing.live) > 2.0e-3f;

    if (changed)
    {
        shownRing = next;
        handleLayer->setVisible (dragRoute >= 0 || ! shownRing.handles.empty());

        if (hoverRoute >= 0 && handleAt (getMouseXYRelative().toFloat()) != hoverRoute)
            hoverRoute = -1;

        repaint();
    }
}

ParamKnob::RingGeometry ParamKnob::ringGeometry() const
{
    // ノブの弧 (LookAndFeel::drawRotarySlider と同じ寸法) のすぐ外側
    auto& s = const_cast<ModSlider&> (slider); // (JUCE の関数が const でない)
    const auto layout = s.getLookAndFeel().getSliderLayout (s);
    const auto bounds = layout.sliderBounds.translated (slider.getX(), slider.getY()).toFloat().reduced (4.0f);
    const auto rotary = slider.getRotaryParameters();
    RingGeometry g;
    g.centre = bounds.getCentre();
    g.radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f + 2.6f;
    g.start = rotary.startAngleRadians;
    g.end = rotary.endAngleRadians;
    return g;
}

float ParamKnob::storedProportion() const
{
    auto& s = const_cast<ModSlider&> (slider);
    return static_cast<float> (s.valueToProportionOfLength (s.getValue()));
}

juce::Point<float> ParamKnob::handlePoint (int route) const
{
    for (const auto& h : shownRing.handles)
        if (h.route == route)
            return ringGeometry().pointAt (storedProportion() + h.amount);

    return {};
}

int ParamKnob::handleAt (juce::Point<float> pos) const
{
    if (! shownRing.shown || host == nullptr || ! host->modEditable() || ! slider.isEnabled())
        return -1;

    const auto geometry = ringGeometry();
    const float position = storedProportion();

    for (auto it = shownRing.handles.rbegin(); it != shownRing.handles.rend(); ++it) // 後に描いたものが上
        if (geometry.pointAt (position + it->amount).getDistanceFrom (pos) <= 7.0f)
            return it->route;

    return -1;
}

juce::String ParamKnob::handleText (int route) const
{
    if (host == nullptr)
        return {};

    const auto routes = host->modMeta().getModRoutes();

    if (route < 0 || route >= static_cast<int> (routes.size()) || routes[static_cast<size_t> (route)].dest != dest)
        return {};

    const auto& r = routes[static_cast<size_t> (route)];
    const auto* definition = params::find (parameterId);
    const int percent = juce::roundToInt (r.amount * 100.0f);
    return "Route " + juce::String (route + 1) + ": " + mod::info (r.source).name + " > "
         + (definition != nullptr ? juce::String (definition->name) : parameterId) + " " + (percent > 0 ? "+" : "") + juce::String (percent)
         + " %   " + describeModRoute (r);
}

void ParamKnob::beginHandleDrag (int route)
{
    if (route < 0 || host == nullptr || ! host->modEditable())
        return;

    const auto routes = host->modMeta().getModRoutes();

    if (route >= static_cast<int> (routes.size()) || routes[static_cast<size_t> (route)].dest != dest)
        return;

    dragRoute = route;
    dragged = routes[static_cast<size_t> (route)];
    dragAmount = dragged.amount;
    dragLastDy = 0.0f;
    repaint();
}

void ParamKnob::handleDragged (float dy, bool fine)
{
    if (dragRoute < 0)
        return;

    dragAmount = juce::jlimit (-1.0f, 1.0f, dragAmount - (dy - dragLastDy) / handlePixelsPerUnit * (fine ? 0.2f : 1.0f));
    dragLastDy = dy;
    setRouteAmount (dragRoute, std::round (dragAmount * 1000.0f) / 1000.0f); // 0.1 % 刻み (メニューの Amount と同じ)
}

void ParamKnob::endHandleDrag()
{
    if (dragRoute < 0)
        return;

    dragRoute = -1;
    repaint();
}

void ParamKnob::setRouteAmount (int route, float amount)
{
    if (host == nullptr)
        return;

    auto& meta = host->modMeta();
    const auto routes = meta.getModRoutes();

    // ほかの入口 (Matrix、メニュー) が同じ位置のルートを別のものにしていたら、書かない
    if (route >= static_cast<int> (routes.size()) || routes[static_cast<size_t> (route)].source != dragged.source
        || routes[static_cast<size_t> (route)].dest != dragged.dest)
        return;

    auto changed = routes[static_cast<size_t> (route)];
    changed.amount = amount;
    meta.setModRoute (route, changed);
    host->refreshModKnobs();
}

void ParamKnob::paintOverChildren (juce::Graphics& g)
{
    if (! shownRing.shown && ! dropHover)
        return;

    // ノブの弧 (LookAndFeel::drawRotarySlider と同じ寸法) のすぐ外側に描く
    const auto layout = slider.getLookAndFeel().getSliderLayout (slider);
    const auto bounds = layout.sliderBounds.translated (slider.getX(), slider.getY()).toFloat().reduced (4.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f + 2.6f;
    const auto centre = bounds.getCentre();
    const auto rotary = slider.getRotaryParameters();
    const auto angleAt = [&rotary] (float proportion)
    {
        return rotary.startAngleRadians + juce::jlimit (0.0f, 1.0f, proportion) * (rotary.endAngleRadians - rotary.startAngleRadians);
    };

    if (dropHover)
    {
        juce::Path whole;
        whole.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, rotary.startAngleRadians, rotary.endAngleRadians, true);
        g.setColour (colours::cyan.withAlpha (0.55f));
        g.strokePath (whole, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    if (! shownRing.shown)
        return;

    const auto position = static_cast<float> (slider.valueToProportionOfLength (slider.getValue()));
    const float from = angleAt (position + shownRing.low), to = angleAt (position + shownRing.high);

    juce::Path range;
    range.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, from, juce::jmax (to, from + 0.02f), true);
    g.setColour (colours::cyan);
    g.strokePath (range, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // ルートごとのつまみ (量の端)。つかめる輪 (マウスが乗っている・ドラッグ中は塗る)
    const auto geometry = ringGeometry();

    for (const auto& h : shownRing.handles)
    {
        const auto box = juce::Rectangle<float> (9.0f, 9.0f).withCentre (geometry.pointAt (position + h.amount));
        const bool active = h.route == activeHandle();
        g.setColour (colours::background);
        g.fillEllipse (box);
        g.setColour (active ? colours::text : colours::cyan);

        if (active)
            g.fillEllipse (box.reduced (1.5f));

        g.drawEllipse (box, 1.6f);
    }

    // 今の実効値 (基準値 + 今の変調): 背景色の縁を付けた小さく塗った点 (つまみではない)。オーディオが動いていて、
    // 値が動いているときだけ (PS-002 R20)
    if (shownRing.liveShown)
    {
        const auto dot = juce::Rectangle<float> (4.4f, 4.4f).withCentre (geometry.pointAt (position + shownRing.live));
        g.setColour (colours::background);
        g.fillEllipse (dot.expanded (1.0f));
        g.setColour (colours::text);
        g.fillEllipse (dot);
    }
    juce::ignoreUnused (angleAt, radius, centre);
}

juce::PopupMenu ParamKnob::buildContextMenu()
{
    juce::PopupMenu menu;

    if (host == nullptr)
        return menu;

    using Safe = juce::Component::SafePointer<ParamKnob>;
    const Safe safe (this);
    const auto* definition = params::find (parameterId);
    menu.addSectionHeader (definition != nullptr ? juce::String (definition->name) : parameterId);
    menu.addItem ("Reset to Default", [safe] { if (safe != nullptr && safe->slider.onReset != nullptr) safe->slider.onReset(); });
    menu.addItem ("Enter Value...", [safe] { if (safe != nullptr) safe->slider.showTextBox(); });

    auto& meta = host->modMeta();
    const bool editable = host->modEditable();

    // マクロの割当 (別のデータ。Macros タブで編集する) も、ここから見える
    bool macroHeader = false;

    for (int m = 0; m < macro::numMacros; ++m)
    {
        const auto config = meta.getMacro (m);

        for (const auto& mapping : config.mappings)
        {
            if (mapping.target != parameterId)
                continue;

            if (! std::exchange (macroHeader, true))
                menu.addSectionHeader ("Macro assignments");

            menu.addItem (config.name + ": " + juce::String (juce::roundToInt (mapping.deltaMin * 100.0f)) + " % ... "
                          + (mapping.deltaMax >= 0.0f ? "+" : "") + juce::String (juce::roundToInt (mapping.deltaMax * 100.0f)) + " %",
                          false, false, [] {});
        }
    }

    if (dest == mod::Dest::none)
        return menu;

    menu.addSectionHeader ("Modulation");
    const auto routes = meta.getModRoutes();
    bool any = false;

    for (size_t i = 0; i < routes.size(); ++i)
    {
        const auto route = routes[i];

        if (route.dest != dest)
            continue;

        any = true;
        const int index = static_cast<int> (i);
        const auto title = juce::String (mod::info (route.source).name) + "   " + describeModRoute (route) + (route.enabled ? "" : "   (off)");

        if (! editable)
        {
            menu.addItem (title, false, false, [] {});
            continue;
        }

        MetaState* const metaPointer = &meta;
        const auto change = [metaPointer, index, route] (const std::function<void (mod::Route&)>& edit)
        {
            const auto current = metaPointer->getModRoutes();

            if (index < static_cast<int> (current.size()) && current[static_cast<size_t> (index)].source == route.source
                && current[static_cast<size_t> (index)].dest == route.dest)
            {
                auto changed = current[static_cast<size_t> (index)];
                edit (changed);
                metaPointer->setModRoute (index, changed);
            }
        };

        juce::PopupMenu sub;
        sub.addSectionHeader ("Amount");
        sub.addCustomItem (1000 + index, std::make_unique<AmountMenuItem> (meta, index, route), nullptr, "Amount");
        sub.addSeparator();
        sub.addItem ("Bipolar (-1..+1)", true, route.bipolar, [change] { change ([] (mod::Route& r) { r.bipolar = true; }); });
        sub.addItem ("Unipolar (0..1)", true, ! route.bipolar, [change] { change ([] (mod::Route& r) { r.bipolar = false; }); });
        sub.addSeparator();
        sub.addItem ("On", true, route.enabled, [change] { change ([] (mod::Route& r) { r.enabled = ! r.enabled; }); });
        sub.addItem ("Remove", [metaPointer, index, route]
        {
            const auto current = metaPointer->getModRoutes();

            if (index < static_cast<int> (current.size()) && current[static_cast<size_t> (index)] == route)
                metaPointer->removeModRoute (index);
        });
        menu.addSubMenu (title, sub);
    }

    if (! any)
        menu.addItem (editable ? "No modulation yet" : "No modulation", false, false, [] {});

    if (editable)
    {
        juce::PopupMenu add;
        const bool full = static_cast<int> (routes.size()) >= mod::maxRoutes;
        const auto target = dest;

        for (int s = 1; s < mod::numSources; ++s)
        {
            const auto source = static_cast<mod::Source> (s);
            MetaState* const metaPointer = &meta;
            add.addItem (mod::info (source).name, mod::canRoute (source, target) && ! full, false,
                         [metaPointer, source, target] { addModRoute (*metaPointer, source, target); });
        }

        menu.addSubMenu (full ? "Add Modulation (all 16 routes are in use)" : "Add Modulation", add, ! full);
    }

    return menu;
}

bool ParamKnob::isInterestedInDragSource (const SourceDetails& details)
{
    if (dest == mod::Dest::none || host == nullptr || ! host->modEditable() || ! details.description.toString().startsWith (modSourceDragPrefix))
        return false;

    const auto source = mod::sourceFromId (details.description.toString().fromFirstOccurrenceOf (modSourceDragPrefix, false, false).toRawUTF8());
    return mod::canRoute (source, dest);
}

void ParamKnob::setDropHover (bool shouldShow)
{
    if (dropHover != shouldShow)
    {
        dropHover = shouldShow;
        repaint();
    }
}

void ParamKnob::itemDragEnter (const SourceDetails&) { setDropHover (true); }
void ParamKnob::itemDragExit (const SourceDetails&) { setDropHover (false); }

void ParamKnob::itemDropped (const SourceDetails& details)
{
    setDropHover (false);

    if (host == nullptr || ! isInterestedInDragSource (details))
        return;

    const auto source = mod::sourceFromId (details.description.toString().fromFirstOccurrenceOf (modSourceDragPrefix, false, false).toRawUTF8());
    addModRoute (host->modMeta(), source, dest);
    host->refreshModKnobs();
}

void ParamKnob::resized()
{
    auto bounds = getLocalBounds();
    label.setBounds (bounds.removeFromTop (16));
    slider.setBounds (bounds);
    handleLayer->setBounds (getLocalBounds());
}

// ---------------------------------------------------------------------------
ParamChoice::ParamChoice (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& labelText, int width)
    : boxWidth (width),
      parameter (*apvts.getParameter (parameterId)),
      attachment (parameter, [this] (float value) { box.setSelectedItemIndex (juce::roundToInt (value), juce::dontSendNotification); })
{
    styleLabel (label, labelText);
    addAndMakeVisible (label);

    if (const auto* d = params::find (parameterId))
    {
        int itemId = 1;
        for (const auto* choiceName : d->choices)
            box.addItem (choiceName, itemId++);
    }

    // パラメーターからの反映は通知なしで行うので、onChange が呼ばれるのはユーザーの操作のときだけ
    box.onChange = [this]
    {
        const int index = box.getSelectedItemIndex();

        if (index >= 0)
        {
            attachment.setValueAsCompleteGesture (static_cast<float> (index));

            if (onUserChange != nullptr)
                onUserChange (index);
        }
    };

    addAndMakeVisible (box);
    attachment.sendInitialUpdate();
}

void ParamChoice::resized()
{
    label.setBounds (0, 0, getWidth(), row::labelHeight);
    box.setBounds (0, row::centreY - 13, getWidth(), 26);
}

// ---------------------------------------------------------------------------
void SwitchButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    // 縦型のスイッチ: 溝の中をキャップが上下する。上が ON で、ON のキャップは発光色になる
    const bool on = getToggleState();
    const float alpha = isEnabled() ? 1.0f : 0.4f;
    const auto slot = getLocalBounds().toFloat().reduced (1.0f);
    const float corner = 5.0f;

    g.setColour (colours::background.withMultipliedAlpha (alpha));
    g.fillRoundedRectangle (slot, corner);
    g.setColour (colours::outline.brighter (highlighted ? 0.45f : 0.2f).withMultipliedAlpha (alpha));
    g.drawRoundedRectangle (slot, corner, 1.2f);

    auto inner = slot.reduced (3.0f);
    const auto cap = on ? inner.removeFromTop (inner.getHeight() * 0.5f) : inner.removeFromBottom (inner.getHeight() * 0.5f);
    const auto colour = on ? onColour() : colours::panelLight.brighter (0.12f);

    if (on && ! muted)
    {
        // 発光のにじみ
        g.setColour (colour.withAlpha (0.22f * alpha));
        g.fillRoundedRectangle (cap.expanded (2.5f), corner);
    }

    g.setGradientFill (juce::ColourGradient (colour.brighter (down ? 0.45f : 0.28f).withMultipliedAlpha (alpha), 0.0f, cap.getY(),
                                             colour.darker (0.18f).withMultipliedAlpha (alpha), 0.0f, cap.getBottom(), false));
    g.fillRoundedRectangle (cap, corner - 2.0f);

    // キャップの印: ON は横線、OFF は小さな輪
    const auto centre = cap.getCentre();
    if (on)
    {
        g.setColour (juce::Colours::white.withAlpha ((muted ? 0.55f : 0.95f) * alpha));
        g.fillRoundedRectangle (juce::Rectangle<float> (cap.getWidth() * 0.5f, 2.4f).withCentre (centre), 1.2f);
    }
    else
    {
        g.setColour (colours::textDim.withAlpha (0.8f * alpha));
        g.drawEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre (centre), 1.3f);
    }
}

ParamToggle::ParamToggle (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& text, int width)
    : buttonWidth (width)
{
    styleLabel (label, text);
    addAndMakeVisible (label);

    button.setTitle (text);
    button.onStateChange = [this] { repaint(); };
    addAndMakeVisible (button);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, parameterId, button);
}

void ParamToggle::resized()
{
    label.setBounds (0, 0, getWidth(), row::labelHeight);
    button.setBounds (juce::Rectangle<int> (28, 46).withCentre ({ getWidth() / 2, row::centreY }));
}

void ParamToggle::paint (juce::Graphics& g)
{
    const bool on = button.getToggleState();
    g.setColour ((on ? button.onColour().brighter (0.15f) : colours::textDim).withMultipliedAlpha (isEnabled() ? 1.0f : 0.4f));
    g.setFont (font (11.5f, true));
    g.drawText (on ? (button.isMuted() ? "BYPASS" : "ON") : "OFF", 0, row::valueTop, getWidth(), row::valueHeight, juce::Justification::centred);
}

// ---------------------------------------------------------------------------
LabeledControl::LabeledControl (const juce::String& labelText, juce::Component& childToShow, int heightOfChild)
    : child (childToShow), childHeight (heightOfChild)
{
    styleLabel (label, labelText);
    addAndMakeVisible (label);
    addAndMakeVisible (child);
}

void LabeledControl::resized()
{
    label.setBounds (0, 0, getWidth(), row::labelHeight);
    child.setBounds (0, row::centreY - childHeight / 2, getWidth(), childHeight);
}

// ---------------------------------------------------------------------------
EnvelopeDisplay::EnvelopeDisplay (juce::AudioProcessorValueTreeState& apvts, const char* attackId, const char* decayId,
                                  const char* sustainId, const char* releaseId)
    : parameters { apvts.getParameter (attackId), apvts.getParameter (decayId), apvts.getParameter (sustainId), apvts.getParameter (releaseId) }
{
    setInterceptsMouseClicks (false, false);
    refresh();
}

void EnvelopeDisplay::refresh()
{
    std::array<float, 4> now {};
    for (size_t i = 0; i < now.size(); ++i)
        now[i] = parameters[i] != nullptr ? parameters[i]->getValue() : 0.0f;

    if (now != shown)
    {
        shown = now;
        repaint();
    }
}

void EnvelopeDisplay::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (colours::background);
    g.fillRoundedRectangle (bounds, 5.0f);

    const auto area = bounds.reduced (10.0f, 9.0f);
    const float width = area.getWidth();
    const float top = area.getY(), bottom = area.getBottom();

    // 時間の区間はノブの位置 (正規化値) に比例した幅にする。短い設定でも形が見えるよう最小幅を持たせる
    const auto segment = [width] (float normalised) { return width * (0.03f + 0.25f * juce::jlimit (0.0f, 1.0f, normalised)); };
    const float x0 = area.getX();
    const float xAttack = x0 + segment (shown[0]);
    const float xDecay = xAttack + segment (shown[1]);
    const float xHold = xDecay + width * 0.16f;
    const float xRelease = xHold + segment (shown[3]);
    const float ySustain = bottom - (bottom - top) * juce::jlimit (0.0f, 1.0f, shown[2]);

    // 区切りの補助線
    g.setColour (colours::outline.withAlpha (0.45f));
    for (const float x : { xAttack, xDecay, xHold })
        g.drawVerticalLine (juce::roundToInt (x), top, bottom);
    g.drawHorizontalLine (juce::roundToInt (bottom), area.getX(), area.getRight());

    juce::Path line;
    line.startNewSubPath (x0, bottom);
    line.lineTo (xAttack, top);
    line.quadraticTo (xAttack + (xDecay - xAttack) * 0.3f, ySustain, xDecay, ySustain);
    line.lineTo (xHold, ySustain);
    line.quadraticTo (xHold + (xRelease - xHold) * 0.3f, bottom, xRelease, bottom);

    juce::Path fill (line);
    fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (colours::accent.withAlpha (0.38f), 0.0f, top, colours::accent.withAlpha (0.04f), 0.0f, bottom, false));
    g.fillPath (fill);

    g.setGradientFill (juce::ColourGradient (colours::accentWarm, x0, 0.0f, colours::accentHot, area.getRight(), 0.0f, false));
    g.strokePath (line, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setColour (colours::text);
    for (const auto point : { juce::Point<float> (xAttack, top), { xDecay, ySustain }, { xHold, ySustain }, { xRelease, bottom } })
        g.fillEllipse (point.x - 2.5f, point.y - 2.5f, 5.0f, 5.0f);

    g.setColour (colours::textDim);
    g.setFont (font (10.0f, true));
    const float labelY = bottom - 12.0f;
    const std::pair<const char*, std::pair<float, float>> labels[] = { { "A", { x0, xAttack } }, { "D", { xAttack, xDecay } },
                                                                        { "S", { xDecay, xHold } }, { "R", { xHold, xRelease } } };
    for (const auto& [text, span] : labels)
        if (span.second - span.first >= 12.0f)
            g.drawText (text, juce::Rectangle<float> (span.first, labelY, span.second - span.first, 11.0f), juce::Justification::centred);
}

// ---------------------------------------------------------------------------
ParamKnob& Section::knob (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& labelText)
{
    auto control = std::make_unique<ParamKnob> (apvts, parameterId, labelText);
    auto& ref = *control;
    addCustom (ref, ref.preferredWidth(), ref.preferredHeight());
    owned.push_back (std::move (control));
    return ref;
}

ParamChoice& Section::choice (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& labelText, int width)
{
    auto control = std::make_unique<ParamChoice> (apvts, parameterId, labelText, width);
    auto& ref = *control;
    addCustom (ref, ref.preferredWidth(), ref.preferredHeight());
    owned.push_back (std::move (control));
    return ref;
}

ParamToggle& Section::toggle (juce::AudioProcessorValueTreeState& apvts, const char* parameterId, const juce::String& text, int width)
{
    auto control = std::make_unique<ParamToggle> (apvts, parameterId, text, width);
    auto& ref = *control;
    addCustom (ref, ref.preferredWidth(), ref.preferredHeight());
    owned.push_back (std::move (control));
    return ref;
}

void Section::addCustom (juce::Component& component, int width, int height)
{
    items.push_back ({ &component, width, height });
    addAndMakeVisible (component);
}

template <typename Layout>
int Section::flow (int width, Layout&& place) const
{
    constexpr int gap = 8;
    const int left = padding;
    const int right = width - padding;
    int x = left, y = contentTop, rowHeight = 0;

    for (const auto& item : items)
    {
        if (! item.component->isVisible())
            continue;

        const int itemWidth = item.width > 0 ? item.width : right - left;

        if (x > left && x + itemWidth > right)
        {
            x = left;
            y += rowHeight + gap;
            rowHeight = 0;
        }

        place (item, x, y, itemWidth);
        x += itemWidth + gap;
        rowHeight = juce::jmax (rowHeight, juce::jmax (item.height, rowUnit));
    }

    return y + rowHeight + padding;
}

int Section::heightFor (int width) const
{
    return flow (width, [] (const Item&, int, int, int) {});
}

void Section::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (colours::panel);
    g.fillRoundedRectangle (bounds, 8.0f);
    g.setColour (colours::outline.withAlpha (0.6f));
    g.drawRoundedRectangle (bounds, 8.0f, 1.0f);

    g.setColour (colours::accent);
    g.fillRoundedRectangle (juce::Rectangle<float> (static_cast<float> (padding), 9.0f, 3.0f, 12.0f), 1.5f);
    g.setColour (colours::text);
    g.setFont (font (12.5f, true));
    g.drawText (title.toUpperCase(), padding + 9, 4, getWidth() - 2 * padding, 22, juce::Justification::centredLeft);
}

void Section::resized()
{
    flow (getWidth(), [] (const Item& item, int x, int y, int width)
    {
        // 背の低い部品 (ボタンなど) は、中心をノブの中心にそろえる
        item.component->setBounds (x, y + (item.height < rowUnit ? row::centreY - item.height / 2 : 0), width, item.height);
    });
}

// ===========================================================================
// OutputMeter
// ===========================================================================
void OutputMeter::push (float left, float right)
{
    const float in[2] = { left, right };
    bool changed = false;

    for (int ch = 0; ch < 2; ++ch)
    {
        // 上がるときはすぐ、下がるときは 1 周期に約 -1.6 dB (meterScale().decay)。表示は 2 (+6 dB) で頭打ち
        float v = kit::nextMeterLevel (level[ch], in[ch], meterScale().decay);
        v = v < 1.0e-4f ? 0.0f : juce::jmin (v, 2.0f);
        changed = changed || std::abs (v - level[ch]) > 1.0e-4f;
        level[ch] = v;
    }

    if (changed)
        repaint();
}

bool OutputMeter::limitShown() const noexcept
{
    // 安全用リミッターのしきい値 (0.8 = 約 -1.9 dBFS) を超えた: 音が丸められている
    return juce::jmax (level[0], level[1]) >= meterScale().limitLevel;
}

void OutputMeter::paint (juce::Graphics& g)
{
    // 左右 2 本の 2 px の棒 (1 px あけて)。色の帯と目盛りは meterScale()、色はテーマ (cyan / 黄 / ピンク)
    const auto bars = getLocalBounds().withTrimmedLeft (barLeft).removeFromBottom (6).toFloat();
    kit::drawMeterBars (g, bars, level, 2, meterScale(), kit::themeOf (*this), false, 2.0f, 1.0f);

    if (limitShown())
    {
        g.setColour (kit::themeOf (*this).meterHigh);
        g.setFont (font (9.0f, true));
        g.drawText ("LIMIT", getLocalBounds().withWidth (barLeft).removeFromBottom (10), juce::Justification::centredRight);
    }
}

} // namespace polybrisk::ui
