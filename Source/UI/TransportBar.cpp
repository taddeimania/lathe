#include "TransportBar.h"
#include "Notes.h"

namespace lathe
{
DragNumber::DragNumber (double minValue, double maxValue, int decimalPlaces, double dragStep)
    : minimum (minValue), maximum (maxValue), step (dragStep), decimals (decimalPlaces)
{
    setMouseCursor (MouseCursor::UpDownResizeCursor);
    setWantsKeyboardFocus (false);
}

void DragNumber::setValue (double v, bool notify)
{
    v = jlimit (minimum, maximum, decimals == 0 ? std::round (v) : v);
    if (exactlyEqual (v, value))
        return;

    value = v;
    repaint();
    if (notify && onChange)
        onChange (value);
}

void DragNumber::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (theme::lane);
    g.fillRoundedRectangle (r, 2.0f);
    g.setColour (theme::border);
    g.drawRoundedRectangle (r, 2.0f, 1.0f);

    if (editor == nullptr)
    {
        g.setColour (waiting ? theme::accent : theme::text);
        g.setFont (theme::font (14.0f));
        g.drawText (String (value, decimals) + suffix, getLocalBounds(), Justification::centred);
    }
}

void DragNumber::mouseDown (const MouseEvent&)
{
    dragStart = value;
}

void DragNumber::mouseDrag (const MouseEvent& e)
{
    const double fine = e.mods.isShiftDown() ? 0.1 : 1.0;
    const double delta = -e.getDistanceFromDragStartY() * step * fine;
    double v = dragStart + delta;
    if (decimals > 0 && ! e.mods.isShiftDown())
        v = std::round (v);
    setValue (v, true);
}

void DragNumber::mouseDoubleClick (const MouseEvent&)
{
    editor = std::make_unique<TextEditor>();
    editor->setFont (theme::font (14.0f));
    editor->setJustification (Justification::centred);
    editor->setText (String (value, decimals), false);
    editor->selectAll();
    editor->setBounds (getLocalBounds());
    addAndMakeVisible (*editor);
    editor->grabKeyboardFocus();

    auto finish = [this] (bool commit)
    {
        if (editor == nullptr)
            return;
        const auto text = editor->getText();
        MessageManager::callAsync ([safe = Component::SafePointer<DragNumber> (this), commit, text]
        {
            if (safe == nullptr)
                return;
            safe->editor.reset();
            if (commit && text.containsAnyOf ("0123456789"))
                safe->setValue (text.getDoubleValue(), true);
            safe->repaint();
        });
    };

    editor->onReturnKey = [finish] { finish (true); };
    editor->onEscapeKey = [finish] { finish (false); };
    editor->onFocusLost = [finish] { finish (true); };
}

void DragNumber::resized()
{
    if (editor != nullptr)
        editor->setBounds (getLocalBounds());
}

//==============================================================================
TransportIcon::TransportIcon (Shape s, Colour on) : Button ({}), shape (s), onColour (on)
{
    setWantsKeyboardFocus (false);
}

void TransportIcon::mouseDown (const MouseEvent& e)
{
    if (e.mods.isPopupMenu() && onRightClick)
    {
        onRightClick();
        return;
    }
    Button::mouseDown (e);
}

void TransportIcon::mouseUp (const MouseEvent& e)
{
    if (e.mods.isPopupMenu() && onRightClick)
        return;
    Button::mouseUp (e);
}

