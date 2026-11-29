// The Drum Sampler's panel: a 4 x 4 grid of pads, and the picked pad's controls. It looks like
// the other devices' panels (Device.cpp): the same header, raised sections and knobs.

#include "Sampler.h"
#include "../UI/Theme.h"

namespace lathe::devices
{
namespace
{
using namespace sampler;

constexpr int kKnobW = 84, kKnobH = 100, kHeaderH = 56, kTitleH = 26, kPad = 12;
constexpr int kPadW = 96, kPadH = 70, kPadGap = 6;
constexpr int kGridW = 4 * kPadW + 3 * kPadGap, kGridH = 4 * kPadH + 3 * kPadGap;
constexpr int kWaveH = 74;

/** Copy and Paste between pads (and between Drum Samplers). */
DrumSampler::Clip& clipboard()
{
    static DrumSampler::Clip c;
    return c;
}

bool hasClipboard()   { return clipboard().sample != nullptr || ! clipboard().values.empty(); }

class SamplerEditor : public AudioProcessorEditor,
                      public FileDragAndDropTarget,
                      private Timer
{
public:
    explicit SamplerEditor (DrumSampler& d) : AudioProcessorEditor (d), device (d)
    {
        kitBox.setTextWhenNothingSelected ("Kits");
        kitBox.setTooltip ("Load a kit: Lathe's starter kits, then yours");
        kitBox.onChange = [this] { kitPicked(); };
        addAndMakeVisible (kitBox);
        for (auto* b : { &prevKit, &nextKit, &saveKit })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        prevKit.setTooltip ("Previous kit");
        nextKit.setTooltip ("Next kit");
        saveKit.setTooltip ("Save every pad (samples and controls) as a kit");
        prevKit.onClick = [this] { stepKit (-1); };
        nextKit.onClick = [this] { stepKit (1); };
        saveKit.onClick = [this] { askKitName(); };
        fillKits();

        // Over to the Drum Sequencer, on this track's drum part at the picked pad's lane.
        sequencerButton.setWantsKeyboardFocus (false);
        sequencerButton.setTooltip ("Edit this track's drum part in the Drum Sequencer, at the picked pad's lane");
        sequencerButton.onClick = [this] { showInSequencer (selected); };
        addAndMakeVisible (sequencerButton);

        // The picked pad's controls, in sections (two rows).
        const std::vector<std::pair<const char*, std::vector<std::pair<const char*, const char*>>>> layout {
            { "Pitch", { { "tune", "Tune" }, { "cents", "Fine" } } },
            { "Sample", { { "start", "Start" }, { "end", "End" }, { "reverse", "Reverse" } } },
            { "Envelope", { { "attack", "Attack" }, { "decay", "Decay" }, { "mode", "Mode" } } },
            { "Filter", { { "cutoff", "Cutoff" }, { "resonance", "Resonance" }, { "velfilter", "Vel > Filter" } } },
            { "Pad", { { "level", "Level" }, { "pan", "Pan" }, { "choke", "Choke" } } } };
        static const std::map<String, String> tips {
            { "tune", "The pad's pitch, in semitones." }, { "cents", "Fine tuning, in cents." },
            { "start", "Where in the sample it starts." }, { "end", "Where in the sample it stops." },
            { "reverse", "Plays the sample backwards (from End to Start)." },
            { "attack", "Fades the sound in." }, { "decay", "Fades it out after the attack. Full: the whole sample." },
            { "mode", "One-shot plays to the end; Gate stops when the note ends." },
            { "cutoff", "A low-pass filter. Open: no filter." }, { "resonance", "Rings at the cutoff." },
            { "velfilter", "Softer notes sound darker, up to five octaves." },
            { "level", "The pad's volume (harder notes play louder)." }, { "pan", "Left or right." },
            { "choke", "Pads in the same group cut each other off: a closed hat stops the open hat." } };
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
            }
        }
        {
            auto& sec = *sections.add (new SectionView());
            sec.title = "Output";
            auto& v = *sec.controls.add (new ControlView());
            v.control = "level";
            v.global = true;
            v.label.setText ("Level", dontSendNotification);
            v.label.setJustificationType (Justification::centred);
            v.label.setFont (theme::font (12.5f));
            v.label.setColour (Label::textColourId, theme::textDim);
            v.tip = "The volume of every pad together.";
            v.label.setTooltip (v.tip);
            addAndMakeVisible (v.label);
        }

