// The Keys Sampler's panel: the sample's waveform with its start, end and loop, a keyboard showing
// the root and the key range, and the controls in sections. It looks like the other devices'
// panels (Device.cpp, SamplerPanel.cpp): the same header, raised sections and knobs.

#include "KeysSampler.h"
#include "../UI/Theme.h"

namespace lathe::devices
{
namespace
{
constexpr int kKnobW = 84, kKnobH = 100, kHeaderH = 56, kTitleH = 26, kPad = 12;
constexpr int kWaveH = 96, kKeysH = 46, kStatusH = 30;

class KeysSamplerEditor : public AudioProcessorEditor,
                          public FileDragAndDropTarget,
                          private Timer
{
public:
    explicit KeysSamplerEditor (KeysSampler& k) : AudioProcessorEditor (k), device (k)
    {
        loadButton.setWantsKeyboardFocus (false);
        loadButton.setTooltip ("Choose a sample: WAV, AIFF, FLAC, MP3 or Ogg, up to 60 seconds");
        loadButton.onClick = [this] { chooseFile(); };
        addAndMakeVisible (loadButton);

        const auto list = device.presets();
        for (int i = 0; i < (int) list.size(); ++i)
            presetBox.addItem (list[(size_t) i].name, i + 1);
        presetBox.setTooltip ("Settings to start from (the sample, its root, keys and loop stay as they are)");
        presetBox.onChange = [this] { if (presetBox.getSelectedId() > 0) pickPreset (presetBox.getSelectedId() - 1); };
        addAndMakeVisible (presetBox);
        for (auto* b : { &prevPreset, &nextPreset })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        prevPreset.setTooltip ("Previous preset");
        nextPreset.setTooltip ("Next preset");
        prevPreset.onClick = [this] { stepPreset (-1); };
        nextPreset.onClick = [this] { stepPreset (1); };

        const std::vector<std::pair<const char*, std::vector<std::pair<const char*, const char*>>>> layout {
            { "Sample", { { "start", "Start" }, { "end", "End" } } },
            { "Loop", { { "loop", "Loop" }, { "loopstart", "Start" }, { "loopend", "End" }, { "xfade", "Crossfade" } } },
            { "Keys", { { "root", "Root" }, { "low", "Lowest" }, { "high", "Highest" } } },
            { "Pitch", { { "tune", "Tune" }, { "fine", "Fine" }, { "glide", "Glide" }, { "voices", "Voices" } } },
            { "Amp", { { "attack", "Attack" }, { "decay", "Decay" }, { "sustain", "Sustain" }, { "release", "Release" }, { "velocity", "Velocity" } } },
            { "Filter", { { "cutoff", "Cutoff" }, { "resonance", "Resonance" }, { "fenv", "Envelope" }, { "fattack", "Attack" },
                          { "fdecay", "Decay" }, { "fsustain", "Sustain" }, { "frelease", "Release" } } },
            { "Output", { { "level", "Level" } } } };
        static const std::map<String, String> tips {
            { "start", "Where in the sample notes start." }, { "end", "Where in the sample they stop (without a loop)." },
            { "loop", "Holds notes by playing the loop round and round while the key is down." },
            { "loopstart", "Where the loop starts." }, { "loopend", "Where the loop ends and jumps back to its start." },
            { "xfade", "Fades the end of the loop into its start, so the jump doesn't click." },
            { "root", "The note the sample plays as recorded. Guessed from its pitch when it's loaded." },
            { "low", "The lowest key it plays." }, { "high", "The highest key it plays." },
            { "tune", "Transposes every note, in semitones." }, { "fine", "Fine tuning, in cents." },
            { "glide", "Mono: slides from one note to the next in this time." },
            { "voices", "Poly plays chords; Mono plays one note at a time, with glide." },
            { "attack", "Fades each note in." }, { "decay", "How long it takes to fall to the sustain level." },
            { "sustain", "The level it holds at while the key is down." }, { "release", "How long it fades out after the key comes up." },
            { "velocity", "How much harder notes play louder. 0%: every note at the same level." },
            { "cutoff", "A low-pass filter. Open: no filter." }, { "resonance", "Rings at the cutoff." },
            { "fenv", "How far the filter envelope moves the cutoff: up (+) or down (-), up to six octaves." },
            { "fattack", "The filter envelope's attack." }, { "fdecay", "The filter envelope's decay." },
            { "fsustain", "Where the filter envelope holds while the key is down." }, { "frelease", "The filter envelope's release." },
            { "level", "The Keys Sampler's volume." } };
        for (auto& [title, controls] : layout)
        {
            auto& sec = *sections.add (new SectionView());
            sec.title = title;
            for (auto& [name, label] : controls)
            {
                auto& v = *sec.controls.add (new ControlView());
                v.control = name;
                v.label.setText (label, dontSendNotification);
                v.label.setJustificationType (Justification::centred);
                v.label.setFont (theme::font (12.5f));
                v.label.setColour (Label::textColourId, theme::textDim);
                v.tip = tips.at (name);
                v.label.setTooltip (v.tip);
                addAndMakeVisible (v.label);
                bindControl (v);
            }
        }

        int row1 = 0, row2 = 0;
        for (int i = 0; i < sections.size(); ++i)
            (i < 4 ? row1 : row2) += sections[i]->width() + (i == 0 || i == 4 ? 0 : kPad);
        const int w = kPad + jmax (row1, row2) + kPad;
        setSize (w, kHeaderH + 8 + kTitleH + kWaveH + 8 + kKeysH + 8 + 2 * (kTitleH + kKnobH) + kPad + kStatusH);
        syncPreset();
        updateDimmed();
        startTimerHz (30);
    }

    ~KeysSamplerEditor() override   { stopTimer(); }

    //==========================================================================
    void paint (Graphics& g) override
    {
        g.fillAll (theme::panel);
        auto header = getLocalBounds().removeFromTop (kHeaderH);
        g.setColour (theme::header);
        g.fillRect (header);
        g.setColour (theme::border);
        g.drawHorizontalLine (kHeaderH - 1, 0.0f, (float) getWidth());
        g.setColour (theme::text);
        g.setFont (theme::font (16.0f, true));
        g.drawText (device.displayName, header.reduced (kPad, 8).withRight (loadButton.getX() - 10), Justification::centredLeft, true);

        paintWave (g);
        paintKeys (g);

        for (auto* s : sections)
        {
            g.setColour (theme::panelRaised);
            g.fillRoundedRectangle (s->bounds.toFloat(), 5.0f);
            g.setColour (theme::textDim);
            g.setFont (theme::font (12.5f, true));
            g.drawText (s->title, s->bounds.withHeight (kTitleH).reduced (10, 0), Justification::centredLeft, true);
        }

        // Automation dots, as on the other devices.
        for (auto* s : sections)
            for (auto* v : s->controls)
                if (v->autoState != 0)
                {
                    auto d = v->dot.toFloat();
                    if (v->autoState == 1)
                    {
                        g.setColour (theme::accent);
                        g.fillEllipse (d);
                    }
                    else
                    {
                        g.setColour (v->autoState == 2 ? theme::accent : theme::textDim);
                        g.drawEllipse (d.reduced (0.6f), 1.3f);
                    }
                }

        auto status = getLocalBounds().removeFromBottom (kStatusH).reduced (kPad, 0);
        const bool fresh = message.isNotEmpty() && Time::getMillisecondCounter() - messageTime < 12000;
        g.setColour (fresh && messageIsError ? theme::record : theme::textDim);
        g.setFont (theme::font (12.5f));
        g.drawText (fresh ? message : String ("Drop a sample here (WAV, AIFF, FLAC or MP3, up to 60 seconds). Click the keys to play it; "
                                              "right-click a key to make it the root or an end of the range."),
                    status, Justification::centredLeft, true);
    }

    void resized() override
    {
        auto header = getLocalBounds().removeFromTop (kHeaderH).reduced (kPad, 13);
        nextPreset.setBounds (header.removeFromRight (28));
        header.removeFromRight (2);
        presetBox.setBounds (header.removeFromRight (170));
        header.removeFromRight (2);
        prevPreset.setBounds (header.removeFromRight (28));
        header.removeFromRight (12);
        loadButton.setBounds (header.removeFromRight (120));

        auto body = getLocalBounds().withTrimmedTop (kHeaderH + 8).withTrimmedBottom (kStatusH).reduced (kPad, 0);
        infoBounds = body.removeFromTop (kTitleH + kWaveH);
        waveBounds = infoBounds.withTrimmedTop (kTitleH).reduced (10, 6);
        body.removeFromTop (8);
        keysBounds = body.removeFromTop (kKeysH);
        body.removeFromTop (8);
        auto row1 = body.removeFromTop (kTitleH + kKnobH);
        body.removeFromTop (kPad);
        auto row2 = body.removeFromTop (kTitleH + kKnobH);
        for (int i = 0; i < sections.size(); ++i)
        {
            auto& row = i < 4 ? row1 : row2;
            auto* s = sections[i];
            s->bounds = row.removeFromLeft (s->width());
            row.removeFromLeft (kPad);
            auto inner = s->bounds.withTrimmedTop (kTitleH);
            for (int c = 0; c < s->controls.size(); ++c)
            {
                auto& v = *s->controls[c];
                auto cell = Rectangle<int> (inner.getX() + c * kKnobW, inner.getY(), kKnobW, kKnobH);
                auto top = cell.removeFromTop (76);
                v.label.setBounds (cell.removeFromTop (18));
                v.dot = Rectangle<int> (top.getRight() - 13, top.getY() + 3, 7, 7);
                v.area = top;
                placeControl (v);
            }
        }
        peaksFor = {};   // the waveform's columns follow its width
    }

    //==========================================================================
    void mouseDown (const MouseEvent& e) override
    {
        const auto at = e.getEventRelativeTo (this).getPosition();
        dotStateAtDown = 0;
        for (auto* s : sections)
            for (auto* v : s->controls)
                if (v->autoState != 0 && v->dot.expanded (3).contains (at))
                    dotStateAtDown = v->autoState;

        if (e.eventComponent != this)
        {
            if (e.mods.isPopupMenu() && automationHooks().menu)
                for (auto* s : sections)
                    for (auto* v : s->controls)
                        if (v->owns (e.eventComponent))
                            automationHooks().menu (device, v->control, *e.eventComponent);
            return;
        }
        if (keysBounds.contains (at))
        {
            const int note = noteAt (at);
            if (note < 0)
                return;
            if (e.mods.isPopupMenu())
                showKeyMenu (note);
            else
                playKey (note, at);
            return;
        }
        if (infoBounds.contains (at))
        {
            if (e.mods.isPopupMenu())
            {
                showSampleMenu();
                return;
            }
            dragging = markerAt (at);
            if (dragging.isNotEmpty())
                if (auto* p = device.state.getParameter (dragging))
                    p->beginChangeGesture();
        }
    }

    void mouseDrag (const MouseEvent& e) override
    {
        const auto at = e.getEventRelativeTo (this).getPosition();
        if (auditioning >= 0)
        {
            const int note = noteAt (at);
            if (note >= 0 && note != auditioning)
            {
                device.audition (auditioning, false);
                playKey (note, at);
            }
            return;
        }
        if (dragging.isNotEmpty())
            if (auto* p = device.state.getParameter (dragging))
            {
                const float v = jlimit (0.0f, 1.0f, (float) (at.x - waveBounds.getX()) / (float) jmax (1, waveBounds.getWidth()));
                p->setValueNotifyingHost (p->convertTo0to1 (v));
                repaint();
            }
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (auditioning >= 0)
            device.audition (auditioning, false);
        auditioning = -1;
        if (dragging.isNotEmpty())
        {
            if (auto* p = device.state.getParameter (dragging))
                p->endChangeGesture();   // an undo step, as letting go of a knob
            dragging = {};
        }
        if (e.eventComponent != this && ! e.mods.isPopupMenu() && e.mouseWasClicked() && dotStateAtDown != 0 && automationHooks().clicked)
        {
            const auto at = e.getEventRelativeTo (this).getPosition();
            for (auto* s : sections)
                for (auto* v : s->controls)
                    if (v->dot.expanded (3).contains (at))
                        automationHooks().clicked (device, v->control, dotStateAtDown == 2);
        }
    }

    void mouseMove (const MouseEvent& e) override
    {
        const auto at = e.getEventRelativeTo (this).getPosition();
        setMouseCursor (e.eventComponent == this && markerAt (at).isNotEmpty() ? MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor);
    }

    //==========================================================================
    bool isInterestedInFileDrag (const StringArray& files) override
    {
        for (auto& f : files)
            if (sampler::isAudioFile (File (f)))
                return true;
        return false;
    }
    void fileDragEnter (const StringArray&, int, int) override   { dropping = true; repaint(); }
    void fileDragExit (const StringArray&) override              { dropping = false; repaint(); }

    void filesDropped (const StringArray& files, int, int) override
    {
        dropping = false;
        Array<File> list;
        for (auto& f : files)
            if (sampler::isAudioFile (File (f)))
                list.add (File (f));
        loadFiles (list);
    }

    void loadFiles (const Array<File>& files)
    {
        if (files.isEmpty())
            return;
        if (auto why = device.loadSample (files[0]); why.isNotEmpty())
            say (why, true);
        else
        {
            device.edited ("Keys Sampler: " + files[0].getFileName());
            say (files[0].getFileName() + " is on the Keys Sampler. " + device.rootGuessText()
                     + (files.size() > 1 ? " It plays one sample, so only the first was used." : ""),
                 false);
        }
        repaint();
    }

private:
    struct ControlView
    {
        String control, tip;
        int autoState = 0;
        bool dimmed = false;
        Rectangle<int> dot, area;
        Label label;
        std::unique_ptr<Slider> knob;
        std::unique_ptr<ComboBox> box;
        std::unique_ptr<TextButton> button;
        std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> knobAttachment;
        std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> boxAttachment;
        std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> buttonAttachment;
        Component* component() const   { return knob != nullptr ? (Component*) knob.get() : box != nullptr ? (Component*) box.get() : (Component*) button.get(); }
        bool owns (const Component* c) const
        {
            return c != nullptr && (c == knob.get() || c == box.get() || c == button.get() || (knob != nullptr && knob->isParentOf (c)));
        }
    };
    struct SectionView
    {
        String title;
        OwnedArray<ControlView> controls;
        Rectangle<int> bounds;
        int width() const   { return controls.size() * kKnobW; }
    };

    void bindControl (ControlView& v)
    {
        auto* param = device.state.getParameter (v.control);
        if (param == nullptr)
            return;
        if (dynamic_cast<AudioParameterBool*> (param) != nullptr)
        {
            v.button = std::make_unique<TextButton> (v.label.getText());
            v.button->setClickingTogglesState (true);
            v.button->setColour (TextButton::buttonOnColourId, theme::accent);
            v.button->setColour (TextButton::textColourOnId, theme::textDark);
            v.button->setTooltip (v.tip);
            v.button->addMouseListener (this, false);
            addAndMakeVisible (*v.button);
            v.label.setVisible (false);
            v.buttonAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (device.state, v.control, *v.button);
        }
        else if (auto* ch = dynamic_cast<AudioParameterChoice*> (param))
        {
            v.box = std::make_unique<ComboBox>();
            v.box->addItemList (ch->choices, 1);
            v.box->setTooltip (v.tip);
            v.box->addMouseListener (this, false);
            addAndMakeVisible (*v.box);
            v.boxAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (device.state, v.control, *v.box);
        }
        else
        {
            v.knob = std::make_unique<Slider> (Slider::RotaryHorizontalVerticalDrag, Slider::TextBoxBelow);
            v.knob->setColour (Slider::trackColourId, theme::accent);
            v.knob->setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
            v.knob->setColour (Slider::textBoxTextColourId, theme::text);
            v.knob->setColour (Slider::textBoxBackgroundColourId, Colours::transparentBlack);
            v.knob->setTextBoxStyle (Slider::TextBoxBelow, false, kKnobW - 6, 18);
            v.knob->setTooltip (v.tip);
            v.knob->setPopupMenuEnabled (false);
            v.knob->addMouseListener (this, false);
            addAndMakeVisible (*v.knob);
            v.knobAttachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (device.state, v.control, *v.knob);
            v.knob->setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
        }
    }

    void placeControl (ControlView& v)
    {
        if (v.knob != nullptr)
            v.knob->setBounds (v.area.reduced (6, 0));
        else if (v.box != nullptr)
            v.box->setBounds (v.area.withSizeKeepingCentre (kKnobW - 8, 26).translated (0, 6));
        else if (v.button != nullptr)
            v.button->setBounds (v.area.withSizeKeepingCentre (kKnobW - 12, 28).translated (0, 6));
    }

    //==========================================================================
    // The waveform: the sample, the part outside Start and End shaded, the loop marked.
    float xOf (float v) const   { return (float) waveBounds.getX() + (float) waveBounds.getWidth() * jlimit (0.0f, 1.0f, v); }

    void paintWave (Graphics& g)
    {
        auto info = infoBounds;
        g.setColour (theme::panelRaised);
        g.fillRoundedRectangle (info.toFloat(), 5.0f);
        if (dropping)
        {
            g.setColour (theme::accent);
            g.drawRoundedRectangle (info.toFloat().reduced (1.0f), 5.0f, 2.5f);
        }
        const auto sample = device.sample();
        const auto file = device.file();
        auto title = info.removeFromTop (kTitleH).reduced (10, 0);
        g.setColour (theme::text);
        g.setFont (theme::font (13.0f, true));
        const String head = sample != nullptr ? sample->name + "  " + sampler::lengthText (sample->seconds())
                          : file != File() ? file.getFileName() + " (missing)"
                          : String ("No sample");
        g.setColour (sample == nullptr && file != File() ? theme::record : theme::text);
        g.drawText (head, title, Justification::centredLeft, true);
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.5f));
        const String range = "Root " + keys::noteName (roundToInt (device.control ("root"))) + "   Keys "
                          + keys::noteName (roundToInt (device.control ("low"))) + " to " + keys::noteName (roundToInt (device.control ("high")));
        g.drawText (sample != nullptr || file != File() ? range : String ("Drop a sample here, or Load Sample..."), title, Justification::centredRight, true);