void TransportIcon::paintButton (Graphics& g, bool highlighted, bool down)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const bool on = getToggleState();

    if (shape == Shape::record && on)
    {
        // Recording: a solid red button with a slow pulse, unmistakable next to Play.
        const double phase = std::sin (Time::getMillisecondCounterHiRes() * MathConstants<double>::twoPi / 1100.0);
        const float glow = 0.80f + 0.20f * (float) phase;
        g.setColour (onColour.withMultipliedBrightness (glow));
        g.fillRoundedRectangle (r, 2.0f);
        g.setColour (Colours::white.withAlpha (0.65f + 0.35f * glow));
        g.fillEllipse (r.withSizeKeepingCentre (12.0f, 12.0f));
        return;
    }

    g.setColour (on ? onColour.withAlpha (0.18f) : (highlighted ? theme::controlHi : theme::control));
    if (down) g.setColour (theme::controlHi.darker (0.1f));
    g.fillRoundedRectangle (r, 2.0f);
    g.setColour (theme::border);
    g.drawRoundedRectangle (r, 2.0f, 1.0f);

    auto icon = r.withSizeKeepingCentre (12.0f, 12.0f);
    g.setColour (on ? onColour : theme::text);

    switch (shape)
    {
        case Shape::play:
        {
            Path p;
            p.addTriangle (icon.getX() + 1.0f, icon.getY(), icon.getX() + 1.0f, icon.getBottom(), icon.getRight(), icon.getCentreY());
            g.fillPath (p);
            break;
        }
        case Shape::stop:
            g.fillRect (icon.reduced (1.0f));
            break;
        case Shape::record:
            g.setColour (on ? onColour : theme::record.withSaturation (0.35f));
            g.fillEllipse (icon);
            break;
    }

    if (badge > 0)
    {
        // Count-in bars, in the corner.
        auto b = Rectangle<float> (r.getRight() - 12.0f, r.getY() + 1.0f, 11.0f, 11.0f);
        g.setColour (theme::record);
        g.fillEllipse (b);
        g.setColour (Colours::white);
        g.setFont (theme::font (9.5f, true));
        g.drawText (String (badge), b, Justification::centred, false);
    }
}

//==============================================================================
TransportBar::TransportBar (AppContext& c) : ctx (c)
{
    for (auto* b : { (Button*) &playButton, (Button*) &stopButton, (Button*) &recordButton })
        addAndMakeVisible (b);

    playButton.setTooltip ("Play from the start marker  (Space)");
    stopButton.setTooltip ("Stop. Press again to go back to the start  (Space)");
    recordButton.setTooltip ("Record on armed tracks  (R)");

    playButton.onClick = [this] { ctx.engine.play(); };
    stopButton.onClick = [this] { ctx.engine.stop(); };
    recordButton.onClick = [this] { record(); };

    styleToggle (clickButton, "Click", theme::accent, "Metronome  (C)");
    clickButton.onClick = [this]
    {
        ctx.engine.metronomeOn = ! ctx.engine.metronomeOn.load();
        ctx.settings.setValue ("metronome", ctx.engine.metronomeOn.load());
    };
    addAndMakeVisible (clickButton);

    // The arrow next to Click: metronome and count-in settings. (Right-clicking record too.)
    clickMenuButton.setButtonText (String (CharPointer_UTF8 ("\xe2\x96\xbe")));
    clickMenuButton.setTooltip ("Metronome and count-in");
    clickMenuButton.setConnectedEdges (Button::ConnectedOnLeft);
    clickButton.setConnectedEdges (Button::ConnectedOnRight);
    clickMenuButton.onClick = [this] { showClickMenu (clickMenuButton); };
    addAndMakeVisible (clickMenuButton);
    recordButton.onRightClick = [this] { showClickMenu (recordButton); };
    applyCountIn();

    styleToggle (loopButton, "Loop", theme::accent, "Loop the bracketed region  (L)");
    loopButton.onClick = [this]
    {
        ctx.edit.loopEnabled = ! ctx.edit.loopEnabled;
        ctx.edit.changed();
    };
    addAndMakeVisible (loopButton);

    styleToggle (followButton, "Follow", theme::accent, "Keep the playhead in view while playing. Off: scroll anywhere while it plays  (F)");
    followButton.onClick = [this]
    {
        ctx.setFollowPlayhead (! ctx.followPlayhead);
        followButton.setToggleState (ctx.followPlayhead, dontSendNotification);
    };
    addAndMakeVisible (followButton);

    backToAutomation.setButtonText (String::fromUTF8 ("\xe2\x86\xba Automation"));
    backToAutomation.setWantsKeyboardFocus (false);
    backToAutomation.setColour (TextButton::buttonColourId, theme::accent.withAlpha (0.85f));
    backToAutomation.setColour (TextButton::textColourOffId, theme::textDark);
    backToAutomation.onClick = [this]
    {
        ctx.edit.reenableAutomation();
        ctx.edit.sendChangeMessage();
    };
    addChildComponent (backToAutomation);

    backToArrangement.setWantsKeyboardFocus (false);
    backToArrangement.setColour (TextButton::buttonColourId, theme::accent);
    backToArrangement.setColour (TextButton::textColourOffId, theme::textDark);
    backToArrangement.setTooltip ("Tracks you launched launch clips on play those instead of the arrangement. "
                                  "Click to stop the clips and hear the arrangement again.");
    backToArrangement.onClick = [this] { ctx.engine.backToArrangement(); };
    addChildComponent (backToArrangement);

    tempo.suffix = " BPM";
    tempo.onChange = [this] (double v) { ctx.engine.changeTempo (ctx.engine.getHereBeats(), v); };   // (waits for a bar while loops play)
    sigNum.onChange = [this] (double v) { ctx.edit.timeSigNum = (int) v; ctx.edit.changed(); };
    sigDen.onChange = [this] (double v)
    {
        // Only sensible denominators.
        int d = (int) v;
        d = d <= 2 ? 2 : d <= 4 ? 4 : d <= 8 ? 8 : 16;
        sigDen.setValue (d, false);
        ctx.edit.timeSigDen = d;
        ctx.edit.changed();
    };
    for (auto* n : { &tempo, &sigNum, &sigDen })
        addAndMakeVisible (n);

    for (auto* l : { &position, &time })
    {
        l->setFont (theme::font (15.0f));
        l->setJustificationType (Justification::centred);
        l->setColour (Label::backgroundColourId, theme::lane);
        l->setColour (Label::outlineColourId, theme::border);
        addAndMakeVisible (l);
    }
    position.setTooltip ("Bar . beat . sixteenth");

    for (auto* b : { &arrangeButton, &sessionButton, &loopsButton, &mixButton })
    {
        b->setClickingTogglesState (false);
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }
    styleToggle (notesButton, "Comments", theme::accent, "Comments on this song and its tracks  (Cmd/Ctrl+Shift+N)");
    notesButton.onClick = [this] { if (ctx.notes != nullptr) ctx.notes->showWindow(); };
    addAndMakeVisible (notesButton);
    arrangeButton.setTooltip ("Arrangement  (Tab)");
    sessionButton.setTooltip ("Launch: a grid of clips to launch  (Tab)");
    loopsButton.setTooltip ("Looper: record loops and layer them, each with its own length");
    mixButton.setTooltip ("Mixer  (Shift+Tab)");
    arrangeButton.onClick = [this] { if (onViewChange) onViewChange (MainView::arrange); };
    sessionButton.onClick = [this] { if (onViewChange) onViewChange (MainView::session); };
    loopsButton.onClick   = [this] { if (onViewChange) onViewChange (MainView::loops); };
    mixButton.onClick     = [this] { if (onViewChange) onViewChange (MainView::mixer); };
    setView (MainView::arrange);

    cpu.setFont (theme::font (12.0f));
    cpu.setColour (Label::textColourId, theme::textDim);
    cpu.setJustificationType (Justification::centredRight);
    addAndMakeVisible (cpu);

    deviceButton.setTooltip ("Audio / MIDI settings");
    deviceButton.onClick = [this] { if (onOpenSettings) onOpenSettings(); };
    deviceButton.setColour (TextButton::buttonColourId, theme::panelRaised);
    addAndMakeVisible (deviceButton);

    refresh();
}