        // Size: the grid, then the controls in two rows beside it.
        const int row1 = sections[0]->width() + sections[1]->width() + sections[2]->width() + 2 * kPad;
        const int row2 = sections[3]->width() + sections[4]->width() + sections[5]->width() + 2 * kPad;
        controlsW = jmax (row1, row2);
        const int w = kPad + kGridW + kPad + controlsW + kPad;
        const int bodyH = jmax (kGridH, kTitleH + kWaveH + 8 + 2 * (kTitleH + kKnobH) + kPad);
        setSize (w, kHeaderH + 8 + bodyH + 30);

        selectPad (device.padToShow >= 0 ? device.padToShow : 0);
        device.padToShow = -1;
        startTimerHz (30);
    }

    ~SamplerEditor() override   { stopTimer(); }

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
        g.drawText (device.displayName, header.reduced (kPad, 8).withRight (sequencerButton.getX() - 10), Justification::centredLeft, true);

        for (int i = 0; i < kNumPads; ++i)
            paintPad (g, i);

        // The picked pad: its name, note and sample, and the waveform with its window.
        auto info = infoBounds;
        g.setColour (theme::panelRaised);
        g.fillRoundedRectangle (info.toFloat(), 5.0f);
        const auto& pad = pads()[(size_t) selected];
        auto title = info.removeFromTop (kTitleH).reduced (10, 0);
        g.setColour (theme::text);
        g.setFont (theme::font (13.0f, true));
        const String head = "Pad " + String (selected + 1) + "  " + pad.label + "  " + noteName (pad.note) + " (" + String (pad.note) + ")";
        g.drawText (head, title, Justification::centredLeft, true);
        const auto sample = device.sampleOn (selected);
        const auto file = device.fileOn (selected);
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.5f));
        const String what = sample != nullptr ? sample->name + "  " + lengthText (sample->seconds())
                          : file != File() ? file.getFileName() + " (missing)"
                          : String ("Empty: drop a sample here, or right-click > Load Sample");
        g.drawText (what, title, Justification::centredRight, true);

        auto wave = info.reduced (10, 6);
        g.setColour (theme::lane);
        g.fillRoundedRectangle (wave.toFloat(), 3.0f);
        if (sample != nullptr)
        {
            const float s0 = device.control (selected, "start"), s1 = jmax (s0, device.control (selected, "end"));
            drawPeaks (g, *sample, wave.toFloat().reduced (2.0f), theme::accent.withAlpha (0.85f));
            const auto wf = wave.toFloat();
            g.setColour (theme::lane.withAlpha (0.7f));
            g.fillRect (wf.withWidth (wf.getWidth() * s0));
            g.fillRect (wf.withLeft (wf.getX() + wf.getWidth() * s1));
            g.setColour (theme::text);
            g.drawVerticalLine (roundToInt (wf.getX() + wf.getWidth() * s0), wf.getY(), wf.getBottom());
            g.drawVerticalLine (jmin (wave.getRight() - 1, roundToInt (wf.getX() + wf.getWidth() * s1)), wf.getY(), wf.getBottom());
            if (device.control (selected, "reverse") >= 0.5f)
            {
                g.setFont (theme::font (11.5f, true));
                g.drawText ("REVERSE", wave.reduced (6, 2), Justification::topRight, false);
            }
        }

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

        // A line under it all: what just happened, or how to use it.
        auto status = getLocalBounds().removeFromBottom (28).reduced (kPad, 0);
        const bool fresh = message.isNotEmpty() && Time::getMillisecondCounter() - messageTime < 12000;
        g.setColour (fresh && messageIsError ? theme::record : theme::textDim);
        g.setFont (theme::font (12.5f));
        g.drawText (fresh ? message : String ("Click a pad to hear it. Drop samples on the pads (WAV, AIFF, FLAC or MP3, up to 30 seconds). "
                                              "Right-click a pad for more."),
                    status, Justification::centredLeft, true);
    }

    void resized() override
    {
        auto header = getLocalBounds().removeFromTop (kHeaderH).reduced (kPad, 13);
        saveKit.setBounds (header.removeFromRight (90));
        header.removeFromRight (8);
        nextKit.setBounds (header.removeFromRight (28));
        header.removeFromRight (2);
        kitBox.setBounds (header.removeFromRight (190));
        header.removeFromRight (2);
        prevKit.setBounds (header.removeFromRight (28));
        header.removeFromRight (12);
        sequencerButton.setBounds (header.removeFromRight (124));

        auto body = getLocalBounds().withTrimmedTop (kHeaderH + 8).withTrimmedBottom (30);
        body.removeFromLeft (kPad);
        auto grid = body.removeFromLeft (kGridW).withHeight (kGridH);
        for (int i = 0; i < kNumPads; ++i)
            padBounds[(size_t) i] = Rectangle<int> (grid.getX() + (i % 4) * (kPadW + kPadGap), grid.getY() + (i / 4) * (kPadH + kPadGap), kPadW, kPadH);
        body.removeFromLeft (kPad);
        auto right = body.removeFromLeft (controlsW);
        infoBounds = right.removeFromTop (kTitleH + kWaveH);
        right.removeFromTop (8);
        auto row1 = right.removeFromTop (kTitleH + kKnobH);
        right.removeFromTop (kPad);
        auto row2 = right.removeFromTop (kTitleH + kKnobH);
        for (int i = 0; i < sections.size(); ++i)
        {
            auto& row = i < 3 ? row1 : row2;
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
            // A right-click on a knob: its automation menu.
            if (e.mods.isPopupMenu() && automationHooks().menu)
                for (auto* s : sections)
                    for (auto* v : s->controls)
                        if (v->owns (e.eventComponent))
                            automationHooks().menu (device, v->paramId (selected), *e.eventComponent);
            return;
        }
        const int pad = padAt (at);
        if (pad < 0)
            return;
        if (e.mods.isPopupMenu())
        {
            selectPad (pad);
            showPadMenu (pad);
            return;
        }
        selectPad (pad);
        // Harder at the top of the pad, softer at the bottom.
        const float vel = jlimit (0.2f, 1.0f, 1.0f - 0.8f * (float) (at.y - padBounds[(size_t) pad].getY()) / (float) kPadH);
        device.audition (pad, true, vel);
        auditioning = pad;
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (auditioning >= 0)
            device.audition (auditioning, false);
        auditioning = -1;
        if (e.eventComponent != this && ! e.mods.isPopupMenu() && e.mouseWasClicked() && dotStateAtDown != 0 && automationHooks().clicked)
        {
            const auto at = e.getEventRelativeTo (this).getPosition();
            for (auto* s : sections)
                for (auto* v : s->controls)
                    if (v->dot.expanded (3).contains (at))
                        automationHooks().clicked (device, v->paramId (selected), dotStateAtDown == 2);
        }
    }

    //==========================================================================
    bool isInterestedInFileDrag (const StringArray& files) override
    {
        for (auto& f : files)
            if (isAudioFile (File (f)))
                return true;
        return false;
    }

    void fileDragMove (const StringArray&, int x, int y) override
    {
        const int pad = padAt ({ x, y });
        if (pad != dropPad)
        {
            dropPad = pad;
            repaint();
        }
    }

    void fileDragExit (const StringArray&) override
    {
        dropPad = -1;
        repaint();
    }

    void filesDropped (const StringArray& files, int x, int y) override
    {
        dropPad = -1;
        Array<File> list;
        for (auto& f : files)
            if (isAudioFile (File (f)))
                list.add (File (f));
        // On a pad: the first file goes there and the rest onto the next empty pads. Anywhere
        // else: onto the empty pads, in order.
        loadFiles (list, padAt ({ x, y }));
    }

    void loadFiles (const Array<File>& files, int firstPad)
    {
        StringArray loaded, problems;
        int last = -1;
        for (int i = 0; i < files.size(); ++i)
        {
            const int pad = i == 0 && firstPad >= 0 ? firstPad : device.nextEmptyPad (jmax (0, last + 1));
            if (pad < 0)
            {
                problems.add ("every pad has a sample, so " + String (files.size() - i) + " file(s) weren't added");
                break;
            }
            if (auto why = device.loadPad (pad, files[i]); why.isNotEmpty())
                problems.add (why);
            else
            {
                loaded.add (pads()[(size_t) pad].label);
                last = pad;
            }
        }
        if (! loaded.isEmpty())
        {
            device.edited (loaded.size() == 1 ? "Drum Sampler: " + files[0].getFileName() + " on " + loaded[0]
                                              : "Drum Sampler: " + String (loaded.size()) + " samples");
            selectPad (last);
        }
        if (! problems.isEmpty())
            say (problems.joinIntoString (" "), true);
        else if (! loaded.isEmpty())
            say (loaded.size() == 1 ? files[0].getFileName() + " is on " + loaded[0] + " (" + noteName (pads()[(size_t) last].note) + ")."
                                    : String (loaded.size()) + " samples are on " + loaded.joinIntoString (", ") + ".", false);
        fillKits();
        repaint();
    }