        const auto wave = waveBounds;
        g.setColour (theme::lane);
        g.fillRoundedRectangle (wave.toFloat(), 3.0f);
        if (sample == nullptr)
            return;

        // Columns of the loudest sample, one per pixel pair, worked out once per sample and width.
        const int cols = jmax (1, wave.getWidth() / 2);
        if (peaksFor != sample || (int) peaks.size() != cols)
        {
            peaksFor = sample;
            peaks.assign ((size_t) cols, 0.0f);
            const int n = sample->length();
            for (int c = 0; c < cols; ++c)
            {
                const int from = (int) ((int64) n * c / cols), to = jmax (from + 1, (int) ((int64) n * (c + 1) / cols));
                float peak = 0.0f;
                for (int ch = 0; ch < sample->audio.getNumChannels(); ++ch)
                    peak = jmax (peak, sample->audio.getMagnitude (ch, from, jmin (n, to) - from));
                peaks[(size_t) c] = jmin (1.0f, peak);
            }
            // Scaled to its loudest moment, so a quiet recording still shows its shape.
            const float loudest = *std::max_element (peaks.begin(), peaks.end());
            if (loudest > 1.0e-4f)
                for (auto& pk : peaks)
                    pk /= loudest;
        }
        const auto wf = wave.toFloat();
        const float colW = wf.getWidth() / (float) cols, mid = wf.getCentreY();
        g.setColour (theme::accent.withAlpha (0.85f));
        for (int c = 0; c < cols; ++c)
        {
            const float h = jmax (0.5f, peaks[(size_t) c] * (wf.getHeight() - 4.0f) * 0.5f);
            g.fillRect (wf.getX() + (float) c * colW, mid - h, jmax (1.0f, colW - 0.5f), 2.0f * h);
        }