void TransportBar::record()
{
    // Nothing armed? Arm the selected track, so record "just works". Not while you're launching
    // clips: then Record records every track's launches (docs/launch.md), and arming one track
    // would record only that one. Nor in the Looper, where Record prints the rings (docs/looper.md).
    bool anyArmed = false;
    for (auto& t : ctx.edit.tracks)
        anyArmed = anyArmed || t->arm.load();
    const bool launching = ctx.edit.hasSessionClips() && (sessionButton.getToggleState() || ctx.engine.isSessionActive());

    const bool printing = ctx.engine.printWhenRecording.load() && ! ctx.edit.rings().empty();
    if (! anyArmed && ! launching && ! printing && ! ctx.engine.isRecording())
    {
        if (auto t = ctx.edit.findTrack (ctx.selection.trackId); t != nullptr && t->holdsClips())
        {
            t->arm = true;
            ctx.edit.touched();
        }
    }

    ctx.engine.toggleRecord();
}

void TransportBar::setView (MainView v)
{
    arrangeButton.setToggleState (v == MainView::arrange, dontSendNotification);
    sessionButton.setToggleState (v == MainView::session, dontSendNotification);
    loopsButton.setToggleState (v == MainView::loops, dontSendNotification);
    mixButton.setToggleState (v == MainView::mixer, dontSendNotification);
}

