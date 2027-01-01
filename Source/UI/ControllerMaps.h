#pragma once

#include "Widgets.h"
#include "../Control/Learn.h"

// Controller maps of your own in the app (docs/controllers.md): learn mode over the main window,
// what each mappable thing in Lathe maps to, the map's list of controls, and the Settings rows.

namespace lathe
{
/** Something in Lathe that can be clicked in learn mode to map a control to it. */
struct LearnSource
{
    virtual ~LearnSource() = default;
    /** What a click at `local` (in this component) maps, and the area to outline (also local). */
    virtual std::optional<control::LearnTarget> learnTargetAt (Point<int> local, Rectangle<int>& area) = 0;
};

namespace learn
{
    /** A track's control: by its place in the learning controller's session box for the map, and
        exactly that track for "this song only". `send`: the return (1-based) for a send. */
    std::optional<control::LearnTarget> trackTarget (AppContext&, const Track&, control::Action, bool fader = false, int send = 0);
    /** A slot (track index, row) and a scene (row): by place in the box; null outside it. */
    std::optional<control::LearnTarget> slotTarget (AppContext&, int trackIndex, int row);
    std::optional<control::LearnTarget> sceneTarget (AppContext&, int row);
    /** A ring in the looper, or one of its buttons: by its number for the map, or that track for this song. */
    std::optional<control::LearnTarget> ringTarget (AppContext&, const Track&, control::Action);
    /** Play, Stop, Stop All...: the same everywhere. */
    control::LearnTarget simple (control::Action, const String& label);
}

/** Learn mode: lies over the main window while a controller is being mapped. A click picks what
    to map (and doesn't do what it would), a bar along the bottom says what's happening, and
    turning a plug-in's knob in its own window picks that parameter. */
class LearnOverlay : public Component, private Timer, private AudioProcessorListener
{
public:
    explicit LearnOverlay (AppContext&);
    ~LearnOverlay() override;

    /** Shows it (learning has begun). */
    void start();
    /** As clicking something does: what the next control moved is for. */
    void pick (control::LearnTarget, Rectangle<int> area);
    /** What learn says, in the bar. */
    void setMessage (const String&);
    /** Done was pressed (or Escape): learning has ended. */
    std::function<void (const String& mapId)> onDone;

    void paint (Graphics&) override;
    void resized() override;
    bool hitTest (int x, int y) override;
    void mouseDown (const MouseEvent&) override;
    bool keyPressed (const KeyPress&) override;

private:
    void timerCallback() override;
    void audioProcessorParameterChanged (AudioProcessor*, int index, float) override;
    void audioProcessorChanged (AudioProcessor*, const ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin (AudioProcessor*, int index) override;
    void parameterTouched (AudioProcessor*, int index);
    void attachPlugins();
    void detachPlugins();
    void finish();

    AppContext& ctx;
    TextButton done { "Done" };
    String message, mapId;
    Rectangle<int> outline;
    bool probing = false;
    std::vector<std::pair<AudioProcessor*, std::weak_ptr<PluginSlot>>> watched;
    String pluginSignature;
    double lastParamTime = 0.0;
    AudioProcessor* lastParamOwner = nullptr;
    int lastParamIndex = -1;
};

/** A map's list of controls (and the open song's mappings): change an action, its lights, its kind,
    or delete it; export the map. */
void showControllerMapWindow (AppContext&, const String& mapId);

/** Settings > Control surfaces: a row per controller plugged in, each with its map (built in, one
    of yours, or none), Map (learn) and Edit; Import and the folder below. */
class ControlSurfacesSection : public Component, private Timer
{
public:
    explicit ControlSurfacesSection (AppContext&);
    int preferredHeight() const;
    std::function<void()> onSizeChanged;
    void resized() override;

private:
    void timerCallback() override;
    void rebuild();
    String signature() const;
    void importMap();

    AppContext& ctx;
    struct Row { std::unique_ptr<Label> port; std::unique_ptr<ComboBox> map; std::unique_ptr<TextButton> learn, edit; String portName; };
    std::vector<Row> rows;
    Label note, problems;
    TextButton importButton { "Import Map..." }, folderButton { "Show Maps Folder" };
    std::unique_ptr<FileChooser> chooser;
    String shown;
};
} // namespace lathe