        const float s0 = device.control ("start"), s1 = jmax (s0, device.control ("end"));
        g.setColour (theme::lane.withAlpha (0.7f));
        g.fillRect (wf.withRight (xOf (s0)));
        g.fillRect (wf.withLeft (xOf (s1)));
        const bool loop = device.control ("loop") >= 0.5f;
        if (loop)
        {
            const float l0 = jlimit (s0, s1, device.control ("loopstart")), l1 = jlimit (s0, s1, device.control ("loopend"));
            const float xf = jlimit (0.0f, 0.5f, device.control ("xfade")) * (l1 - l0);
            g.setColour (theme::accent.withAlpha (0.14f));
            g.fillRect (wf.withLeft (xOf (l0)).withRight (xOf (l1)));
            if (xf > 0.0f)
            {
                g.setColour (theme::accent.withAlpha (0.22f));
                g.fillRect (wf.withLeft (xOf (l1 - xf)).withRight (xOf (l1)));
            }
            g.setColour (theme::accent);
            for (auto v : { l0, l1 })
                g.fillRect (xOf (v) - 1.0f, wf.getY(), 2.0f, wf.getHeight());
            g.setFont (theme::font (11.0f, true));
            g.drawText ("LOOP", Rectangle<float> (xOf (l0) + 4.0f, wf.getY() + 2.0f, 40.0f, 14.0f), Justification::centredLeft, false);
        }
        g.setColour (theme::text);
        g.drawVerticalLine (roundToInt (xOf (s0)), wf.getY(), wf.getBottom());
        g.drawVerticalLine (jmin (wave.getRight() - 1, roundToInt (xOf (s1))), wf.getY(), wf.getBottom());
    }