bool TransportBar::isInterestedInDragSource (const SourceDetails& d)
{
    return ctx.clipDrag != nullptr && d.description.toString() == ClipDrag::description;
}

void TransportBar::itemDragMove (const SourceDetails& d)
{
    if (arrangeButton.getBounds().contains (d.localPosition))      dragOver = MainView::arrange;
    else if (sessionButton.getBounds().contains (d.localPosition)) dragOver = MainView::session;
    else if (loopsButton.getBounds().contains (d.localPosition))   dragOver = MainView::loops;
    else                                                           dragOver.reset();
}

void TransportBar::applyCountIn()
{
    const bool on = ctx.settings.getBoolValue ("countIn", false);
    const int bars = jlimit (1, 4, ctx.settings.getIntValue ("countInBars", 1));
    ctx.engine.countInBars = on ? bars : 0;
    recordButton.setBadge (on ? bars : 0);
    recordButton.setTooltip (on ? "Record on armed tracks, after a " + String (bars) + "-bar" + " count-in  (R; right-click to change)"
                                : String ("Record on armed tracks  (R; right-click for a count-in)"));
}

void TransportBar::showClickMenu (Component& target)
{
    const bool on = ctx.settings.getBoolValue ("countIn", false);
    const int bars = jlimit (1, 4, ctx.settings.getIntValue ("countInBars", 1));
    PopupMenu m;
    m.addItem (1, "Metronome", true, ctx.engine.metronomeOn.load());
    m.addSeparator();
    m.addSectionHeader ("Count-in (recording from a stop)");
    m.addItem (10, "Off", true, ! on);
    for (int b : { 1, 2, 4 })
        m.addItem (10 + b, String (b) + (b == 1 ? " bar" : " bars"), true, on && bars == b);
    Component::SafePointer<TransportBar> safe (this);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&target), [safe] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto& s = safe->ctx.settings;
        if (r == 1)
        {
            safe->ctx.engine.metronomeOn = ! safe->ctx.engine.metronomeOn.load();
            s.setValue ("metronome", safe->ctx.engine.metronomeOn.load());
        }
        else if (r == 10)
            s.setValue ("countIn", false);
        else
        {
            s.setValue ("countIn", true);
            s.setValue ("countInBars", r - 10);
        }
        safe->applyCountIn();
    });
}