private:
    struct ControlView
    {
        String control;
        bool global = false;   // the output level, not a pad's
        String tip;
        int autoState = 0;
        Rectangle<int> dot, area;
        Label label;
        std::unique_ptr<Slider> knob;
        std::unique_ptr<ComboBox> box;
        std::unique_ptr<TextButton> button;
        std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> knobAttachment;
        std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> boxAttachment;
        std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> buttonAttachment;
        String paramId (int pad) const   { return global ? control : sampler::paramId (pad, control); }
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

    /** (Re)makes a control for the picked pad: the attachment follows the pad's parameter. */
    void bindControl (ControlView& v)
    {
        v.knobAttachment.reset();
        v.boxAttachment.reset();
        v.buttonAttachment.reset();
        const auto id = v.paramId (selected);
        auto* param = device.state.getParameter (id);
        if (param == nullptr)
            return;
        if (dynamic_cast<AudioParameterBool*> (param) != nullptr)
        {
            if (v.button == nullptr)
            {
                v.button = std::make_unique<TextButton> (v.label.getText());
                v.button->setClickingTogglesState (true);
                v.button->setColour (TextButton::buttonOnColourId, theme::accent);
                v.button->setColour (TextButton::textColourOnId, theme::textDark);
                v.button->setTooltip (v.tip);
                v.button->addMouseListener (this, false);
                addAndMakeVisible (*v.button);
                v.label.setVisible (false);
            }
            v.buttonAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (device.state, id, *v.button);
        }
        else if (auto* ch = dynamic_cast<AudioParameterChoice*> (param))
        {
            if (v.box == nullptr)
            {
                v.box = std::make_unique<ComboBox>();
                v.box->addItemList (ch->choices, 1);
                v.box->setTooltip (v.tip);
                v.box->addMouseListener (this, false);
                addAndMakeVisible (*v.box);
            }
            v.boxAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (device.state, id, *v.box);
        }
        else
        {
            if (v.knob == nullptr)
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
            }
            v.knobAttachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (device.state, id, *v.knob);
            v.knob->setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
        }
        placeControl (v);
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

    void selectPad (int pad)
    {
        if (! isPositiveAndBelow (pad, kNumPads))
            return;
        const bool changed = pad != selected || ! bound;
        selected = pad;
        bound = true;
        if (changed)
            for (auto* s : sections)
                for (auto* v : s->controls)
                    if (! v->global || v->knob == nullptr)
                        bindControl (*v);
        repaint();
    }

    int padAt (Point<int> p) const
    {
        for (int i = 0; i < kNumPads; ++i)
            if (padBounds[(size_t) i].contains (p))
                return i;
        return -1;
    }

    static void drawPeaks (Graphics& g, const Sample& s, Rectangle<float> r, Colour c)
    {
        g.setColour (c);
        const float w = r.getWidth() / (float) Sample::kPeaks, mid = r.getCentreY();
        for (int i = 0; i < Sample::kPeaks; ++i)
        {
            const float h = jmax (0.5f, s.peaks[(size_t) i] * r.getHeight() * 0.5f);
            g.fillRect (r.getX() + (float) i * w, mid - h, jmax (1.0f, w - 0.5f), 2.0f * h);
        }
    }

    void paintPad (Graphics& g, int i)
    {
        const auto r = padBounds[(size_t) i].toFloat();
        const auto sample = device.sampleOn (i);
        const auto file = device.fileOn (i);
        const bool hit = device.lastHit.load() == i && Time::getMillisecondCounter() - device.lastHitTime.load() < 140;
        g.setColour (hit ? theme::accent.withAlpha (0.35f) : sample != nullptr ? theme::controlHi : theme::panelRaised);
        g.fillRoundedRectangle (r, 5.0f);
        if (i == selected || i == dropPad)
        {
            g.setColour (theme::accent);
            g.drawRoundedRectangle (r.reduced (0.75f), 5.0f, i == dropPad ? 2.5f : 1.5f);
        }
        auto inner = padBounds[(size_t) i].reduced (7, 5);
        auto top = inner.removeFromTop (16);
        const auto& pad = pads()[(size_t) i];
        g.setFont (theme::font (11.5f, true));
        g.setColour (theme::textDim);
        g.drawText (noteName (pad.note), top, Justification::centredRight, false);
        g.setColour (sample != nullptr ? theme::text : theme::textDim);
        g.drawFittedText (pad.label, top.withTrimmedRight (26), Justification::centredLeft, 1, 0.7f);
        auto name = inner.removeFromBottom (16);
        g.setFont (theme::font (11.5f));
        if (sample != nullptr)
        {
            g.setColour (theme::text);
            g.drawText (sample->name, name, Justification::centredLeft, true);
            drawPeaks (g, *sample, inner.toFloat().reduced (0.0f, 2.0f), theme::accent.withAlpha (0.8f));
        }
        else if (file != File())
        {
            g.setColour (theme::record);
            g.drawText (file.getFileNameWithoutExtension() + " (missing)", name, Justification::centredLeft, true);
        }
        else
        {
            g.setColour (theme::textDim.withAlpha (0.6f));
            g.drawText ("Empty", inner, Justification::centred, false);
        }
    }

    void showPadMenu (int pad)
    {
        const auto sample = device.sampleOn (pad);
        const auto file = device.fileOn (pad);
        PopupMenu m;
        m.addSectionHeader ("Pad " + String (pad + 1) + ": " + pads()[(size_t) pad].label + " (" + noteName (pads()[(size_t) pad].note) + ")");
        m.addItem (1, file != File() ? "Replace Sample..." : "Load Sample...");
        m.addItem (2, "Clear", file != File());
       #if JUCE_MAC
        m.addItem (3, "Show in Finder", file.existsAsFile());
       #else
        m.addItem (3, "Show in Explorer", file.existsAsFile());
       #endif
        m.addSeparator();
        m.addItem (4, "Copy", file != File() || sample != nullptr);
        m.addItem (5, "Paste", hasClipboard());
        m.addSeparator();
        m.addItem (6, "Show in Drum Sequencer", drumSamplerHooks().showInSequencer != nullptr);
        Component::SafePointer<SamplerEditor> self (this);
        m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (padBounds[(size_t) pad])), [self, pad] (int r)
        {
            if (self == nullptr || r == 0)
                return;
            auto& d = self->device;
            const auto label = String (pads()[(size_t) pad].label);
            if (r == 1)
                self->chooseFile (pad);
            else if (r == 2)
            {
                d.clearPad (pad);
                d.edited ("Drum Sampler: cleared " + label);
                self->fillKits();
                self->repaint();
            }
            else if (r == 3)
                d.fileOn (pad).revealToUser();
            else if (r == 4)
            {
                clipboard() = d.copyOf (pad);
                self->say ("Copied " + label + ". Right-click another pad > Paste.", false);
            }
            else if (r == 5)
            {
                d.paste (pad, clipboard());
                d.edited ("Drum Sampler: pasted onto " + label);
                self->fillKits();
                self->repaint();
            }
            else if (r == 6)
                self->showInSequencer (pad);
        });
    }

    void chooseFile (int pad)
    {
        chooser = std::make_unique<FileChooser> ("Choose a sample for " + String (pads()[(size_t) pad].label),
                                                 device.fileOn (pad).getParentDirectory(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
        Component::SafePointer<SamplerEditor> self (this);
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [self, pad] (const FileChooser& fc)
        {
            if (self != nullptr && fc.getResult() != File())
                self->loadFiles ({ fc.getResult() }, pad);
        });
    }

    //==========================================================================
    // Kits.
    void fillKits()
    {
        kits = DrumSampler::kits();
        kitBox.clear (dontSendNotification);
        for (int i = 0; i < (int) kits.size(); ++i)
        {
            if (i > 0 && kits[(size_t) i - 1].starter && ! kits[(size_t) i].starter)
                kitBox.addSeparator();
            kitBox.addItem (kits[(size_t) i].name, i + 1);
        }
        kitBox.addSeparator();
        kitBox.addItem ("Show Kits Folder", 1000);
        for (int i = 0; i < (int) kits.size(); ++i)
            if (kits[(size_t) i].name == device.currentKit)
                kitBox.setSelectedId (i + 1, dontSendNotification);
        if (device.currentKit.isEmpty())
            kitBox.setText (device.sampleOn (0) != nullptr || device.nextEmptyPad() != 0 ? "Your kit" : "", dontSendNotification);
    }

    void kitPicked()
    {
        const int id = kitBox.getSelectedId();
        if (id == 1000)
        {
            DrumSampler::kitsFolder().createDirectory();
            DrumSampler::kitsFolder().startAsProcess();
            fillKits();
            return;
        }
        if (id > 0)
            loadKit (id - 1);
    }

    void loadKit (int index)
    {
        if (! isPositiveAndBelow (index, (int) kits.size()))
            return;
        const auto name = kits[(size_t) index].name;
        const auto why = device.loadKit (name);
        device.edited ("Drum Sampler: " + name + " kit");
        say (why.isNotEmpty() ? why : "Loaded the " + name + " kit.", why.isNotEmpty() && ! why.startsWith ("Loaded"));
        fillKits();
        repaint();
    }

    void stepKit (int delta)
    {
        if (kits.empty())
            return;
        int now = -1;
        for (int i = 0; i < (int) kits.size(); ++i)
            if (kits[(size_t) i].name == device.currentKit)
                now = i;
        const int n = (int) kits.size();
        loadKit (now < 0 ? (delta > 0 ? 0 : n - 1) : ((now + delta) % n + n) % n);
    }

    void askKitName()
    {
        auto* w = new AlertWindow ("Save Kit", "Saves every pad's sample and controls in Lathe's Kits folder, to use in any song.",
                                   MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("name", device.currentKit.isNotEmpty() && device.currentKit != "Simple 909" && device.currentKit != "Simple 808"
                                      ? device.currentKit : String ("My Kit"), "Name");
        w->addButton ("Save", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        Component::SafePointer<SamplerEditor> self (this);
        w->enterModalState (true, ModalCallbackFunction::create ([self, w] (int r)
        {
            const auto name = w->getTextEditorContents ("name");
            if (self == nullptr || r != 1)
                return;
            File saved;
            if (auto why = self->device.saveKit (name, saved); why.isNotEmpty())
                self->say (why, true);
            else
            {
                self->device.edited ("Drum Sampler: saved kit " + name);
                self->say ("Saved the kit " + saved.getFileNameWithoutExtension() + ".", false);
            }
            self->fillKits();
        }), true);
    }

    void say (const String& text, bool isError)
    {
        message = text;
        messageIsError = isError;
        messageTime = Time::getMillisecondCounter();
        if (auto& hook = drumSamplerHooks().showStatus)
            hook (text);
        repaint();
    }

    void showInSequencer (int pad)
    {
        if (auto& hook = drumSamplerHooks().showInSequencer)
            hook (device, pad);
    }

    void timerCallback() override
    {
        // The Drum Sequencer asked for a pad (its Pad button) while this was open.
        if (device.padToShow >= 0)
        {
            selectPad (device.padToShow);
            device.padToShow = -1;
            if (auto* w = getTopLevelComponent())
                w->toFront (true);
        }

        // Follow automation and the assistant: the engine sets parameters without telling the
        // attachments, so show what plays (unless the control is being moved).
        bool dots = false;
        for (auto* s : sections)
            for (auto* v : s->controls)
            {
                const auto id = v->paramId (selected);
                const float now = device.get (id.toRawUTF8());
                if (v->knob != nullptr && ! v->knob->isMouseButtonDown() && std::abs (v->knob->getValue() - now) > 1.0e-6)
                    v->knob->setValue (now, dontSendNotification);
                else if (v->box != nullptr && ! v->box->isPopupActive() && v->box->getSelectedItemIndex() != roundToInt (now))
                    v->box->setSelectedItemIndex (roundToInt (now), dontSendNotification);
                else if (v->button != nullptr && v->button->getToggleState() != (now >= 0.5f))
                    v->button->setToggleState (now >= 0.5f, dontSendNotification);
                const int st = automationHooks().state ? automationHooks().state (device, id) : 0;
                if (st != v->autoState)
                {
                    v->autoState = st;
                    dots = true;
                }
            }
        // Pads light up when they play; the waveform's window follows its knobs.
        const int hit = device.lastHit.load();
        const bool lit = hit >= 0 && Time::getMillisecondCounter() - device.lastHitTime.load() < 140;
        String sig;
        for (int i = 0; i < kNumPads; ++i)
            sig << String::toHexString ((pointer_sized_int) device.sampleOn (i).get()) << device.fileOn (i).getFileName();
        sig << device.control (selected, "start") << device.control (selected, "end") << device.control (selected, "reverse") << device.currentKit;
        if (dots || lit != wasLit || hit != lastLit || sig != signature
            || (message.isNotEmpty() && Time::getMillisecondCounter() - messageTime >= 12000 && ! messageCleared))
        {
            if (sig != signature && device.currentKit != shownKit)
            {
                shownKit = device.currentKit;
                fillKits();
            }
            signature = sig;
            wasLit = lit;
            lastLit = hit;
            messageCleared = message.isNotEmpty() && Time::getMillisecondCounter() - messageTime >= 12000;
            repaint();
        }
        if (message.isNotEmpty() && Time::getMillisecondCounter() - messageTime < 12000)
            messageCleared = false;
    }

    DrumSampler& device;
    ComboBox kitBox;
    TextButton prevKit { "<" }, nextKit { ">" }, saveKit { "Save Kit..." }, sequencerButton { "Drum Sequencer" };
    std::vector<DrumSampler::Kit> kits;
    OwnedArray<SectionView> sections;
    std::array<Rectangle<int>, kNumPads> padBounds;
    Rectangle<int> infoBounds;
    int controlsW = 0, selected = 0, dropPad = -1, auditioning = -1, dotStateAtDown = 0, lastLit = -1;
    bool bound = false, wasLit = false, messageIsError = false, messageCleared = true;
    String message, signature, shownKit;
    uint32 messageTime = 0;
    std::unique_ptr<FileChooser> chooser;
};
} // namespace

AudioProcessorEditor* DrumSampler::createEditor()
{
    return new SamplerEditor (*this);
}

/** For the device chain's card and the arrangement: drops onto the device itself. */
String dropOntoDrumSampler (DrumSampler& d, const Array<File>& files)
{
    StringArray loaded, problems;
    int last = -1;
    for (auto& f : files)
    {
        const int pad = d.nextEmptyPad (jmax (0, last + 1));
        if (pad < 0)
        {
            problems.add ("Every pad has a sample: drop onto a pad in the Drum Sampler's window to replace one.");
            break;
        }
        if (auto why = d.loadPad (pad, f); why.isNotEmpty())
            problems.add (why);
        else
        {
            loaded.add (String (pads()[(size_t) pad].label) + " (" + noteName (pads()[(size_t) pad].note) + ")");
            last = pad;
        }
    }
    if (! loaded.isEmpty())
        d.edited (loaded.size() == 1 ? "Drum Sampler: " + files[0].getFileName() + " on " + loaded[0].upToFirstOccurrenceOf (" (", false, false)
                                     : "Drum Sampler: " + String (loaded.size()) + " samples");
    String out;
    if (! loaded.isEmpty())
        out << (loaded.size() == 1 ? files[0].getFileName() + " is on " : String (loaded.size()) + " samples are on ") << loaded.joinIntoString (", ") << ".";
    if (! problems.isEmpty())
        out << (out.isEmpty() ? "" : " ") << problems.joinIntoString (" ");
    return out;
}
} // namespace lathe::devices