    /** The marker under the mouse on the waveform: its parameter, or empty. Loop markers first. */
    String markerAt (Point<int> p) const
    {
        if (device.sample() == nullptr || ! waveBounds.expanded (0, 4).contains (p))
            return {};
        StringArray order;
        if (device.control ("loop") >= 0.5f)
            order.addArray ({ "loopstart", "loopend" });
        order.addArray ({ "start", "end" });
        String best;
        float bestDist = 7.0f;
        for (auto& id : order)
        {
            const float d = std::abs (xOf (device.control (id)) - (float) p.x);
            if (d < bestDist)
            {
                bestDist = d;
                best = id;
            }
        }
        return best;
    }

    //==========================================================================
    // The keyboard: every key, the ones it plays brighter, the root marked, what sounds lit.
    static bool isBlack (int note)   { const int k = note % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }
    static int whiteIndex (int note)   { static const int w[] { 0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6 }; return (note / 12) * 7 + w[note % 12]; }
    static constexpr int kWhites = 75;   // in 0..127

    Rectangle<float> keyRect (int note) const
    {
        const float ww = (float) keysBounds.getWidth() / (float) kWhites;
        const float x = (float) keysBounds.getX() + (float) whiteIndex (note) * ww;
        if (! isBlack (note))
            return { x, (float) keysBounds.getY(), ww, (float) keysBounds.getHeight() };
        const float bw = ww * 0.62f;
        return { x - bw * 0.5f, (float) keysBounds.getY(), bw, (float) keysBounds.getHeight() * 0.6f };
    }