void TransportBar::refresh()
{
    auto& e = ctx.edit;
    auto& eng = ctx.engine;

    const bool counting = eng.isCountingIn();
    playButton.setToggleState (eng.isPlaying(), dontSendNotification);
    recordButton.setToggleState (eng.isRecording() || counting, dontSendNotification);

    const bool rec = eng.isRecording() || counting;
    if (rec)
        recordButton.repaint();   // the pulse
    if (rec != showingRecording)
    {
        showingRecording = rec;
        for (auto* l : { &position, &time })
        {
            l->setColour (Label::textColourId, rec ? theme::record.brighter (0.25f) : theme::text);
            l->setColour (Label::outlineColourId, rec ? theme::record : theme::border);
        }
        repaint();
    }
    clickButton.setToggleState (eng.metronomeOn.load(), dontSendNotification);
    if (ctx.notes != nullptr)
    {
        // "Comments 3": lit when someone left something you haven't read.
        const int unread = ctx.notes->unreadCount();
        const int total = (int) ctx.notes->getNotes().size();
        const auto problem = ctx.notes->getSyncProblem();
        const auto text = problem.isNotEmpty() ? String ("Comments offline")
                        : unread > 0 ? "Comments " + String (unread) + " new" : total > 0 ? "Comments " + String (total) : String ("Comments");
        if (notesButton.getButtonText() != text)
            notesButton.setButtonText (text);
        const auto tip = problem.isNotEmpty() ? problem : String ("Comments on this song and its tracks  (Cmd/Ctrl+Shift+N)");
        if (notesButton.getTooltip() != tip)
            notesButton.setTooltip (tip);
        notesButton.setToggleState (unread > 0, dontSendNotification);
    }
    loopButton.setToggleState (e.loopEnabled, dontSendNotification);
    followButton.setToggleState (ctx.followPlayhead, dontSendNotification);

    {
        const auto overridden = e.describeOverridden();
        const bool session = eng.isSessionActive();
        if (overridden.isEmpty() != ! backToAutomation.isVisible() || session != backToArrangement.isVisible())
        {
            backToAutomation.setVisible (overridden.isNotEmpty());
            backToArrangement.setVisible (session);
            resized();
        }
        const auto tip = "Back to automation: you moved controls that have lanes (" + overridden
                         + "), so they play as you set them. Click to put every lane back in charge.";
        if (overridden.isNotEmpty() && backToAutomation.getTooltip() != tip)
            backToAutomation.setTooltip (tip);
    }

    // While loops play, a new tempo waits for them to be fitted to it, and for a bar.
    tempo.setValue (eng.isTempoWaiting() ? eng.getWaitingTempo() : e.tempoAt (eng.getHereBeats()), false);
    tempo.setWaiting (eng.isTempoWaiting());
    if (const String tip = eng.isTempoWaiting() ? "The loops are being fitted to this tempo. It changes on a bar, in a moment." : ""; tempo.getTooltip() != tip)
        tempo.setTooltip (tip);
    sigNum.setValue (e.timeSigNum, false);
    sigDen.setValue (e.timeSigDen, false);

    const double beats = eng.isPlaying() ? eng.getPlayheadBeats() : e.insertMarker;
    const double beatLen = 4.0 / e.timeSigDen;
    const int bar = (int) std::floor (beats / e.beatsPerBar());
    const double inBar = beats - bar * e.beatsPerBar();
    const int beat = (int) std::floor (inBar / beatLen);
    const int sixteenth = (int) std::floor ((inBar - beat * beatLen) / 0.25);
    if (counting)
        position.setText ("In  " + String (eng.getCountInBeatsLeft()), dontSendNotification);
    else
        position.setText (String (bar + 1) + "." + String (beat + 1) + "." + String (sixteenth + 1), dontSendNotification);

    const double seconds = e.tempoMap().secondsAt (beats);
    const int mins = (int) (seconds / 60.0);
    time.setText (String (mins) + ":" + String (seconds - mins * 60.0, 3).paddedLeft ('0', 6), dontSendNotification);

    if (++refreshCounter % 15 == 0)
    {
        cpu.setText ("CPU " + String (roundToInt (eng.getCpuUsage() * 100.0)) + "%", dontSendNotification);
        updateDeviceButton();
    }
}

void TransportBar::updateDeviceButton()
{
    auto* d = ctx.engine.deviceManager.getCurrentAudioDevice();
    const bool narrow = deviceButton.getWidth() < 150;
    const auto name = d != nullptr ? d->getName() + "  " + String (d->getCurrentSampleRate() / 1000.0, 1) + "k / "
                                         + String (d->getCurrentBufferSizeSamples())
                                   : String ("No audio device");
    deviceButton.setButtonText (! narrow ? name : d != nullptr ? "Audio" : "No audio");
    deviceButton.setTooltip (narrow ? "Audio / MIDI settings  (" + name + ")" : String ("Audio / MIDI settings"));
    deviceButton.setColour (TextButton::textColourOffId, d != nullptr ? theme::textDim : theme::record);
}

void TransportBar::paint (Graphics& g)
{
    g.fillAll (theme::panel);
    if (showingRecording)
    {
        // A red edge under the whole transport while recording.
        g.setColour (theme::record);
        g.fillRect (0, getHeight() - 3, getWidth(), 3);
    }
    else
    {
        g.setColour (theme::border);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    }

    g.setColour (theme::textDim);
    g.setFont (theme::font (14.0f));
    g.drawText ("/", sigNum.getBounds().withX (sigNum.getRight()).withWidth (10), Justification::centred);
}

void TransportBar::resized()
{
    auto r = getLocalBounds().reduced (8, 7);

    // What gives way, in this order, until the rest fits. Play, Stop, Record, Loop, the position, the
    // tempo and the view buttons always stay: the window can't get narrower than they need.
    int deviceWidth = 230, commentsWidth = 118;
    bool showTime = true, showFollow = true, showCpu = true, shortBack = false, tightViews = false;
    const bool toAutomation = backToAutomation.isVisible(), toArrangement = backToArrangement.isVisible();

    auto automationWidth  = [&] { return shortBack ? 60 : 100; };
    auto arrangementWidth = [&] { return shortBack ? 78 : 134; };
    auto clusterWidth = [&] { return 34 * 3 + 4 + 8 + 48 + 12 + 92 + (showFollow ? 4 + 58 : 0) + (showTime ? 6 + 110 : 0); };
    auto spare = [&]
    {
        const int left = 92 + 8 + 30 + 10 + 30 + 12 + 44 + 18 + 10 + (toAutomation ? automationWidth() + 6 : 0)
                         + (toArrangement ? arrangementWidth() + 6 : 0);
        const int right = (deviceWidth > 0 ? deviceWidth + 8 : 0) + (showCpu ? 62 + 12 : 0) + (tightViews ? 36 + 54 + 54 + 58 : 48 + 64 + 64 + 66)
                          + (commentsWidth > 0 ? 12 + commentsWidth : 0) + 8;
        return r.getWidth() - left - clusterWidth() - right;
    };

    // The interface's name first, then the time in minutes, Follow (F and the View menu still have it)
    // and the CPU, then shorter words, then the buttons the menus have too.
    deviceWidth = jlimit (150, 230, deviceWidth + spare());
    if (spare() < 0) showTime = false;
    if (spare() < 0) showFollow = false;
    if (spare() < 0) showCpu = false;
    if (spare() < 0) shortBack = true;
    if (spare() < 0) commentsWidth = 90;
    if (spare() < 0) deviceWidth = 64;
    if (spare() < 0) commentsWidth = 0;
    if (spare() < 0) deviceWidth = 0;
    if (spare() < 0) tightViews = true;

    tempo.setBounds (r.removeFromLeft (92));
    r.removeFromLeft (8);
    sigNum.setBounds (r.removeFromLeft (30));
    r.removeFromLeft (10);
    sigDen.setBounds (r.removeFromLeft (30));
    r.removeFromLeft (12);
    clickButton.setBounds (r.removeFromLeft (44));
    clickMenuButton.setBounds (r.removeFromLeft (18));
    r.removeFromLeft (10);
    backToAutomation.setButtonText (String::fromUTF8 (shortBack ? "\xe2\x86\xba Auto" : "\xe2\x86\xba Automation"));
    backToArrangement.setButtonText (shortBack ? String::fromUTF8 ("\xe2\x86\xba Arrange") : String ("Back to Arrangement"));
    if (toAutomation)
    {
        backToAutomation.setBounds (r.removeFromLeft (automationWidth()));
        r.removeFromLeft (6);
    }
    if (toArrangement)
    {
        backToArrangement.setBounds (r.removeFromLeft (arrangementWidth()));
        r.removeFromLeft (6);
    }

    deviceButton.setVisible (deviceWidth > 0);
    if (deviceWidth > 0)
    {
        deviceButton.setBounds (r.removeFromRight (deviceWidth));
        r.removeFromRight (8);
        updateDeviceButton();
    }
    cpu.setVisible (showCpu);
    if (showCpu)
    {
        cpu.setBounds (r.removeFromRight (62));
        r.removeFromRight (12);
    }
    mixButton.setBounds (r.removeFromRight (tightViews ? 36 : 48));
    loopsButton.setBounds (r.removeFromRight (tightViews ? 54 : 64));
    sessionButton.setBounds (r.removeFromRight (tightViews ? 54 : 64));
    arrangeButton.setBounds (r.removeFromRight (tightViews ? 58 : 66));
    notesButton.setVisible (commentsWidth > 0);
    if (commentsWidth > 0)
    {
        r.removeFromRight (12);
        notesButton.setBounds (r.removeFromRight (commentsWidth));
    }

    // transport cluster in the middle
    r.removeFromRight (8);
    time.setVisible (showTime);
    followButton.setVisible (showFollow);
    auto mid = r.withSizeKeepingCentre (jmin (r.getWidth(), clusterWidth()), r.getHeight());
    playButton.setBounds (mid.removeFromLeft (34));
    mid.removeFromLeft (2);
    stopButton.setBounds (mid.removeFromLeft (34));
    mid.removeFromLeft (2);
    recordButton.setBounds (mid.removeFromLeft (34));
    mid.removeFromLeft (8);
    loopButton.setBounds (mid.removeFromLeft (48));
    if (showFollow)
    {
        mid.removeFromLeft (4);
        followButton.setBounds (mid.removeFromLeft (58));
    }
    mid.removeFromLeft (12);
    position.setBounds (mid.removeFromLeft (92));
    if (showTime)
    {
        mid.removeFromLeft (6);
        time.setBounds (mid.removeFromLeft (110));
    }
}
} // namespace lathe