    int noteAt (Point<int> p) const
    {
        for (int pass = 0; pass < 2; ++pass)   // black keys sit on top
            for (int n = 0; n < 128; ++n)
                if (isBlack (n) == (pass == 0) && keyRect (n).contains (p.toFloat()))
                    return n;
        return -1;
    }

    bool isSounding (int note) const
    {
        return ((device.sounding[(size_t) (note / 64)].load (std::memory_order_relaxed) >> (note % 64)) & 1) != 0
               || note == auditioning;
    }

    void paintKeys (Graphics& g)
    {
        const int root = roundToInt (device.control ("root")), lo = roundToInt (device.control ("low")), hi = roundToInt (device.control ("high"));
        const bool any = device.sample() != nullptr;
        for (int pass = 0; pass < 2; ++pass)
            for (int n = 0; n < 128; ++n)
            {
                if (isBlack (n) != (pass == 1))
                    continue;
                const auto r = keyRect (n);
                const bool in = n >= lo && n <= hi;
                Colour c = isBlack (n) ? (in ? theme::panel : theme::panel.withAlpha (0.6f))
                                       : (in ? theme::text.withAlpha (any ? 0.85f : 0.5f) : theme::textDim.withAlpha (0.35f));
                if (isSounding (n))
                    c = theme::accent;
                g.setColour (c);
                g.fillRect (r.reduced (isBlack (n) ? 0.0f : 0.5f, 0.0f));
                if (! isBlack (n))
                {
                    g.setColour (theme::panel);
                    g.drawVerticalLine (roundToInt (r.getRight()), r.getY(), r.getBottom());
                }
                if (n == root)
                {
                    const float d = jmin (8.0f, r.getWidth() - 2.0f);
                    g.setColour (isSounding (n) ? theme::textDark : theme::accent);
                    g.fillEllipse (r.getCentreX() - d * 0.5f, r.getBottom() - d - (isBlack (n) ? 3.0f : 14.0f), d, d);
                }
                if (n % 12 == 0)
                {
                    g.setColour (theme::textDark.withAlpha (in ? 0.8f : 0.5f));
                    g.setFont (theme::font (9.5f));
                    g.drawText (keys::noteName (n), r.withTrimmedTop (r.getHeight() - 13.0f).expanded (6.0f, 0.0f), Justification::centred, false);
                }
            }
    }

    void playKey (int note, Point<int> at)
    {
        const auto r = keyRect (note);
        const float vel = jlimit (0.2f, 1.0f, 0.25f + 0.75f * ((float) at.y - r.getY()) / jmax (1.0f, r.getHeight()));
        device.audition (note, true, vel);
        auditioning = note;
        if (device.sample() == nullptr && device.file() == File())
            say ("There's no sample yet: drop one here, or Load Sample...", false);
        else if (note < roundToInt (device.control ("low")) || note > roundToInt (device.control ("high")))
            say (keys::noteName (note) + " is outside the key range, so it's silent.", false);
        repaint();
    }

    void setNote (const char* id, int note, const String& what)
    {
        if (auto* p = device.state.getParameter (id))
        {
            p->setValueNotifyingHost (p->convertTo0to1 ((float) note));
            device.edited ("Keys Sampler: " + what + " " + keys::noteName (note));
        }
    }

    void showKeyMenu (int note)
    {
        const auto name = keys::noteName (note);
        PopupMenu m;
        m.addSectionHeader (name + " (" + String (note) + ")");
        m.addItem (1, "Make " + name + " the Root", roundToInt (device.control ("root")) != note);
        m.addItem (2, "Make " + name + " the Lowest Key", note <= roundToInt (device.control ("high")));
        m.addItem (3, "Make " + name + " the Highest Key", note >= roundToInt (device.control ("low")));
        m.addItem (4, "Play Every Key", roundToInt (device.control ("low")) != 0 || roundToInt (device.control ("high")) != 127);
        Component::SafePointer<KeysSamplerEditor> self (this);
        m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (keyRect (note).toNearestInt())), [self, note] (int r)
        {
            if (self == nullptr || r == 0)
                return;
            if (r == 1)
                self->setNote ("root", note, "root");
            else if (r == 2)
                self->setNote ("low", note, "lowest key");
            else if (r == 3)
                self->setNote ("high", note, "highest key");
            else if (r == 4)
            {
                self->device.setControl ("low", 0.0f);
                self->device.setControl ("high", 127.0f);
                self->device.edited ("Keys Sampler: every key");
            }
            self->repaint();
        });
    }

    void showSampleMenu()
    {
        const auto file = device.file();
        PopupMenu m;
        m.addItem (1, file != File() ? "Replace Sample..." : "Load Sample...");
        m.addItem (2, "Clear", file != File());
       #if JUCE_MAC
        m.addItem (3, "Show in Finder", file.existsAsFile());
       #else
        m.addItem (3, "Show in Explorer", file.existsAsFile());
       #endif
        m.addSeparator();
        m.addItem (4, "Guess the Root Again", device.sample() != nullptr);
        Component::SafePointer<KeysSamplerEditor> self (this);
        m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (infoBounds)), [self] (int r)
        {
            if (self == nullptr || r == 0)
                return;
            auto& d = self->device;
            if (r == 1)
                self->chooseFile();
            else if (r == 2)
            {
                d.clearSample();
                d.edited ("Keys Sampler: cleared the sample");
            }
            else if (r == 3)
                d.file().revealToUser();
            else if (r == 4)
            {
                if (d.guessRootAgain())
                    d.edited ("Keys Sampler: root " + keys::noteName (roundToInt (d.control ("root"))));
                self->say (d.rootGuessText(), false);
            }
            self->repaint();
        });
    }

    void chooseFile()
    {
        chooser = std::make_unique<FileChooser> ("Choose a sample for the Keys Sampler", device.file().getParentDirectory(),
                                                 "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
        Component::SafePointer<KeysSamplerEditor> self (this);
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [self] (const FileChooser& fc)
        {
            if (self != nullptr && fc.getResult() != File())
                self->loadFiles ({ fc.getResult() });
        });
    }

    //==========================================================================
    void pickPreset (int index)
    {
        device.setCurrentProgram (index);   // an undo step
        syncPreset();
    }

    void stepPreset (int delta)
    {
        const int n = device.getNumPrograms();
        if (n > 0)
            pickPreset (((device.getCurrentProgram() + delta) % n + n) % n);
    }

    void syncPreset()
    {
        // A menu reports a pick a moment later (asynchronously), so
        // the panel's timer must only follow the device when its preset has changed, or it puts the
        // old one back in that moment and the pick is lost (likely in a busy song).
        if (const int p = device.getCurrentProgram(); p != shownPreset)
        {
            shownPreset = p;
            presetBox.setSelectedId (p + 1, dontSendNotification);
        }
    }

    void say (const String& text, bool isError)
    {
        message = text;
        messageIsError = isError;
        messageTime = Time::getMillisecondCounter();
        if (auto& hook = keysSamplerHooks().showStatus)
            hook (text);
        repaint();
    }

    /** Controls that do nothing just now (Glide in Poly, the loop's with the loop off) greyed out. */
    void updateDimmed()
    {
        for (auto* s : sections)
            for (auto* v : s->controls)
            {
                const bool dim = ! device.isControlActive (v->control);
                if (dim != v->dimmed)
                {
                    v->dimmed = dim;
                    if (auto* c = v->component())
                        c->setAlpha (dim ? 0.4f : 1.0f);
                    v->label.setAlpha (dim ? 0.5f : 1.0f);
                }
            }
    }

    void timerCallback() override
    {
        // Follow automation and the assistant: show what plays (unless the control is being moved).
        bool dirty = false;
        for (auto* s : sections)
            for (auto* v : s->controls)
            {
                const float now = device.get (v->control.toRawUTF8());
                if (v->knob != nullptr && ! v->knob->isMouseButtonDown() && std::abs (v->knob->getValue() - now) > 1.0e-6)
                    v->knob->setValue (now, dontSendNotification);
                else if (v->box != nullptr && ! v->box->isPopupActive() && v->box->getSelectedItemIndex() != roundToInt (now))
                    v->box->setSelectedItemIndex (roundToInt (now), dontSendNotification);
                else if (v->button != nullptr && v->button->getToggleState() != (now >= 0.5f))
                    v->button->setToggleState (now >= 0.5f, dontSendNotification);
                const int st = automationHooks().state ? automationHooks().state (device, v->control) : 0;
                if (st != v->autoState)
                {
                    v->autoState = st;
                    dirty = true;
                }
            }
        updateDimmed();
        if (presetBox.getSelectedId() != device.getCurrentProgram() + 1 && ! presetBox.isPopupActive())
            syncPreset();

        // The waveform and keyboard follow the sample, its markers, and what's playing.
        String sig;
        sig << String::toHexString ((pointer_sized_int) device.sample().get()) << device.file().getFileName()
            << (int64) device.sounding[0].load() << "/" << (int64) device.sounding[1].load();
        for (auto* id : { "start", "end", "loop", "loopstart", "loopend", "xfade", "root", "low", "high" })
            sig << " " << device.control (id);
        const bool expired = message.isNotEmpty() && Time::getMillisecondCounter() - messageTime >= 12000 && ! messageCleared;
        if (dirty || sig != signature || expired)
        {
            signature = sig;
            messageCleared = message.isNotEmpty() && Time::getMillisecondCounter() - messageTime >= 12000;
            repaint();
        }
        if (message.isNotEmpty() && Time::getMillisecondCounter() - messageTime < 12000)
            messageCleared = false;
    }

    KeysSampler& device;
    TextButton loadButton { "Load Sample..." }, prevPreset { "<" }, nextPreset { ">" };
    ComboBox presetBox;
    int shownPreset = -2;   // the preset the menu was last set to show
    OwnedArray<SectionView> sections;
    Rectangle<int> infoBounds, waveBounds, keysBounds;
    std::vector<float> peaks;
    std::shared_ptr<const sampler::Sample> peaksFor;
    String dragging;
    int auditioning = -1, dotStateAtDown = 0;
    bool dropping = false, messageIsError = false, messageCleared = true;
    String message, signature;
    uint32 messageTime = 0;
    std::unique_ptr<FileChooser> chooser;
};
} // namespace

AudioProcessorEditor* KeysSampler::createEditor()
{
    return new KeysSamplerEditor (*this);
}
} // namespace lathe::devices
