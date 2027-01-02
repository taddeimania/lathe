#include "MainComponent.h"
#include "../Engine/TakeNote.h"
#include "../Engine/Stretch.h"
#include "AutomationLane.h"
#include "../Assistant/AssistantService.h"
#include "GlobalKeys.h"
#include "UndoHistory.h"
#include "PlayAlong.h"
#include "CompareWindow.h"
#include "../Compare/Compare.h"
#include "../Control/ControlSurfaces.h"
#include "../Assistant/AssistantShared.h"
#include "../Devices/Device.h"
#include "../Devices/Sampler.h"
#include "../Devices/KeysSampler.h"
#include "../Devices/LoopEffects.h"
#include "../Demo/DemoSong.h"
#include "../Demo/Welcome.h"
#include "../Cloud/Milestones.h"
#include "../Cloud/CrashReports.h"
#include "../Cloud/Contact.h"
#include "../Model/MidiImport.h"
#include "../Model/StemFolder.h"
#include "../Model/DrumGrid.h"

#include <iostream>

namespace lathe
{
namespace menu
{
    enum
    {
        newProject = 1, open, save, saveAs, saveTemplate, importAudio, exportAudio, showFolder, quit, openWelcome, importMidi, exportMidi, importFolder, missingFiles,
        undo = 100, redo, undoHistory, compareMixes, deleteClip, duplicate, split, cutClips, copyClips, pasteClips, joinClips, selectAllClips, rename,
        bounceRange, deselectRange,
        addAudio = 200, addMidi, addReturn, deleteTrack, groupTracks, ungroupTracks,
        showArrangement = 300, showSession, showMixer, toggleDetail, followPlayhead, zoomIn, zoomOut, showNotes, notesAll, notesUnresolved, notesNone, addNote, addSongNote, keyLane, playAlong, tempoLane, showLoops,
        settings = 400, scan, metronome, browser, checkUpdates, autoUpdates, assistant,
        guide = 500, contactLathe, reportProblem, gettingStartedItem,
        templateBase = 1000, deleteTemplateBase = 1500, restoreTemplates = 1999, recentBase = 2000
    };
}

//==============================================================================
namespace
{
struct PluginToLoad
{
    PluginDescription description;
    MemoryBlock state;
    bool separate = false;
};

/** Every plug-in a project file loads, in the order Edit::loadFrom asks for them (it reads the
    file into a scratch Edit with a factory that only takes notes). */
std::vector<PluginToLoad> pluginsIn (const var& data, const File& dir)
{
    std::vector<PluginToLoad> list;
    Edit scratch;
    scratch.loadFrom (data, dir, [&list] (const PluginDescription& d, const MemoryBlock& state, bool separate)
    {
        list.push_back ({ d, state, separate });
        return std::make_shared<PluginSlot>();
    });
    return list;
}
} // namespace

/** Opening a project: its plug-ins load first, one per message-loop turn (they must load on the
    message thread), with a progress window naming each one and Cancel. Only once they're all in
    does the project replace the open one, so Cancel leaves you where you were. */
class MainComponent::ProjectOpener : private Timer
{
public:
    ProjectOpener (MainComponent& m, File f, var d, double previousRate, std::function<void()> t)
        : owner (m), file (std::move (f)), data (std::move (d)), rateBefore (previousRate), then (std::move (t))
    {
        plugins = pluginsIn (data, file.getParentDirectory());
        startTimer (1);
    }

    ~ProjectOpener() override
    {
        stopTimer();
        if (window != nullptr)
            window->exitModalState (0);
    }

    bool hasSlowPlugins() const
    {
        for (auto& p : plugins)
            if (! devices::isBuiltIn (p.description))
                return true;
        return false;
    }

    String getName() const   { return file.getFileNameWithoutExtension(); }
    const File& getFile() const   { return file; }

private:
    void timerCallback() override
    {
        stopTimer();
        if (cancelled)
        {
            made.clear();
            auto& o = owner;
            const auto name = getName();
            const double rate = rateBefore;
            o.opener.reset();   // deletes this
            if (rate > 0)
                o.engine.setDeviceRate (rate);   // back to the open song's rate
            o.setStatus ("Stopped opening " + name + ".");
            return;
        }

        if (next < plugins.size())
        {
            // Name it first and let that paint: the load itself blocks until it's done.
            if (! labelled)
            {
                if (window == nullptr)
                    showWindow();
                window->setMessage ("Loading " + plugins[next].description.name
                                    + (plugins.size() > 1 ? " (" + String ((int) next + 1) + " of " + String ((int) plugins.size()) + ")" : String())
                                    + "...");
                progress = (double) next / (double) plugins.size();
                labelled = true;
                startTimer (60);   // the progress bar picks up its value on a timer of its own
                return;
            }

            auto& p = plugins[next];
            String error;
            auto slot = owner.engine.makeSlot (p.description, p.state, error, p.separate);
            if (slot->instance == nullptr)
                missing.addIfNotAlreadyThere (p.description.name);
            made.push_back (std::move (slot));
            ++next;
            labelled = false;
            startTimer (1);
            return;
        }

        if (window != nullptr)
            window->setMessage ("Opening the song...");
        progress = 1.0;

        auto& o = owner;
        auto f = file;
        auto d = data;
        auto slots = std::move (made);
        auto stillMissing = missing;
        auto after = std::move (then);
        o.opener.reset();   // deletes this (and closes the window) before the song opens

        size_t handedOut = 0;
        auto factory = [&o, &slots, &handedOut, &stillMissing] (const PluginDescription& desc, const MemoryBlock& state, bool separate)
        {
            if (handedOut < slots.size())
                return slots[handedOut++];
            String error;   // shouldn't happen: the same file asks for the same plug-ins
            auto slot = o.engine.makeSlot (desc, state, error, separate);
            if (slot->instance == nullptr)
                stillMissing.addIfNotAlreadyThere (desc.name);
            return slot;
        };
        o.finishLoading (f, d, factory, stillMissing);
        if (after)
            after();
    }

    void showWindow()
    {
        window = std::make_unique<AlertWindow> ("Opening \"" + getName() + "\"", String(), MessageBoxIconType::NoIcon);
        window->addProgressBarComponent (progress);
        window->addButton ("Cancel", 1, KeyPress (KeyPress::escapeKey));
        window->setMessage ("Loading plug-ins...");
        window->enterModalState (true, ModalCallbackFunction::create ([this] (int r)
        {
            // Seen between plug-ins: one that's loading can't be stopped part way.
            if (r == 1)
                cancelled = true;
        }), false);
    }

    MainComponent& owner;
    File file;
    var data;
    double rateBefore = 0.0;
    std::function<void()> then;
    std::vector<PluginToLoad> plugins;
    std::vector<std::shared_ptr<PluginSlot>> made;
    StringArray missing;
    size_t next = 0;
    bool labelled = false, cancelled = false;
    double progress = 0.0;
    std::unique_ptr<AlertWindow> window;
};

/** Drag bar between the main view and the bottom panel. */
class MainComponent::Divider : public Component
{
public:
    explicit Divider (MainComponent& o) : owner (o)   { setMouseCursor (MouseCursor::UpDownResizeCursor); }

    void paint (Graphics& g) override
    {
        g.fillAll (theme::border);
        g.setColour (theme::control);
        g.fillRect (getWidth() / 2 - 12, 2, 24, 1);
    }

    void mouseDown (const MouseEvent&) override   { startHeight = owner.detailHeight; }
    void mouseDrag (const MouseEvent& e) override
    {
        owner.detailHeight = jlimit (90, jmax (120, owner.getHeight() - 260), startHeight - e.getDistanceFromDragStartY());
        owner.resized();
    }
    void mouseDoubleClick (const MouseEvent&) override
    {
        owner.detailShown = ! owner.detailShown;
        owner.resized();
        owner.menuItemsChanged();
    }

private:
    MainComponent& owner;
    int startHeight = 0;
};

//==============================================================================
MainComponent::MainComponent (PropertiesFile& s, bool screenshots)
    : settings (s),
      forScreenshots (screenshots),
      host (s),
      engine (host, pool, s),
      ctx { edit, engine, host, pool, s, {}, {}, {}, {}, {}, {} },
      transport (ctx),
      arrangement (ctx),
      session (ctx),
      loopView (ctx),
      launchPanel (ctx),
      mixer (ctx),
      devices (ctx),
      pianoRoll (ctx),
      drumSequencer (ctx)
{
    setWantsKeyboardFocus (true);
    divider = std::make_unique<Divider> (*this);

    ctx.selectionChanged = [this]
    {
        devices.setTrack (edit.findTrack (ctx.selection.trackId));
        if (browserWindow != nullptr && browserWindow->isVisible())
            browserWindow->getBrowser().refreshSoon();
        arrangement.repaint();
        session.repaint();
        launchPanel.refresh();
        mixer.repaint();
        for (auto* c : mixer.getChildren())
            c->repaint();
    };
    ctx.openClipEditor = [this] (int trackId, int clipId)
    {
        auto t = edit.findTrack (trackId);
        openNoteEditor (trackId, clipId, t != nullptr ? t->effectiveNoteView() : NoteView::pianoRoll);
    };
    ctx.showStatus = [this] (const String& m) { setStatus (m); };
    // Clips' stretched audio (Stretch.h) is a cache: keep it under 4 GB, oldest first.
    if (! forScreenshots)
        Thread::launch ([] { stretch::pruneCache ((int64) 4 << 30); });
    autoui::installDeviceHooks (ctx);   // automation dots and menus on Lathe's device panels
    {
        // Drum Sampler pads: their samples come into the project like imported clips, and what's
        // done on its panel is an undo step.
        auto& sh = devices::drumSamplerHooks();
        sh.importSample = [this] (const File& f, String& error) -> File
        {
            edit.ensureWorkDir();
            if (f.isAChildOf (edit.workDir))
                return f;
            const double rate = engine.getSampleRate() > 0 ? engine.getSampleRate() : edit.sampleRate;
            return pool.importOnce (f, edit.getAudioDir(), rate, error);
        };
        sh.edited = [this] (devices::DrumSampler&, const String& label)
        {
            edit.labelNextStep (label, false);
            edit.touched();
        };
        sh.showStatus = [this] (const String& m) { setStatus (m); };
        sh.showInSequencer = [this] (devices::DrumSampler& d, int pad) { showPadInSequencer (d, pad); };

        // The Keys Sampler's sample comes in the same way, and its changes are undo steps too.
        auto& kh = devices::keysSamplerHooks();
        kh.importSample = sh.importSample;
        kh.edited = [this] (devices::KeysSampler&, const String& label)
        {
            edit.labelNextStep (label, false);
            edit.touched();
        };
        kh.showStatus = sh.showStatus;
    }
    ctx.openPluginBrowser = [this] { openPluginBrowser(); };
    ctx.showDevices = [this] { if (! detailShown || pianoRollShown) showDetail (false); };

    pianoRoll.onClose = [this] { showDetail (false); };
    drumSequencer.onClose = [this] { showDetail (false); };
    // The view menu in either editor: remembered for the track (saved with the song, not undone).
    auto switchView = [this] (int trackId, int clipId, NoteView view)
    {
        if (auto t = edit.findTrack (trackId))
        {
            t->noteView = view;
            edit.markDirty();
            openNoteEditor (trackId, clipId, view);
        }
    };
    pianoRoll.onViewChange = [this, switchView] (NoteView v)        { switchView (pianoRoll.getTrackId(), pianoRoll.getClipId(), v); };
    drumSequencer.onViewChange = [this, switchView] (NoteView v)    { switchView (drumSequencer.getTrackId(), drumSequencer.getClipId(), v); };
    transport.onViewChange = [this] (MainView v) { showView (v); };
    transport.onOpenSettings = [this] { showSettingsDialog (ctx); };

    engine.onStatus = [this] (const String& m) { setStatus (m); };

    // Crash-loop guard (Engine::loadGuardFile): a plug-in that crashed Lathe while loading runs
    // separately from now on, so the song opens next time instead of crashing again.
    if (! forScreenshots)
    {
        engine.loadGuardFile = settings.getFile().getSiblingFile ("Loading plug-in.txt");
        for (auto& id : StringArray::fromLines (settings.getValue ("runSeparately")))
            if (id.isNotEmpty())
                engine.runSeparately.insert (id);
        if (const auto crashed = engine.takeCrashedLoad(); crashed.isNotEmpty())
        {
            const auto id = crashed.upToFirstOccurrenceOf ("\n", false, false);
            const auto name = crashed.fromFirstOccurrenceOf ("\n", false, false);
            engine.runSeparately.insert (id);
            StringArray ids;
            for (auto& i : engine.runSeparately)
                ids.add (i);
            settings.setValue ("runSeparately", ids.joinIntoString ("\n"));
            settings.saveIfNeeded();
            crashedPluginNote = name + " crashed Lathe while it was loading last time, so it now runs separately: "
                              "if it crashes again, only it stops. (Right-click it to change this.)";
        }
    }
    engine.onDeviceChanged = [this] { if (surfaces != nullptr) surfaces->refresh(); refreshAll(); };
    engine.onRecordingFinished = [this]
    {
        writeAutosave();   // a take is what you'd least like to lose
        refreshAll();
        milestones::reach (settings, "recorded");
        gettingstarted::tick (settings, "recorded");
    };
    engine.onTakesNoted = [this]
    {
        // The song the takes belong to, if it isn't on disk as it is now.
        if (edit.dirty || edit.projectFile == File())
            autosaveNow();
    };
    engine.onRecordingProblem = [this] (const String& why, bool kept)
    {
        setStatus ("Recording stopped: " + why);
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Recording stopped",
                                          why + (engine.takeWaitsOnDisk ? "\n\nWhat was recorded up to then is still on it. When it's back, Lathe puts "
                                                                          "the take on its track."
                                                 : edit.isAway() ? "\n\nThe take couldn't be kept. What was recorded of it may be in the song's Audio "
                                                                   "folder when that's back."
                                                 : kept ? "\n\nWhat was recorded up to then is in the song. Make some room before you go on, "
                                                        "and save the song."
                                                      : "\n\nNothing could be recorded. Make some room, then try again."));
    };

    host.onFavouritesChanged = [this]
    {
        if (browserWindow != nullptr && browserWindow->isVisible())
            browserWindow->getBrowser().refreshSoon();
    };
    host.onScanProgress = [this] { statusRight.setText (host.getScanStatus(), dontSendNotification); };
    host.onScanFinished = [this]
    {
        statusRight.setText ({}, dontSendNotification);
        const auto skipped = host.getSkippedPlugins();
        setStatus ("Plug-in scan finished: " + String (host.known.getNumTypes()) + " plug-ins available."
                   + (skipped.isEmpty() ? String()
                                        : "  Skipped " + String (skipped.size()) + " that failed to load safely: "
                                          + skipped.joinIntoString (", ") + ". See Settings."));
        reloadMissingPlugins();
        if (browserWindow != nullptr && browserWindow->isVisible())
            browserWindow->getBrowser().refreshSoon();
    };

    addAndMakeVisible (transport);
    addAndMakeVisible (arrangement);
    addChildComponent (session);
    addChildComponent (loopView);
    addChildComponent (launchPanel);
    addChildComponent (mixer);
    addAndMakeVisible (devices);
    addChildComponent (pianoRoll);
    addChildComponent (drumSequencer);
    addAndMakeVisible (*divider);

    for (auto* l : { &statusLeft, &statusRight })
    {
        l->setFont (theme::font (12.0f));
        l->setColour (Label::textColourId, theme::textDim);
        addAndMakeVisible (l);
    }
    statusRight.setJustificationType (Justification::centredRight);

    recentFiles.setMaxNumberOfItems (10);
    recentFiles.restoreFromString (settings.getValue ("recentProjects"));
    detailHeight = settings.getIntValue ("detailHeight", 190);
    ctx.followPlayhead = settings.getBoolValue ("followPlayhead", true);
    engine.metronomeOn = settings.getBoolValue ("metronome", false);

    edit.addChangeListener (this);
    engine.setEdit (&edit);
    engine.setProcessingThreads (settings.getIntValue ("processingThreads", 0));   // 0 = auto (Settings > Processing)
    if (! forScreenshots)
    {
        engine.openDevice();
        ensureBuiltInTemplates();
    }
    else
    {
        // A pretend interface (nothing plays), so tracks show their inputs.
        auto& dm = engine.deviceManager;
        dm.addAudioDeviceType (demo::makeDeviceType());
        dm.setCurrentAudioDeviceType ("Demo", true);
        AudioDeviceManager::AudioDeviceSetup setup;
        setup.inputDeviceName = setup.outputDeviceName = "Audio Interface";
        setup.sampleRate = 48000.0;
        setup.bufferSize = 128;
        setup.useDefaultInputChannels = setup.useDefaultOutputChannels = false;
        setup.inputChannels.setRange (0, 8, true);
        setup.outputChannels.setRange (0, 8, true);
        dm.setAudioDeviceSetup (setup, false);
        dm.addAudioCallback (&engine);
    }

    if (host.known.getNumTypes() == 0 && ! forScreenshots)
    {
        setStatus ("First run: scanning your VST3 plug-ins in the background...");
        host.startScan (false);
    }

    CloudController::Hooks hooks;
    hooks.saveProject = [this] (std::function<void (bool)> done) { save (std::move (done)); };
    hooks.openProject = [this] (const File& f)
    {
        autosaveFileFor (f).deleteFile();
        loadProjectFile (f, f, [this] { updateTitle(); });
    };
    hooks.confirmDiscard = [this] (std::function<void()> proceed) { confirmDiscard (std::move (proceed)); };
    hooks.setStatus = [this] (const String& m) { setStatus (m); };
    hooks.projectsDir = [] { return getProjectsDir(); };
    hooks.menuChanged = [this] { menuItemsChanged(); };
    hooks.setAsideChanged = [this] { showSetAsideBar(); };
    cloud = std::make_unique<CloudController> (ctx, settings, hooks);
    cloud->screenshotMode = forScreenshots;
    addAndMakeVisible (cloud->getStatusComponent());

    notes = std::make_unique<NotesController> (ctx, *cloud);
    ctx.notes = notes.get();
    notes->reveal = [this] (int trackId, double beat)
    {
        showView (MainView::arrange);
        arrangement.reveal (trackId, beat);
    };
    notes->addChangeListener (this);

    compare = std::make_unique<Compare> (engine, edit, settings);
    ctx.compare = compare.get();

    // Control surfaces (docs/controllers.md): the APCs and the Launchpad light up and launch clips as soon as they're
    // plugged in. Not for --screenshots, which mustn't light up whatever is on the desk.
    if (! forScreenshots)
    {
        surfaces = std::make_unique<control::ControlSurfaces> (edit, engine, &settings);
        surfaces->getSelectedTrack = [this] { return ctx.selection.trackId; };
        surfaces->selectTrack = [this] (int id) { ctx.selectTrack (id); };
        surfaces->onChange = [this] { session.repaint(); arrangement.repaint(); loopView.repaint(); };
        surfaces->showStatus = [this] (const String& st) { setStatus (st); };
        userMaps = std::make_unique<control::UserMaps> (control::getControllersDir());
        surfaces->setUserMaps (userMaps.get());
        ctx.surfaces = surfaces.get();
        surfaces->refresh();

        // Making your own map: learn mode lies over the window, and asks before replacing a control.
        learnOverlay = std::make_unique<LearnOverlay> (ctx);
        addChildComponent (*learnOverlay);
        surfaces->onLearned = [this] (const String& what)
        {
            learnOverlay->setMessage (what + " Click something else to map another control, or Done.");
            setStatus (what);
        };
        surfaces->askReplace = [] (const String& question, std::function<void (bool)> answer)
        {
            AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Replace it?", question, "Replace", "Keep It", nullptr,
                                          ModalCallbackFunction::create ([answer] (int r) { answer (r == 1); }));
        };
        learnOverlay->onDone = [this] (const String& mapId)
        {
            if (mapId.isNotEmpty())
                showControllerMapWindow (ctx, mapId);
        };
        ctx.startLearning = [this] (const String& port)
        {
            if (surfaces == nullptr)
                return;
            if (auto r = surfaces->beginLearn (port); r.failed())
            {
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Map a controller", r.getErrorMessage());
                return;
            }
            learnOverlay->setBounds (getLocalBounds());
            learnOverlay->setMessage ({});
            learnOverlay->start();
        };
        ctx.learnFor = [this] (const String& port, const control::LearnTarget& target)
        {
            ctx.startLearning (port);
            if (surfaces->isLearning())
                learnOverlay->pick (target, {});
        };
        ctx.showControllerMap = [this] (const String& mapId) { showControllerMapWindow (ctx, mapId); };
    }

    // AI assistant (MCP) connection: off unless you turned it on (Options > AI Assistant).
    if (! forScreenshots)
    {
        aiAssistant = std::make_shared<assistant::Service> (ctx);
        connectAssistantToProjects();
        aiAssistant->onActivity = [this] { showAssistantBar(); };
    }

    updateNotice = std::make_unique<UpdateNotice> (settings, [this] { openPatcher(); });
    updateNotice->onShowOrHide = [this] { resized(); };
    addChildComponent (*updateNotice);

    // A song shared so you push only some tracks: say which, dim the rest, outline yours.
    pushBanner.setColour (Label::backgroundColourId, theme::accent);
    pushBanner.setColour (Label::textColourId, theme::textDark);
    pushBanner.setFont (theme::font (13.0f));
    pushBanner.setJustificationType (Justification::centredLeft);
    pushBanner.setBorderSize ({ 0, 12, 0, 12 });
    addChildComponent (pushBanner);
    ctx.pushTracksChanged = [this] { showPushBanner(); };

    // Help > Getting Started: the checklist (a new install shows it) and Show Me's ring.
    gettingStarted.onShowMe = [this] (const String& id) { showMeStep (id); };
    gettingStarted.onLayoutChanged = [this] { placeGettingStarted(); menuItemsChanged(); };
    addChildComponent (gettingStarted);
    addChildComponent (spotlight);

    // Changes set aside while you listen to a newer revision: put them back from here.
    setAsideBar.putBack.onClick = [this] { if (cloud != nullptr) cloud->putBackChanges(); };
    setAsideBar.forget.onClick = [this] { if (cloud != nullptr) cloud->forgetSetAside(); };
    addChildComponent (setAsideBar);

    // Audio files or plug-ins the song uses that aren't on this computer.
    ctx.showMissing = [this]
    {
        refreshMissing();
        MissingWindow::show (ctx, missingNow, [this] { refreshMissing(); });
    };
    missingBar.show.onClick = [this] { ctx.showMissing(); };
    missingBar.close.onClick = [this] { missingHidden = true; refreshMissing(); };
    addChildComponent (missingBar);

    // The song's disk was unplugged, or its folder moved.
    awayBar.show.setButtonText ("Save As...");
    awayBar.show.onClick = [this] { saveAs(); };
    awayBar.close.setVisible (false);   // it stays until the song is somewhere
    addChildComponent (awayBar);

    // While an AI app works in the session: what it's doing, and a way to make it stop and wait.
    assistantBar.pause.onClick = [this]
    {
        if (aiAssistant != nullptr)
            aiAssistant->setPaused (! aiAssistant->isPaused());
    };
    addChildComponent (assistantBar);

    // Space starts and stops from anywhere in Lathe: the mixer, a focused button, a plug-in window.
    if (! forScreenshots)
        globalkeys::install ([this]
        {
            if (! CompareWindow::takeSpace())   // Compare in front: Space plays the comparison
            {
                if (compare != nullptr && compare->isPlaying())
                    compare->stop();
                engine.togglePlay();
            }
        });

    // Cmd/Ctrl+S and the other file shortcuts work with a plug-in's window in front, too.
    if (! forScreenshots)
        globalkeys::installCommands ([this] (const KeyPress& k) { return fileShortcutFromAnotherWindow (k); });

    setSize (1360, 860);
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    engine.finishAllRecording();   // while there's still a window to tell (closing asked already; this is for any other way out)
    engine.onRecordingFinished = nullptr;
    engine.onTakesNoted = nullptr;
    engine.onRecordingProblem = nullptr;
    opener.reset();   // plug-ins it loaded go before the host that made them
    UndoHistoryWindow::closeIfOpen();
    MissingWindow::closeIfOpen();
    PlayAlongWindow::closeIfOpen();
    CompareWindow::closeIfOpen();
    globalkeys::uninstall();
    globalkeys::installCommands (nullptr);
    stopTimer();
    if (aiAssistant != nullptr)
        aiAssistant->onActivity = nullptr;   // a dialog may keep it alive a moment longer
    aiAssistant.reset();   // before the project and engine it reads
    ctx.startLearning = nullptr;
    ctx.showControllerMap = nullptr;
    learnOverlay.reset();
    ctx.surfaces = nullptr;
    surfaces.reset();      // the pads go dark
    userMaps.reset();
    ctx.compare = nullptr;
    compare.reset();
    notes->removeChangeListener (this);
    ctx.notes = nullptr;
    notes.reset();
    cloud.reset();
    browserWindow.reset();
    settings.setValue ("detailHeight", detailHeight);
    settings.setValue ("recentProjects", recentFiles.toString());
    engine.saveDeviceSettings();
    edit.removeChangeListener (this);

#if JUCE_MAC
    MenuBarModel::setMacMainMenu (nullptr);
#endif
}

//==============================================================================
void MainComponent::startup (const String& commandLine)
{
    if (crashedPluginNote.isNotEmpty())
    {
        Component::SafePointer<MainComponent> safe (this);
        Timer::callAfterDelay (2500, [safe] { if (safe != nullptr) safe->setStatus (safe->crashedPluginNote); });
    }
    // Opened from inside the zip (Windows) or from Downloads without moving it (Mac): say how to fix it.
    if (! forScreenshots)
    {
        const auto problem = PluginHost::installProblem (File::getSpecialLocation (File::currentExecutableFile));
        if (problem.isNotEmpty())
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Lathe isn't installed yet", problem);
    }

    // Anonymous milestones: asked once, on a brand-new install only (Main.cpp sets askMilestones
    // when there was no settings file), after the window is up. Never after an update.
    // Nothing is sent unless they say yes (Cloud/Milestones.h).
    if (! forScreenshots)
    {
        milestones::startup (settings, settings.getBoolValue ("askMilestones", false));
        if (milestones::shouldAsk (settings))
        {
            Component::SafePointer<MainComponent> safe (this);
            Timer::callAfterDelay (1200, [safe]
            {
                if (safe != nullptr && milestones::shouldAsk (safe->settings))
                    showMilestonesDialog (safe->settings);
            });
        }
        else
        {
            // Crashed last time? Ask before sending the report (or follow Settings > Privacy).
            Component::SafePointer<MainComponent> safe (this);
            Timer::callAfterDelay (1500, [safe]
            {
                if (safe != nullptr)
                    handleCrashReports (safe->settings);
            });
        }
    }

    const auto arg = commandLine.unquoted().trim();
    if (arg.isNotEmpty() && File::isAbsolutePath (arg) && File (arg).existsAsFile())
    {
        openProject (File (arg));
        return;
    }

    recoverUnsavedSong ([this] { openLastOrNew(); });
}

void MainComponent::recoverUnsavedSong (std::function<void()> otherwise)
{
    // A song whose disk went away, with changes only this computer has.
    if (! forScreenshots)
        for (auto& copy : getUnsavedDir().findChildFiles (File::findFiles, false, "*.lathe-autosave"))
            if (const auto path = JSON::parse (copy)[Edit::kSafetyCopyOf].toString(); File::isAbsolutePath (path) && Edit::safetyCopyFor (File (path)) == copy)
            {
                recoverSafetyCopy (File (path), copy, std::move (otherwise));
                return;
            }

    // There's only ever one Lathe, and saving or dropping a song takes its autosave away, so one
    // that's here was left by a crash. The newest, if there are more.
    File newest;
    if (! forScreenshots)
        for (auto& folder : getUnsavedDir().findChildFiles (File::findDirectories, false))
            if (const auto f = Edit::untitledAutosaveIn (folder); f.existsAsFile()
                && (newest == File() || f.getLastModificationTime() > newest.getLastModificationTime()))
                newest = f;
    if (newest == File())
    {
        otherwise();
        return;
    }

    const auto folder = newest.getParentDirectory();
    const auto note = Edit::untitledTakesIn (folder);
    const bool recording = note.existsAsFile();
    auto options = MessageBoxOptions()
                       .withIconType (MessageBoxIconType::QuestionIcon)
                       .withTitle ("Recover your unsaved song?")
                       .withMessage (String ("Lathe closed unexpectedly ") + (recording ? "while you were recording into" : "with")
                                     + " a song you hadn't saved yet. Lathe kept a copy from "
                                     + newest.getLastModificationTime().toString (true, true, false)
                                     + ".\n\nIf you discard it, its recordings stay in " + folder.getFileName() + " in Documents/Lathe/Unsaved.")
                       .withButton ("Recover")
                       .withButton ("Discard")
                       .withButton ("Ask Me Later");
    AlertWindow::showAsync (options, [this, newest, note, folder, otherwise] (int button)
    {
        // JUCE numbers buttons 1, 2, ... and the last one 0 (so Escape picks it).
        if (button == 1)
        {
            loadProjectFile (newest, newest, [this, folder, note]
            {
                if (edit.projectFile != File() || edit.workDir != folder)
                    return;   // it didn't open
                edit.dirty = true;
                setStatus ("Recovered your unsaved song. Save it to give it a name.");
                recoverTakes (note);
                updateTitle();
            });
            return;
        }
        if (button == 2)
        {
            newest.deleteFile();
            note.deleteFile();
        }
        otherwise();
    });
}

void MainComponent::recoverSafetyCopy (const File& song, const File& copy, std::function<void()> otherwise)
{
    const auto name = song.getFileNameWithoutExtension();
    const bool there = song.getParentDirectory().isDirectory();
    auto options = MessageBoxOptions()
                       .withIconType (MessageBoxIconType::QuestionIcon)
                       .withTitle ("Recover your changes to \"" + name + "\"?")
                       .withMessage ("The disk or folder this song is on was gone when Lathe closed, and it had changes you hadn't saved. "
                                     "Lathe kept a copy from " + copy.getLastModificationTime().toString (true, true, false) + ".\n\n"
                                     + (there ? String ("The song is back where it was, so you can save them there.")
                                              : "It isn't back yet, so its audio is silent until it is:\n" + song.getParentDirectory().getFullPathName()))
                       .withButton ("Recover")
                       .withButton ("Discard")
                       .withButton ("Ask Me Later");
    AlertWindow::showAsync (options, [this, song, copy, otherwise] (int button)
    {
        if (button == 1)
        {
            loadProjectFile (song, copy, [this, song]
            {
                if (edit.projectFile != song)
                    return;   // it didn't open
                edit.dirty = true;
                setStatus ("Recovered your changes. Save the song to keep them.");
                if (! edit.isAway())
                    recoverTakes (edit.takesFile(), true);
                checkAway();
                updateTitle();
            });
            return;
        }
        if (button == 2)
            copy.deleteFile();
        otherwise();
    });
}

bool MainComponent::recoverTakes (const File& noteFile, bool audioOnly)
{
    if (! noteFile.existsAsFile())
        return false;
    auto note = takes::Note::fromVar (JSON::parse (noteFile));
    if (audioOnly)
        note.midi.clear();
    const auto names = takes::recover (edit, note);
    if (! names.isEmpty())
    {
        engine.rebuild();
        edit.needsRebuild = false;
        edit.dirty = true;
        refreshAll();
        setStatus ("Recovered the recording on " + names.joinIntoString (", ") + ". Save the song to keep it.");
        autosaveNow();   // before the note goes, so it's never in neither
    }
    noteFile.deleteFile();
    return ! names.isEmpty();
}

void MainComponent::openLastOrNew()
{
    const auto last = File (settings.getValue ("lastProject"));

    // A new install: open a finished-sounding song, made with Lathe's own instruments, so the
    // first thing anyone does is press play. Once only; File > New from Template > Welcome to Lathe brings it back.
    if (! settings.containsKey ("welcomeSongShown"))
    {
        settings.setValue ("welcomeSongShown", true);
        if (! last.existsAsFile())
        {
            openWelcomeSong();
            return;
        }
    }

    if (settings.getValue ("startup", "last") == "last" && last.existsAsFile())
    {
        openProject (last);
        return;
    }

    newProject (getTemplatesDir().getChildFile (settings.getValue ("defaultTemplate", "Basic") + kProjectExtension));
}

void MainComponent::openWelcomeSong()
{
    File song;
    if (const auto r = welcome::write (getProjectsDir(), song); r.failed())
    {
        setStatus ("Couldn't open the welcome song: " + r.getErrorMessage());
        return;
    }
    openProject (song);
    welcomeSongFile = song;
    welcomeHint = "This song was made in Lathe with its built-in instruments. Press Space to play it, "
                  "then change anything: it's yours.";
    setStatus (welcomeHint);
}

Array<File> MainComponent::templateFiles()
{
    auto files = getTemplatesDir().findChildFiles (File::findFiles, false, "*" + String (kProjectExtension));
    files.sort();
    return files;
}

void MainComponent::deleteTemplate (const File& f)
{
    const auto name = f.getFileNameWithoutExtension();
    Component::SafePointer<MainComponent> safe (this);
    AlertWindow::showAsync (MessageBoxOptions()
                                .withIconType (MessageBoxIconType::NoIcon)
                                .withTitle ("Delete the template \"" + name + "\"?")
                                .withMessage (String ("It goes to the ")
                                             #if JUCE_WINDOWS
                                              + "Recycle Bin"
                                             #else
                                              + "Trash"
                                             #endif
                                              + ". Projects you made from it aren't affected.")
                                .withButton ("Delete")
                                .withButton ("Cancel"),
                            [safe, f, name] (int button)
    {
        if (safe == nullptr || button != 1)
            return;
        auto& props = safe->settings;
        if (! f.moveToTrash() && ! f.deleteFile())
        {
            safe->setStatus ("Couldn't delete " + f.getFullPathName());
            return;
        }
        // Keep a deleted built-in from coming back next time Lathe starts.
        if (name == "Basic" || name == "8-Input Tracking")
        {
            auto hidden = StringArray::fromLines (props.getValue ("hiddenTemplates"));
            hidden.addIfNotAlreadyThere (name);
            hidden.removeEmptyStrings();
            props.setValue ("hiddenTemplates", hidden.joinIntoString ("\n"));
        }
        // New Project used it: fall back to another template (or a blank project).
        if (props.getValue ("defaultTemplate", "Basic") == name)
        {
            const auto rest = safe->templateFiles();
            props.setValue ("defaultTemplate", rest.isEmpty() ? String() : rest[0].getFileNameWithoutExtension());
        }
        safe->menuItemsChanged();
        safe->setStatus ("Deleted the template \"" + name + "\".");
    });
}

void MainComponent::ensureBuiltInTemplates()
{
    getTemplatesDir().createDirectory();

    // Built-in templates you deleted stay deleted (File > New from Template > Restore brings them back).
    const auto hidden = StringArray::fromLines (settings.getValue ("hiddenTemplates"));
    auto writeTemplate = [hidden] (const String& name, std::function<void (Edit&)> build)
    {
        auto f = getTemplatesDir().getChildFile (name + kProjectExtension);
        if (f.existsAsFile() || hidden.contains (name))
            return;
        Edit e;
        build (e);
        f.replaceWithText (JSON::toString (e.toVar (true)));
    };

    writeTemplate ("Basic", [] (Edit& e)
    {
        auto a1 = e.addTrack (TrackKind::audio, "Audio 1");
        a1->input = { 0, false };
        auto a2 = e.addTrack (TrackKind::audio, "Audio 2");
        a2->input = { 1, false };
        e.addTrack (TrackKind::midi, "MIDI 1");
        e.addTrack (TrackKind::bus, "A Reverb");
        e.addTrack (TrackKind::bus, "B Delay");
    });

    // Eight inputs on their own tracks, monitored through the interface's own
    // direct monitoring (zero latency) rather than through Lathe.
    writeTemplate ("8-Input Tracking", [] (Edit& e)
    {
        for (int i = 0; i < 8; ++i)
        {
            auto t = e.addTrack (TrackKind::audio, "Input " + String (i + 1));
            t->input = { i, false };
            t->monitor = (int) Monitor::off;
        }
        e.addTrack (TrackKind::midi, "MIDI 1");
        e.addTrack (TrackKind::bus, "A Reverb");
        e.addTrack (TrackKind::bus, "B Delay");
    });
}

Edit::PluginFactory MainComponent::makePluginFactory (StringArray& missing)
{
    return [this, &missing] (const PluginDescription& desc, const MemoryBlock& state, bool separate)
    {
        String error;
        auto slot = engine.makeSlot (desc, state, error, separate);
        if (slot->instance == nullptr)
            missing.addIfNotAlreadyThere (desc.name);
        return slot;
    };
}

void MainComponent::newProject (const File& templateFile, bool blank)
{
    if (stillOpening())
        return;
    if (engine.isPlaying() || engine.isCountingIn())
        engine.stop();

    edit.reset();
    suggestedName = {};
    StringArray missing;

    if (templateFile.existsAsFile())
    {
        const auto data = JSON::parse (templateFile);
        const auto result = edit.loadFrom (data, File(), makePluginFactory (missing));
        if (result.failed())
            setStatus ("Couldn't read template " + templateFile.getFileName() + ": " + result.getErrorMessage());
        edit.projectFile = File();
        edit.workDir = File();
        for (auto& t : edit.tracks)
            t->clips.clear();
    }
    else if (! blank)
    {
        edit.addTrack (TrackKind::audio)->input = { 0, false };
        edit.addTrack (TrackKind::midi);
    }

    // New projects record at the chosen rate (Settings; 48 kHz unless changed). An open
    // project always runs at its own rate, so this only applies here.
    const double newRate = settings.getDoubleValue ("newProjectRate", 48000.0);
    String rateNote;
    if (newRate > 0 && ! engine.setDeviceRate (newRate) && engine.getSampleRate() > 0)
        rateNote = " (your interface can't run at " + String (newRate / 1000.0, 1) + " kHz, so it uses "
                   + String (engine.getSampleRate() / 1000.0, 1) + " kHz)";

    edit.sampleRate = engine.getSampleRate() > 0 ? engine.getSampleRate() : 48000.0;
    ctx.selection = {};
    if (! edit.tracks.empty())
        ctx.selection.trackId = edit.tracks.front()->id;
    showDetail (false);

    engine.rebuild();
    edit.needsRebuild = false;
    edit.dirty = false;
    edit.clearUndo();   // setting the project up isn't something to undo
    if (compare != nullptr)
        compare->projectChanged();   // Before and Now were the old song's
    refreshAll();

    if (cloud != nullptr)
        cloud->projectChanged();

    refreshMissing (true);
    setStatus ((missing.isEmpty() ? (templateFile.existsAsFile() ? "New project from template \"" + templateFile.getFileNameWithoutExtension() + "\"" : String ("New project"))
                                  : "Missing plug-ins: " + missing.joinIntoString (", ")) + rateNote);
}

void MainComponent::openProject (const File& file)
{
    if (opener != nullptr && opener->getFile() == file)
        return;   // already on its way (a Mac sends a file it was started with a second time)
    if (stillOpening())
        return;
    if (! file.existsAsFile())
    {
        setStatus ("Can't find " + file.getFullPathName());
        return;
    }

    const auto autosave = newestAutosaveFor (file);
    const bool changes = autosave.existsAsFile() && autosave.getLastModificationTime() > file.getLastModificationTime();
    const auto note = Edit::takesFileFor (file);
    if (changes || note.existsAsFile())
    {
        const bool recording = note.existsAsFile();
        auto options = MessageBoxOptions()
                           .withIconType (MessageBoxIconType::QuestionIcon)
                           .withTitle (recording ? "Recover your recording?" : "Recover unsaved changes?")
                           .withMessage (recording ? "Lathe closed unexpectedly while you were recording into \"" + file.getFileNameWithoutExtension()
                                         + "\". It can put back what was recorded" + (changes ? ", and the changes you hadn't saved." : ".")
                                         : "Lathe found autosaved changes to \"" + file.getFileNameWithoutExtension()
                                         + "\" that are newer than the saved project (it may have closed unexpectedly).")
                           .withButton ("Recover")
                           .withButton ("Open saved version");
        AlertWindow::showAsync (options, [this, file, autosave, note, changes] (int button)
        {
            loadProjectFile (file, button == 1 && changes ? autosave : file, [this, file, autosave, note, changes, button]
            {
                if (edit.projectFile != file)
                    return;   // it didn't open
                if (button == 1)
                {
                    edit.dirty = edit.dirty || changes;
                    recoverTakes (note);
                }
                else
                {
                    edit.removeAutosave();
                    note.deleteFile();
                }
                updateTitle();
            });
        });
        return;
    }

    loadProjectFile (file, file, [this] { updateTitle(); });
}

bool MainComponent::readProject (const File& readFrom, var& data)
{
    data = JSON::parse (readFrom);
    if (data.isObject())
    {
        data.getDynamicObject()->removeProperty (Edit::kSafetyCopyOf);
        return true;
    }
    AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Can't open project",
                                      readFrom.getFileName() + " isn't a readable Lathe project.");
    return false;
}

void MainComponent::matchProjectRate (const var& data)
{
    if (engine.isPlaying() || engine.isCountingIn())
        engine.stop();

    // Match the device to the project's sample rate, if the interface can do it.
    const double projectRate = data.hasProperty ("sampleRate") ? (double) data["sampleRate"] : 0.0;
    if (projectRate > 0)
        engine.setDeviceRate (projectRate);
}

bool MainComponent::stillOpening()
{
    if (opener == nullptr)
        return false;
    setStatus ("Still opening " + opener->getName() + "...");
    return true;
}

void MainComponent::loadProjectFile (const File& file, const File& readFrom)
{
    if (stillOpening())
        return;
    var data;
    if (! readProject (readFrom, data))
        return;
    matchProjectRate (data);
    StringArray missing;
    finishLoading (file, data, makePluginFactory (missing), missing);
}

void MainComponent::loadProjectFile (const File& file, const File& readFrom, std::function<void()> then)
{
    if (stillOpening())
        return;
    var data;
    if (! readProject (readFrom, data))
        return;

    const double rateBefore = engine.getSampleRate();
    matchProjectRate (data);
    auto o = std::make_unique<ProjectOpener> (*this, file, data, rateBefore, then);
    if (! o->hasSlowPlugins())
    {
        // Only Lathe's own devices: they load in no time, so no window.
        o.reset();
        StringArray missing;
        finishLoading (file, data, makePluginFactory (missing), missing);
        if (then)
            then();
        return;
    }
    opener = std::move (o);
}

void MainComponent::finishLoading (const File& file, const var& data, const Edit::PluginFactory& makePlugin, StringArray& missing)
{
    edit.reset();
    suggestedName = {};
    // The autosave of a song that was never saved: it still has no name, and stays in its folder.
    const bool untitled = file == Edit::untitledAutosaveIn (file.getParentDirectory());
    edit.projectFile = untitled ? File() : file;
    edit.workDir = file.getParentDirectory();

    const auto result = edit.loadFrom (data, edit.workDir, makePlugin);
    if (result.failed())
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Can't open project", result.getErrorMessage());
        newProject ({});
        return;
    }

    ctx.selection = {};
    if (! edit.tracks.empty())
        ctx.selection.trackId = edit.tracks.front()->id;
    showDetail (false);
    engine.seekTo (edit.insertMarker);

    engine.rebuild();
    edit.needsRebuild = false;
    edit.dirty = false;
    edit.clearUndo();   // setting the project up isn't something to undo
    if (compare != nullptr)
        compare->projectChanged();   // Before and Now were the old song's
    refreshAll();

    if (! untitled)
    {
        settings.setValue ("lastProject", file.getFullPathName());
        recentFiles.addFile (file);
        settings.setValue ("recentProjects", recentFiles.toString());
    }
    menuItemsChanged();   // the Mac's menu bar rebuilds only when told
    if (cloud != nullptr)
        cloud->projectChanged();

    refreshMissing (true);

    StringArray problems;
    if (! missing.isEmpty())
        problems.add ("missing plug-ins: " + missing.joinIntoString (", "));
    if (const int n = (int) missingNow.audio.size(); n > 0)
        problems.add (n == 1 ? String ("1 audio file not found") : String (n) + " audio files not found");
    if (engine.getSampleRate() > 0 && std::abs (engine.getSampleRate() - edit.sampleRate) > 0.5)
        problems.add ("project is " + String (edit.sampleRate / 1000.0, 1) + " kHz but the device runs at "
                      + String (engine.getSampleRate() / 1000.0, 1) + " kHz");

    setStatus (problems.isEmpty() ? "Opened " + file.getFileNameWithoutExtension()
                                  : "Opened with problems: " + problems.joinIntoString ("; "));
}

void MainComponent::save (std::function<void (bool)> done)
{
    if (edit.projectFile == File())
    {
        saveAs (done);
        return;
    }

    if (edit.isAway())
    {
        auto options = MessageBoxOptions()
                           .withIconType (MessageBoxIconType::WarningIcon)
                           .withTitle ("\"" + edit.getName() + "\" can't be saved there now")
                           .withMessage ("The disk or folder it's on is gone:\n" + edit.projectFile.getParentDirectory().getFullPathName()
                                         + "\n\nPlug the disk back in and save again, or save the song somewhere else. Until then, Lathe keeps "
                                           "your changes on this computer.")
                           .withButton ("Save As...")
                           .withButton ("Cancel");
        AlertWindow::showAsync (options, [this, done] (int button)
        {
            if (button == 1)
                saveAs (done);
            else if (done)
                done (false);
        });
        return;
    }

    const auto file = edit.projectFile;
    const auto text = JSON::toString (edit.toVar (false));

    // Keep the previous version as a .bak, then replace atomically.
    if (file.existsAsFile())
        file.copyFileTo (file.getSiblingFile (file.getFileName() + ".bak"));

    TemporaryFile temp (file);
    const bool ok = temp.getFile().replaceWithText (text) && temp.overwriteTargetFileWithTemporary();

    if (ok)
    {
        edit.dirty = false;
        edit.removeAutosave();
        settings.setValue ("lastProject", file.getFullPathName());
        recentFiles.addFile (file);
        settings.setValue ("recentProjects", recentFiles.toString());
        menuItemsChanged();
        setStatus ("Saved " + file.getFullPathName());
        if (cloud != nullptr)
            cloud->projectChanged (false);
    }
    else
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Save failed",
                                          "Couldn't write " + file.getFullPathName());
    }

    updateTitle();
    if (done)
        done (ok);
}

void MainComponent::saveAs (std::function<void (bool)> done)
{
    getProjectsDir().createDirectory();
    chooser = std::make_unique<FileChooser> ("Save project as", getProjectsDir().getChildFile (edit.projectFile != File() || suggestedName.isEmpty() ? edit.getName() : suggestedName), "*.lathe");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
                          [this, done] (const FileChooser& fc)
    {
        const auto chosen = fc.getResult();
        if (chosen == File())
        {
            if (done) done (false);
            return;
        }
        saveTo (chosen, done);
    });
}

namespace
{
/** Save As: copies the project's audio into the new folder off the message thread, with a
    progress bar, the file it's on, and Cancel. */
class CopyAudioThread : public ThreadWithProgressWindow
{
public:
    using Copies = std::vector<std::pair<File, File>>;   // from, to
    using Done = std::function<void (std::vector<bool> copied, bool cancelled)>;

    CopyAudioThread (const String& projectName, Copies c, Done d)
        : ThreadWithProgressWindow ("Saving \"" + projectName + "\"...", true, true, 10000, "Cancel"),
          copies (std::move (c)), done (std::move (d)) {}

    void run() override
    {
        int64 total = 0;
        for (auto& [from, to] : copies)
            total += jmax ((int64) 1, from.getSize());
        int64 before = 0;
        for (size_t i = 0; i < copies.size(); ++i)
        {
            const auto& [from, to] = copies[i];
            setStatusMessage ("Copying " + from.getFileName()
                              + (copies.size() > 1 ? " (" + String ((int) i + 1) + " of " + String ((int) copies.size()) + ")" : String()));
            const auto size = jmax ((int64) 1, from.getSize());
            const auto r = copyFileWithProgress (from, to, [&] (double p)
            {
                setProgress (((double) before + p * (double) size) / (double) total);
                return ! threadShouldExit();
            });
            copied.push_back (r.wasOk());
            before += size;
            if (threadShouldExit())
                return;
        }
    }

    void threadComplete (bool cancelled) override
    {
        copied.resize (copies.size(), false);
        done (std::move (copied), cancelled);
        MessageManager::callAsync ([this] { delete this; });
    }

private:
    Copies copies;
    Done done;
    std::vector<bool> copied;
};
} // namespace

void MainComponent::saveTo (const File& chosen, std::function<void (bool)> done, bool inBackground)
{
    // Every project gets its own folder: Name/Name.lathe, Name/Audio, Name/Exports.
    const auto name = chosen.getFileNameWithoutExtension();
    auto folder = chosen.getParentDirectory();
    if (folder.getFileName() != name)
        folder = folder.getChildFile (name);
    const bool folderWasThere = folder.isDirectory();
    folder.createDirectory();
    const auto newFile = folder.getChildFile (name + kProjectExtension);
    const auto audioDir = folder.getChildFile ("Audio");
    const bool audioDirWasThere = audioDir.isDirectory();

    // Bring all audio into the new folder so the project is self-contained: each file once, under
    // its own name (or "Name 2" if that's taken).
    CopyAudioThread::Copies copies;
    std::set<String> planned, taken;
    auto plan = [&] (const File& file)
    {
        if (! file.existsAsFile() || file.isAChildOf (folder) || ! planned.insert (file.getFullPathName()).second)
            return;
        auto dest = audioDir.getChildFile (file.getFileName());
        for (int n = 2; dest.exists() || taken.count (dest.getFullPathName()) > 0; ++n)
            dest = audioDir.getChildFile (file.getFileNameWithoutExtension() + " " + String (n) + file.getFileExtension());
        taken.insert (dest.getFullPathName());
        copies.push_back ({ file, dest });
    };
    for (auto& f : edit.audioFilesUsed())   // arrangement and launch clips, and plug-ins' samples
        plan (f);
    if (! copies.empty())
        audioDir.createDirectory();

    Component::SafePointer<MainComponent> self (this);
    auto finish = [self, copies, folder, folderWasThere, audioDir, audioDirWasThere, newFile, done]
                  (std::vector<bool> copied, bool cancelled)
    {
        if (cancelled)
        {
            // Leave the disk as it was: no copies, and no folders we made.
            for (size_t i = 0; i < copies.size(); ++i)
                if (copied[i])
                    copies[i].second.deleteFile();
            if (! audioDirWasThere)
                audioDir.deleteFile();   // only if it's empty
            if (! folderWasThere)
                folder.deleteFile();
            if (self != nullptr)
                self->setStatus ("Save As cancelled. Nothing was saved.");
            if (done)
                done (false);
            return;
        }
        if (self == nullptr)
            return;

        std::map<String, File> moved;
        int failures = 0;
        for (size_t i = 0; i < copies.size(); ++i)
        {
            if (copied[i])
                moved[copies[i].first.getFullPathName()] = copies[i].second;
            else
                ++failures;
        }
        self->edit.relinkAudioFiles (moved);

        const auto before = self->edit.autosaveFile();   // under its old name, or none
        self->edit.projectFile = newFile;
        self->edit.workDir = folder;
        self->engine.rebuild();
        self->save ([before, done] (bool ok)
        {
            // What it held is in the new file: left behind, it would be offered as if Lathe had crashed.
            if (ok && before != File())
                before.deleteFile();
            if (done)
                done (ok);
        });
        if (failures > 0)
            self->setStatus (String (failures) + " audio file(s) couldn't be copied into the project folder.");
    };

    if (copies.empty())
    {
        finish ({}, false);
        return;
    }
    if (! inBackground)
    {
        std::vector<bool> copied;
        for (auto& [from, to] : copies)
            copied.push_back (copyFileWithProgress (from, to).wasOk());
        finish (std::move (copied), false);
        return;
    }
    (new CopyAudioThread (name, std::move (copies), std::move (finish)))->launchThread();
}

void MainComponent::connectAssistantToProjects()
{
    // File > New, Open and Save for the AI assistant's tools: the same as the menu, without
    // dialogs (the tools have already settled unsaved changes, and say what went wrong).
    auto& hooks = aiAssistant->projectHooks();
    hooks.gettingStarted = [this] (const String& action, const String& step, String& error) -> var
    {
        if (action == "show")
            gettingstarted::show (settings);
        else if (action == "hide")
            gettingstarted::hide (settings);
        else if (action == "show_me")
        {
            const auto* st = gettingstarted::find (step);
            if (st == nullptr)
            {
                error = "No step called \"" + step + "\": played, interface, recorded, exported or shared.";
                return {};
            }
            if (! gettingStarted.wanted())
                gettingstarted::show (settings);
            showMeStep (step);
            auto out = gettingstarted::status (settings);
            out.getDynamicObject()->setProperty ("pointedAt", String (st->title));
            return out;
        }
        return gettingstarted::status (settings);
    };
    hooks.newProject = [this] (const File& templateFile) -> String
    {
        newProject (templateFile);
        updateTitle();
        return {};
    };
    hooks.openProject = [this] (const File& file) -> String
    {
        const auto autosave = newestAutosaveFor (file);
        if (autosave.existsAsFile() && autosave.getLastModificationTime() > file.getLastModificationTime())
            return "Lathe has autosaved changes to it that are newer than the saved project (it may have closed unexpectedly). "
                   "Open it with File > Open, which asks whether to recover them.";
        if (Edit::takesFileFor (file).existsAsFile())
            return "Lathe closed unexpectedly while someone was recording into it. "
                   "Open it with File > Open, which asks whether to recover the recording.";
        if (! JSON::parse (file).isObject())
            return file.getFileName() + " isn't a readable Lathe project.";
        loadProjectFile (file, file);
        updateTitle();
        return edit.projectFile == file ? String() : "Lathe couldn't read it.";
    };
    hooks.save = [this] (const File& saveAs) -> String
    {
        bool ok = false;
        if (saveAs == File())
        {
            if (edit.projectFile == File())
                return "it has never been saved, so it needs a name.";
            if (edit.isAway())   // (save would ask)
                return "the disk or folder it's on is gone (" + edit.projectFile.getParentDirectory().getFullPathName()
                       + "). Its changes are kept on this computer. Plug the disk back in, or save it with a new name.";
            save ([&ok] (bool r) { ok = r; });
        }
        else
        {
            saveTo (saveAs, [&ok] (bool r) { ok = r; }, false);   // the tool waits for the answer
        }
        return ok ? String() : "Lathe couldn't write " + (saveAs == File() ? edit.projectFile : saveAs).getFullPathName() + ".";
    };
}

void MainComponent::saveAsTemplate()
{
    askForText ("Save as template", "Name for the template (tracks, routing and plug-ins are saved; clips are not):",
                edit.getName(), [this] (const String& name)
    {
        getTemplatesDir().createDirectory();
        const auto f = getTemplatesDir().getChildFile (File::createLegalFileName (name) + kProjectExtension);
        if (f.replaceWithText (JSON::toString (edit.toVar (true))))
        {
            menuItemsChanged();
            setStatus ("Saved template \"" + name + "\". Choose it in File > New from Template, or make it the default in Settings.");
        }
        else
            setStatus ("Couldn't write " + f.getFullPathName());
    });
}

void MainComponent::confirmDiscard (std::function<void()> proceed)
{
    // A take that's running goes into the song first, so the question is about it too.
    engine.finishAllRecording();
    if (! edit.dirty)
    {
        proceed();
        return;
    }

    AlertWindow::showYesNoCancelBox (MessageBoxIconType::QuestionIcon, "Save changes?",
                                     "Save the changes to \"" + edit.getName() + "\" first?",
                                     "Save", "Don't save", "Cancel", nullptr,
                                     ModalCallbackFunction::create ([this, proceed] (int result)
    {
        if (result == 1)
        {
            save ([proceed] (bool ok) { if (ok) proceed(); });
        }
        else if (result == 2)
        {
            // Not keeping them: the autosave goes too, or opening the song next time would offer
            // to "recover" changes you chose to throw away, as if Lathe had crashed.
            edit.removeAutosave();
            proceed();
        }
    }));
}

void MainComponent::writeAutosave()
{
    if (edit.dirty && ! engine.isRecording())
        autosaveNow();
}

void MainComponent::autosaveNow()
{
    if (forScreenshots || opener != nullptr)
        return;
    if (edit.projectFile == File())
        edit.ensureWorkDir();   // never saved: in its folder in Documents/Lathe/Unsaved
    auto song = edit.toVar (false);
    if (edit.isAway())
    {
        getUnsavedDir().createDirectory();
        song.getDynamicObject()->setProperty (Edit::kSafetyCopyOf, edit.projectFile.getFullPathName());
    }
    edit.autosaveFile().replaceWithText (JSON::toString (song));
}

File MainComponent::newestAutosaveFor (const File& project) const
{
    const auto beside = autosaveFileFor (project), safe = Edit::safetyCopyFor (project);
    return safe.existsAsFile() && (! beside.existsAsFile() || safe.getLastModificationTime() > beside.getLastModificationTime()) ? safe : beside;
}

void MainComponent::checkAway()
{
    const auto gone = edit.isAway() ? edit.projectFile : File();
    if (gone == awaySong || opener != nullptr || forScreenshots)
        return;
    const bool back = awaySong != File() && awaySong == edit.projectFile;
    awaySong = gone;
    refreshMissing();   // with the disk goes its audio; with it back, it plays again
    if (gone != File())
    {
        writeAutosave();   // on this computer, at once: the last one may have gone with the disk
        setStatus ("The disk or folder \"" + edit.getName() + "\" is on is gone.");
    }
    else if (back)
    {
        // A take that was running when it went. (MIDI takes are in the song: they don't need a disk.)
        const bool tookBack = ! engine.isRecording() && recoverTakes (edit.takesFile(), true);
        if (edit.dirty)
            autosaveNow();   // beside the song again
        if (! edit.dirty || edit.autosaveFile().existsAsFile())
            Edit::safetyCopyFor (edit.projectFile).deleteFile();
        if (! tookBack)   // (it has said so)
            setStatus ("\"" + edit.getName() + "\" is back." + (edit.dirty ? " Save it to keep your changes." : ""));
    }
    awayBar.text.setText ("The disk or folder \"" + edit.getName() + "\" is on is gone. Plug it back in to go on. "
                          "Until then, Lathe keeps your changes on this computer.", dontSendNotification);
    awayBar.setVisible (gone != File());
    resized();
}

void MainComponent::reloadMissingPlugins()
{
    int reloaded = 0;
    std::vector<std::shared_ptr<Track>> master { edit.master };
    for (auto* list : { &edit.tracks, &edit.buses, &master })
    {
        for (auto& t : *list)
        {
            if (t == nullptr)
                continue;
            for (auto& slot : t->plugins)
            {
                if (slot->instance != nullptr)
                    continue;
                String error;
                auto fresh = engine.makeSlot (slot->description, slot->savedState, error, slot->separate);
                if (fresh->instance != nullptr)
                {
                    fresh->bypassed = slot->bypassed.load();
                    fresh->uid = slot->uid;
                    slot = fresh;
                    ++reloaded;
                }
            }
        }
    }
    if (reloaded > 0)
    {
        edit.changed();
        setStatus ("Loaded " + String (reloaded) + " plug-in(s) that were missing before the scan.");
        refreshMissing();
    }
}

void MainComponent::openPluginBrowser()
{
    if (browserWindow == nullptr)
        browserWindow = std::make_unique<PluginBrowserWindow> (ctx);
    browserWindow->show();
}

void MainComponent::importAudio()
{
    chooser = std::make_unique<FileChooser> ("Import audio", File::getSpecialLocation (File::userMusicDirectory),
                                             "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                          [this] (const FileChooser& fc)
    {
        int trackIndex = -1;
        for (size_t i = 0; i < edit.tracks.size(); ++i)
            if (edit.tracks[i]->id == ctx.selection.trackId)
                trackIndex = (int) i;
        arrangement.importFiles (fc.getResults(), trackIndex, edit.insertMarker);
    });
}

void MainComponent::importMidi()
{
    chooser = std::make_unique<FileChooser> ("Import MIDI file", File::getSpecialLocation (File::userMusicDirectory), "*.mid;*.midi");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                          [this] (const FileChooser& fc)
    {
        // Onto the selected MIDI track at the insert marker; otherwise onto new tracks.
        int trackIndex = -1;
        for (size_t i = 0; i < edit.tracks.size(); ++i)
            if (edit.tracks[i]->id == ctx.selection.trackId)
                trackIndex = (int) i;
        arrangement.importMidiFiles (fc.getResults(), trackIndex, edit.insertMarker);
    });
}

void MainComponent::importFolder()
{
    if (engine.isRecording())
    {
        setStatus ("Stop recording first.");
        return;
    }
    confirmDiscard ([this]
    {
        auto start = File (settings.getValue ("stemFolder"));
        start = start.isDirectory() ? start.getParentDirectory() : File::getSpecialLocation (File::userMusicDirectory);
        chooser = std::make_unique<FileChooser> ("Choose a folder of stems", start);
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                              [this] (const FileChooser& fc)
        {
            const auto folder = fc.getResult();
            if (folder.isDirectory())
                newProjectFromFolder (folder);
        });
    });
}

void MainComponent::newProjectFromFolder (const File& folder)
{
    const auto found = stemfolder::find (folder);
    if (found.audio.isEmpty() && found.midi.isEmpty())
    {
        // The song that was open stays open.
        setStatus ("There are no audio or MIDI files in " + folder.getFileName()
                   + " (Lathe imports WAV, AIFF, FLAC, MP3, Ogg and MIDI files, not ones in folders inside it).");
        return;
    }
    settings.setValue ("stemFolder", folder.getFullPathName());

    // Read everything first: the MIDI files may say the song's tempo, and audio clips are
    // measured in beats, so the tempo has to be set before they go in.
    std::vector<midiimport::Contents> midi;
    String problem;
    double tempo = 0.0;
    std::vector<AutoPoint> tempoChanges;
    int sigNum = 0, sigDen = 0;
    for (auto& f : found.midi)
    {
        midi.push_back (midiimport::read (f));
        auto& c = midi.back();
        if (c.error.isNotEmpty() && problem.isEmpty())
            problem = f.getFileName() + ": " + c.error;
        // The first file that says a tempo, or better, one that has the song's tempo changes.
        if (c.error.isEmpty() && c.tempo > 0.0 && (tempo <= 0.0 || (tempoChanges.empty() && ! c.tempoChanges.empty())))
        {
            tempo = c.tempo;
            tempoChanges = c.tempoChanges;
            sigNum = c.timeSigNum;
            sigDen = c.timeSigDen;
        }
    }

    // Stems are usually all at one rate: run the new project at it, so they go in untouched
    // (otherwise each one is converted to the project's rate).
    std::map<int, int> rates;
    for (auto& f : found.audio)
        if (std::unique_ptr<AudioFormatReader> r (ctx.pool.formats.createReaderFor (f)); r != nullptr)
            ++rates[roundToInt (r->sampleRate)];
    int stemRate = 0, most = 0;
    for (auto& [rate, n] : rates)
        if (n > most) { stemRate = rate; most = n; }

    newProject ({}, true);
    if (stemRate > 0 && std::abs (engine.getSampleRate() - stemRate) > 0.5)
        engine.setDeviceRate ((double) stemRate);
    edit.sampleRate = engine.getSampleRate() > 0 ? engine.getSampleRate() : (stemRate > 0 ? (double) stemRate : 48000.0);
    if (tempo > 0.0)
        edit.tempo = jlimit (20.0, 400.0, tempo);
    edit.tempoLane.points = tempoChanges;
    if (sigNum > 0 && sigDen > 0)
    {
        edit.timeSigNum = sigNum;
        edit.timeSigDen = sigDen;
    }

    // Names come from all the files together (so what they all start with goes from each), and
    // the tracks end up in the files' name order, audio and MIDI mixed.
    Array<File> all (found.audio);
    all.addArray (found.midi);
    std::sort (all.begin(), all.end(), [] (const File& a, const File& b) { return a.getFileName().compareNatural (b.getFileName()) < 0; });
    const auto allNames = stemfolder::trackNames (all);

    // Each audio file on its own track from the start of the song, copied in on a background
    // thread (a progress window names each file). The rest happens once they're in.
    auto finish = [this, folder, found, midi = std::move (midi), problem, tempo, all, allNames]
                  (const std::vector<ArrangementView::ImportedFile>& results)
    {
        auto nameOf  = [&] (const File& f) { return allNames[all.indexOf (f)]; };
        std::map<int, int> order;   // track id -> its file's place in `all`
        int audioTracks = 0, unreadable = 0;
        for (auto& r : results)
        {
            auto tr = edit.findTrack (r.trackId);
            if (tr == nullptr) { ++unreadable; continue; }
            tr->name = nameOf (r.source);
            order[tr->id] = all.indexOf (r.source) * 100;
            for (auto& c : tr->clips)
                c.name = tr->name;
            ++audioTracks;
        }

        // A MIDI file with one part is one track named after the file; one with several parts (a
        // whole song's MIDI) gets a track for each, named after its parts.
        int midiTracks = 0;
        for (size_t m = 0; m < midi.size(); ++m)
        {
            if (midi[m].error.isNotEmpty())
                continue;
            const auto& f = found.midi[(int) m];
            const auto placed = midiimport::place (edit, midi[m], nullptr, 0.0, nameOf (f));
            if (placed.size() == 1)
            {
                placed.front()->name = nameOf (f);
                for (auto& c : placed.front()->clips)
                    c.name = nameOf (f);
            }
            for (size_t k = 0; k < placed.size(); ++k)
                order[placed[k]->id] = all.indexOf (f) * 100 + (int) k;
            midiTracks += (int) placed.size();
        }
        std::stable_sort (edit.tracks.begin(), edit.tracks.end(), [&] (auto& a, auto& b) { return order[a->id] < order[b->id]; });

        suggestedName = File::createLegalFileName (folder.getFileName());
        ctx.selection = {};
        if (! edit.tracks.empty())
            ctx.selection.trackId = edit.tracks.front()->id;
        engine.rebuild();
        edit.needsRebuild = false;
        edit.clearUndo();     // the import is where this song starts
        edit.dirty = true;    // and it hasn't been saved
        refreshAll();

        String status = "New project from " + folder.getFileName() + ": ";
        StringArray parts;
        if (audioTracks > 0) parts.add (String (audioTracks) + (audioTracks == 1 ? " audio track" : " audio tracks"));
        if (midiTracks > 0)  parts.add (String (midiTracks) + (midiTracks == 1 ? " MIDI track (add an instrument to hear it)" : " MIDI tracks (add instruments to hear them)"));
        status << parts.joinIntoString (" and ") << ".";
        if (tempo > 0.0)
            status << (edit.hasTempoLane() ? " Tempo changes, " + edit.tempoText() : " Tempo " + String (edit.tempo, 1).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."))
                   << " BPM, from the MIDI.";
        if (unreadable > 0)
            status << " " << unreadable << (unreadable == 1 ? " audio file couldn't be read." : " audio files couldn't be read.");
        if (problem.isNotEmpty())
            status << " (" << problem << ")";
        if (found.other > 0)
            status << " Left out " << found.other << (found.other == 1 ? " other file." : " other files.");
        setStatus (status);
    };

    if (found.audio.isEmpty())
        finish ({});
    else
        arrangement.importFiles (found.audio, -1, 0.0, finish);
}

//==============================================================================
void MainComponent::changeListenerCallback (ChangeBroadcaster* source)
{
    if (notes != nullptr && source == notes.get())
    {
        arrangement.repaint();   // note markers
        return;
    }
    if (edit.needsRebuild)
    {
        edit.needsRebuild = false;
        edit.needsAutomationUpdate = false;   // a rebuild plays the lanes too
        engine.rebuild();
    }
    else if (edit.needsAutomationUpdate)
    {
        edit.needsAutomationUpdate = false;
        engine.updateAutomation();
    }
    refreshAll();
}

void MainComponent::refreshAll()
{
    transport.refresh();
    arrangement.refresh();
    session.refresh();
    loopView.refresh();
    mixer.refresh();
    launchPanel.refresh();
    devices.setTrack (edit.findTrack (ctx.selection.trackId));
    devices.refresh();
    if (pianoRollShown)
    {
        // The track's editor changed (the assistant's set_view, a Drum Sampler added or taken
        // away): open the clip in the other one.
        const int shownTrack = drumsShown ? drumSequencer.getTrackId() : pianoRoll.getTrackId();
        const int shownClip = drumsShown ? drumSequencer.getClipId() : pianoRoll.getClipId();
        if (auto t = edit.findTrack (shownTrack); t != nullptr && t->findAnyClip (shownClip) != nullptr
                                                   && (t->effectiveNoteView() == NoteView::drums) != drumsShown)
            openNoteEditor (shownTrack, shownClip, t->effectiveNoteView());
        if (drumsShown ? drumSequencer.hasClip() : pianoRoll.hasClip())
        {
            if (drumsShown) drumSequencer.refresh();
            else            pianoRoll.refresh();
        }
        else
            showDetail (false);
    }
    updateTitle();
}

void MainComponent::updateTitle()
{
    if (auto* w = findParentComponentOfClass<DocumentWindow>())
        w->setName (edit.getName() + (edit.dirty ? "*" : "") + "  -  Lathe");
}

void MainComponent::setStatus (const String& message)
{
    statusLeft.setText (message, dontSendNotification);
    statusTime = Time::getMillisecondCounter();
}

void MainComponent::timerCallback()
{
    transport.refresh();
    if (mixerShown)        mixer.tick();
    else if (sessionShown) session.tick();
    else if (loopShown)    loopView.tick();
    else                   arrangement.tick();

    // Clips held over Arrange or Session for a moment: that view opens, to drop them on.
    if (const auto over = transport.getDragOverView(); ! over.has_value())
        dragHover = 0;
    else if (++dragHover == 10)
        showView (*over);
    followPickedClip();
    if (keysGoNowhere (*this))
        grabKeyboardFocus();
    if (pianoRollShown)
    {
        if (drumsShown) drumSequencer.tick();
        else            pianoRoll.tick();
    }

    if (++ticks % 30 == 0)
    {
        // The milestones (if they said yes) and Help > Getting Started's steps.
        if (engine.isPlaying())
        {
            milestones::reach (settings, "played");
            gettingstarted::tick (settings, "played");
        }
        if (auto* d = engine.deviceManager.getCurrentAudioDevice(); d != nullptr && d->getActiveInputChannels().countNumberOfSetBits() > 0)
        {
            milestones::reach (settings, "interface");
            gettingstarted::tick (settings, "interface");
        }
        showAssistantBar();   // goes away a little after the assistant's last step
        if (welcomeHint.isNotEmpty() && (engine.isPlaying() || edit.projectFile != welcomeSongFile))
            welcomeHint = {};
        if (statusTime != 0 && Time::getMillisecondCounter() - statusTime > 12000)
        {
            if (welcomeHint.isNotEmpty() && statusLeft.getText() != welcomeHint)
                setStatus (welcomeHint);
            else if (welcomeHint.isEmpty())
            {
                statusLeft.setText ({}, dontSendNotification);
                statusTime = 0;
            }
        }
        updateTitle();
        checkAway();
        if (ticks % 60 == 0 && ! missingNow.empty() && ! engine.isRecording())
            refreshMissing();   // files put back, clips deleted, plug-ins installed

        if (++lastAutosave >= 60)
        {
            lastAutosave = 0;
            writeAutosave();
        }
    }
}

void MainComponent::setMixerShown (bool m)
{
    showView (m ? MainView::mixer : songView());
}

void MainComponent::showView (MainView v)
{
    mixerShown = v == MainView::mixer;
    if (! mixerShown)
    {
        sessionShown = v == MainView::session;
        loopShown = v == MainView::loops;
    }
    engine.printWhenRecording = v == MainView::loops;   // there, Record prints the rings
    transport.setView (v);
    arrangement.setVisible (v == MainView::arrange);
    session.setVisible (v == MainView::session);
    loopView.setVisible (v == MainView::loops);
    mixer.setVisible (mixerShown);
    if (v == MainView::mixer)        mixer.refresh();
    else if (v == MainView::session) session.refresh();
    else if (v == MainView::loops)   loopView.refresh();
    else                             arrangement.refresh();
    if (surfaces != nullptr)
        surfaces->looperShown (loopShown);   // (still, in the mixer: it's where you go to change a level and come back)
    resized();   // the Launch panel comes and goes with the Launch view
    menuItemsChanged();
}

void MainComponent::dragOperationEnded (const DragAndDropTarget::SourceDetails&)
{
    ctx.clipDrag = nullptr;   // dropped nowhere, or let go of with Escape
    session.repaint();
    arrangement.repaint();
}

void MainComponent::showDetail (bool roll, bool takeKeys)
{
    pianoRollShown = roll;
    detailShown = true;
    pianoRoll.setVisible (roll && ! drumsShown);
    drumSequencer.setVisible (roll && drumsShown);
    if (! roll || ! drumsShown)
        drumSequencer.releaseLanes();   // lanes are muted only while you edit
    devices.setVisible (! roll);
    if (roll && detailHeight < 240)
        detailHeight = 280;
    resized();
    if (roll && takeKeys)
    {
        if (drumsShown) drumSequencer.grabKeyboardFocus();
        else            pianoRoll.grabKeyboardFocus();
    }
}

void MainComponent::openNoteEditor (int trackId, int clipId, NoteView view, bool takeKeys)
{
    drumsShown = view == NoteView::drums;
    if (drumsShown)
        drumSequencer.setClip (trackId, clipId);
    else
        pianoRoll.setClip (trackId, clipId);
    showDetail (true, takeKeys);
}

void MainComponent::followPickedClip()
{
    const auto picked = ctx.pickedMidiClip (sessionShown);
    if (picked == lastPicked)
        return;   // (only a new pick: an editor opened some other way stays where it is)
    lastPicked = picked;
    const std::pair<int, int> open { drumsShown ? drumSequencer.getTrackId() : pianoRoll.getTrackId(),
                                     drumsShown ? drumSequencer.getClipId() : pianoRoll.getClipId() };
    if (! pianoRollShown || picked.second < 0 || picked == open)
        return;
    // The keys stay where you clicked, so Delete and Copy still mean the clip.
    openNoteEditor (picked.first, picked.second, edit.findTrack (picked.first)->effectiveNoteView(), false);
}

void MainComponent::showPadInSequencer (devices::DrumSampler& d, int pad)
{
    // The track the Drum Sampler is on, and a clip of its: the one open, else the one picked,
    // else the one at the start marker (or the next after it), else its first.
    std::shared_ptr<Track> track;
    for (auto& t : edit.tracks)
        for (auto& p : t->plugins)
            if (p->instance.get() == &d)
                track = t;
    if (track == nullptr || ! isPositiveAndBelow (pad, devices::sampler::kNumPads))
        return;
    const Clip* clip = nullptr;
    auto midi = [] (const Clip* c) { return c != nullptr && c->kind == ClipKind::midi ? c : nullptr; };
    if (pianoRollShown && (drumsShown ? drumSequencer.getTrackId() : pianoRoll.getTrackId()) == track->id)
        clip = midi (track->findAnyClip (drumsShown ? drumSequencer.getClipId() : pianoRoll.getClipId()));
    if (clip == nullptr && sessionShown && ctx.selection.slot.trackId == track->id)
        clip = midi (edit.slotClip (*track, ctx.selection.slot.row));
    if (clip == nullptr && ctx.selection.clipTrackId == track->id)
        clip = midi (track->findClip (ctx.selection.clipId));
    for (auto& c : track->clips)
        if (clip == nullptr && c.kind == ClipKind::midi && c.end() > edit.insertMarker + 1.0e-9)
            clip = &c;
    for (auto& c : track->clips)
        if (clip == nullptr && c.kind == ClipKind::midi)
            clip = &c;
    if (clip == nullptr)
    {
        setStatus ("\"" + track->name + "\" has no MIDI clips yet: double-click its lane to make one, then its notes open in the Drum Sequencer.");
        return;
    }
    if (! (pianoRollShown && drumsShown && drumSequencer.getTrackId() == track->id && drumSequencer.getClipId() == clip->id))
        openNoteEditor (track->id, clip->id, NoteView::drums);
    drumSequencer.focusPitch (devices::sampler::pads()[(size_t) pad].note);
    if (auto* w = getTopLevelComponent())
        w->toFront (true);
}

//==============================================================================
void MainComponent::paint (Graphics& g)
{
    g.fillAll (theme::window);
    g.setColour (theme::panel);
    g.fillRect (getLocalBounds().removeFromBottom (theme::statusHeight));
}

void MainComponent::showPushBanner()
{
    const bool limited = ctx.isPushLimited();
    if (limited)
    {
        auto name = cloud != nullptr && cloud->getStore() != nullptr ? cloud->getStore()->getCloudName() : String();
        if (name.isEmpty())
            name = edit.projectFile.getFileNameWithoutExtension();
        pushBanner.setText ((name.isNotEmpty() ? "In \"" + name + "\" you push " : String ("In this song you push "))
                                + ctx.pushTrackNames + ". Everything else you change stays on this computer.",
                            dontSendNotification);
    }
    pushBanner.setVisible (limited);
    resized();
    arrangement.refresh();
    mixer.refresh();
    // Every header, lane and strip draws the difference.
    std::function<void (Component&)> repaintAll = [&] (Component& c)
    {
        c.repaint();
        for (auto* child : c.getChildren())
            repaintAll (*child);
    };
    repaintAll (arrangement);
    repaintAll (mixer);
}

MainComponent::SetAsideBar::SetAsideBar()
{
    text.setFont (theme::font (13.0f));
    text.setColour (Label::textColourId, theme::textDark);
    text.setBorderSize ({ 0, 12, 0, 12 });
    addAndMakeVisible (text);
    putBack.setColour (TextButton::buttonColourId, theme::textDark);
    putBack.setColour (TextButton::textColourOffId, theme::accent);
    addAndMakeVisible (putBack);
    addAndMakeVisible (forget);
}

void MainComponent::SetAsideBar::resized()
{
    auto r = getLocalBounds().reduced (6, 3);
    forget.setBounds (r.removeFromRight (110));
    r.removeFromRight (6);
    putBack.setBounds (r.removeFromRight (170));
    text.setBounds (r);
}

void MainComponent::SetAsideBar::paint (Graphics& g)
{
    g.fillAll (theme::accent);
}

void MainComponent::showSetAsideBar()
{
    const bool aside = cloud != nullptr && cloud->hasSetAside();
    if (aside)
    {
        String on;
        if (auto* store = cloud->getStore())
            if (auto rev = store->getRevision (store->getBase()))
                on = rev->label();
        setAsideBar.text.setText ("Your changes are set aside" + (on.isNotEmpty() ? " while you listen to " + on : String())
                                      + ". Put them back on top when you're ready, then push.",
                                  dontSendNotification);
    }
    if (aside != setAsideBar.isVisible())
    {
        setAsideBar.setVisible (aside);
        resized();
    }
}

MainComponent::MissingBar::MissingBar()
{
    text.setFont (theme::font (13.0f));
    text.setColour (Label::textColourId, theme::text);
    text.setBorderSize ({ 0, 12, 0, 12 });
    text.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (text);
    addAndMakeVisible (show);
    close.setTooltip ("File > Missing Files and Plug-ins still shows them");
    addAndMakeVisible (close);
}

void MainComponent::MissingBar::resized()
{
    auto r = getLocalBounds().reduced (6, 3);
    if (close.isVisible())
    {
        close.setBounds (r.removeFromRight (70));
        r.removeFromRight (6);
    }
    show.setBounds (r.removeFromRight (90));
    text.setBounds (r);
}

void MainComponent::MissingBar::paint (Graphics& g)
{
    g.fillAll (theme::panelRaised);
    g.setColour (theme::record);
    g.fillRect (0, 0, 3, getHeight());
}

void MainComponent::refreshMissing (bool opened)
{
    if (forScreenshots)
        return;
    if (opened)
    {
        missingHidden = false;
        missingNow = {};
    }
    auto now = missing::find (edit);

    // Files that are back where they were (a disk plugged in again): play and draw them.
    std::map<String, File> back;
    for (auto& a : missingNow.audio)
        if (a.file.existsAsFile())
            back[a.file.getFullPathName()] = a.file;
    if (! back.empty())
        engine.useFoundFiles (back);

    const bool changed = now != missingNow;
    missingNow = std::move (now);
    if (changed || opened)
    {
        ctx.missingFiles.clear();
        for (auto& a : missingNow.audio)
            ctx.missingFiles.insert (a.file.getFullPathName());
        missingBar.text.setText (missingNow.empty() ? String() : missingNow.summary() + ". Without "
                                     + (missingNow.audio.size() + missingNow.plugins.size() == 1 ? "it" : "them") + ", the song won't sound right.",
                                 dontSendNotification);
        MissingWindow::update (missingNow);
        menuItemsChanged();
        session.repaint();
    }
    if (const bool visible = ! missingNow.empty() && ! missingHidden && awaySong == File(); visible != missingBar.isVisible())
    {
        missingBar.setVisible (visible);
        resized();
    }
}

MainComponent::AssistantBar::AssistantBar()
{
    text.setFont (theme::font (13.0f));
    text.setColour (Label::textColourId, theme::text);
    text.setBorderSize ({ 0, 12, 0, 12 });
    addAndMakeVisible (text);
    addAndMakeVisible (pause);
}

void MainComponent::AssistantBar::resized()
{
    auto r = getLocalBounds().reduced (6, 3);
    pause.setBounds (r.removeFromRight (110));
    text.setBounds (r);
}

void MainComponent::AssistantBar::paint (Graphics& g)
{
    g.fillAll (paused ? theme::accent.interpolatedWith (theme::panel, 0.7f) : theme::panelRaised);
    g.setColour (theme::accent);
    g.fillRect (0, 0, 3, getHeight());   // the assistant's mark, at the left edge
}

void MainComponent::showAssistantBar()
{
    if (aiAssistant == nullptr)
        return;
    const bool paused = aiAssistant->isPaused();
    const bool show = paused || (aiAssistant->isOn() && aiAssistant->isWorking());
    if (show)
    {
        const auto last = aiAssistant->lastAction();
        assistantBar.paused = paused;
        assistantBar.text.setText (paused ? String ("Your assistant is paused: it stops at its next step. Work as you like, "
                                                    "then press Continue and tell it to carry on.")
                                          : "Your assistant is working" + (last.isNotEmpty() ? ": " + last : String())
                                                + ". You can keep working: it's told what you change before it changes anything.",
                                   dontSendNotification);
        assistantBar.pause.setButtonText (paused ? "Continue" : "Pause");
        assistantBar.pause.setTooltip (paused ? "Let the assistant carry on when you tell it to"
                                              : "Stop the assistant at its next step, until you press Continue");
        assistantBar.repaint();
    }
    if (show != assistantBar.isVisible())
    {
        assistantBar.setVisible (show);
        resized();
    }
}

void MainComponent::resized()
{
    auto r = getLocalBounds();
    if (learnOverlay != nullptr)
        learnOverlay->setBounds (r);
    transport.setBounds (r.removeFromTop (theme::transportHeight));
    if (pushBanner.isVisible())
        pushBanner.setBounds (r.removeFromTop (28));
    if (setAsideBar.isVisible())
        setAsideBar.setBounds (r.removeFromTop (34));
    if (awayBar.isVisible())
        awayBar.setBounds (r.removeFromTop (34));
    if (missingBar.isVisible())
        missingBar.setBounds (r.removeFromTop (34));
    if (assistantBar.isVisible())
        assistantBar.setBounds (r.removeFromTop (34));

    auto status = r.removeFromBottom (theme::statusHeight).reduced (10, 0);
    if (cloud != nullptr)
        cloud->getStatusComponent().setBounds (status.removeFromRight (cloud->isShowingProgress() ? jmin (460, status.getWidth() / 2) : 300));
    if (updateNotice != nullptr && updateNotice->isVisible())
        updateNotice->setBounds (status.removeFromRight (230));
    statusRight.setBounds (status.removeFromRight (360));
    statusLeft.setBounds (status);

    if (detailShown)
    {
        auto detail = r.removeFromBottom (jmin (detailHeight, jmax (90, r.getHeight() - 200)));
        const bool launching = sessionShown && ! mixerShown;
        launchPanel.setVisible (launching);
        if (launching)
            launchPanel.setBounds (detail.removeFromLeft (LaunchPanel::width));
        devices.setBounds (detail);
        pianoRoll.setBounds (detail);
        drumSequencer.setBounds (detail);
        divider->setBounds (r.removeFromBottom (5));
    }
    else
    {
        launchPanel.setVisible (false);
        devices.setBounds ({});
        pianoRoll.setBounds ({});
        drumSequencer.setBounds ({});
        divider->setBounds (r.removeFromBottom (5));
    }

    arrangement.setBounds (r);
    session.setBounds (r);
    loopView.setBounds (r);
    mixer.setBounds (r);
    songArea = r;
    placeGettingStarted();
    spotlight.setBounds (getLocalBounds());
}

//==============================================================================
void MainComponent::placeGettingStarted()
{
    const bool want = gettingStarted.wanted() && ! forScreenshots;
    gettingStarted.setVisible (want);
    if (! want)
        return;
    const auto size = gettingStarted.preferredSize();
    // The bottom right of the song, clear of the scroll bar.
    gettingStarted.setBounds (songArea.getRight() - size.x - 22, songArea.getBottom() - size.y - 22, size.x, size.y);
    gettingStarted.toFront (false);
    spotlight.toFront (false);
}

void MainComponent::pointAt (Component& c)
{
    if (c.isShowing())
        spotlight.point (getLocalArea (&c, c.getLocalBounds()));
}

void MainComponent::showMeStep (const String& id)
{
    const auto* step = gettingstarted::find (id);
    if (step == nullptr)
        return;
    setStatus (step->detail);
    if (id == "played")
    {
        if (mixerShown) setMixerShown (false);
        pointAt (transport.getPlayButton());
    }
    else if (id == "interface")
    {
        pointAt (transport.getSettingsButton());
    }
    else if (id == "recorded")
    {
        pointAt (transport.getRecordButton());
    }
    else if (id == "exported")
    {
        showExportDialog (ctx);
    }
    else if (id == "shared" && cloud != nullptr)
    {
        // Signed in, it's Cloud > Share; otherwise sign in first and then share.
        if (cloud->isSignedIn())
            cloud->shareProject();
        else
            cloud->showSignIn ([this] { if (cloud != nullptr) cloud->shareProject(); });
    }
}

//==============================================================================
StringArray MainComponent::getMenuBarNames()
{
    return { "File", "Edit", "Track", "View", "Options", "Cloud", "Help" };
}

PopupMenu MainComponent::getMenuForIndex (int index, const String&)
{
    PopupMenu m;
   #if JUCE_MAC
    const String cmd = "Cmd+";
   #else
    const String cmd = "Ctrl+";
   #endif

    auto item = [&] (int id, const String& text, const String& shortcut = {}, bool enabled = true, bool ticked = false)
    {
        PopupMenu::Item i (text);
        i.itemID = id;
        i.isEnabled = enabled;
        i.isTicked = ticked;
        i.shortcutKeyDescription = shortcut;
        m.addItem (i);
    };

    if (index == 0)
    {
        item (menu::newProject, "New Project", cmd + "N");

        PopupMenu templates, deleteTemplates;
        int i = 0;
        templateMenuFiles = templateFiles();
        for (auto& f : templateMenuFiles)
        {
            templates.addItem (menu::templateBase + i, f.getFileNameWithoutExtension());
            deleteTemplates.addItem (menu::deleteTemplateBase + i, f.getFileNameWithoutExtension());
            ++i;
        }
        if (i > 0)
            templates.addSeparator();
        templates.addSubMenu ("Delete Template", deleteTemplates, i > 0);
        templates.addItem (menu::restoreTemplates, "Restore Built-in Templates", settings.getValue ("hiddenTemplates").isNotEmpty());
        templates.addSeparator();
        templates.addItem (menu::openWelcome, "Welcome to Lathe (the demo song)");
        m.addSubMenu ("New from Template", templates);

        item (menu::open, "Open...", cmd + "O");
        PopupMenu recent;
        recentMenuFiles.clear();
        for (int r = 0; r < recentFiles.getNumFiles(); ++r)
        {
            const auto f = recentFiles.getFile (r);
            if (! f.existsAsFile())
                continue;
            recent.addItem (menu::recentBase + recentMenuFiles.size(), f.getFullPathName());
            recentMenuFiles.add (f);
        }
        m.addSubMenu ("Open Recent", recent, recent.getNumItems() > 0);
        m.addSeparator();
        item (menu::save, "Save", cmd + "S");
        item (menu::saveAs, "Save As...", cmd + "Shift+S");
        item (menu::saveTemplate, "Save as Template...");
        m.addSeparator();
        item (menu::importAudio, "Import Audio...", cmd + "I");
        item (menu::importMidi, "Import MIDI File...");
        item (menu::importFolder, "Import Folder as New Project...");
        item (menu::exportAudio, "Export Audio...", cmd + "Shift+E");
        item (menu::exportMidi, "Export MIDI File...");
        m.addSeparator();
        item (menu::missingFiles, "Missing Files and Plug-ins...", {}, ! missingNow.empty());
        item (menu::showFolder, "Show Project Folder", {}, edit.workDir.isDirectory());
       #if ! JUCE_MAC
        m.addSeparator();
        item (menu::quit, "Quit", cmd + "Q");
       #endif
    }
    else if (index == 1)
    {
        item (menu::undo, "Undo", cmd + "Z", edit.canUndo() && ! engine.isRecording());
        item (menu::redo, "Redo", cmd + "Shift+Z", edit.canRedo() && ! engine.isRecording());
        item (menu::undoHistory, "Undo History...", cmd + "Alt+Z");
        m.addSeparator();
        item (menu::rename, "Rename...", cmd + "R");
        m.addSeparator();
        if (pianoRollShown && pianoRoll.editsNotes())
        {
            // The piano roll has the keys: the same commands act on its notes.
            const bool range = pianoRoll.hasRange();
            const bool anyNotes = pianoRoll.numSelectedNotes() > 0 || range;
            item (menu::cutClips, range ? "Cut Range" : "Cut Notes", cmd + "X", anyNotes);
            item (menu::copyClips, range ? "Copy Range" : "Copy Notes", cmd + "C", anyNotes);
            item (menu::pasteClips, ctx.noteRangeClipboard.empty() ? "Paste Notes" : "Paste Range", cmd + "V", pianoRoll.canPasteNotes());
            item (menu::duplicate, range ? "Duplicate Range" : "Duplicate Notes", cmd + "D", anyNotes);
            m.addSeparator();
            item (menu::joinClips, "Glue Notes", cmd + "J", pianoRoll.numSelectedNotes() > 1);
            item (menu::split, range ? "Split Notes at Range Edges" : "Split Notes at Grid", cmd + "E", anyNotes);
            item (menu::deleteClip, range ? "Delete Range" : "Delete Notes", "Delete", anyNotes);
            m.addSeparator();
            item (menu::selectAllClips, "Select All Notes", cmd + "A", true);
            return m;
        }
        if (loopShown)
            return m;   // the rings have their own buttons and menus, and clips you can't see aren't touched
        if (sessionShown)
        {
            // The Launch view: the same commands act on its slots.
            const int n = session.numSelectedClips();
            const String c = n > 1 ? "Launch Clips" : "Launch Clip";
            item (menu::cutClips, "Cut " + c, cmd + "X", n > 0);
            item (menu::copyClips, "Copy " + c, cmd + "C", n > 0);
            item (menu::pasteClips, "Paste into Slot", cmd + "V", session.canPaste());
            item (menu::duplicate, "Duplicate " + c, cmd + "D", n > 0);
            m.addSeparator();
            item (menu::deleteClip, "Delete " + c, "Delete", n > 0);
            m.addSeparator();
            item (menu::selectAllClips, "Select All Launch Clips", cmd + "A", true);
            return m;
        }
        if (arrangement.hasRange())
        {
            // A range of bars: the commands act on it (docs/arranging.md, "Selecting a range").
            item (menu::cutClips, "Cut Range", cmd + "X", true);
            item (menu::copyClips, "Copy Range", cmd + "C", true);
            item (menu::pasteClips, ctx.rangeClipboard.empty() ? "Paste at Range Start" : "Paste Range at Range Start", cmd + "V", arrangement.canPaste());
            m.addSeparator();
            item (menu::duplicate, "Duplicate Range", cmd + "D", true);
            item (menu::split, "Split Clips at Range Edges", cmd + "E", true);
            item (menu::deleteClip, "Delete Range", "Delete", true);
            item (menu::bounceRange, "Bounce Range to Sampler...", {}, true);
            m.addSeparator();
            item (menu::deselectRange, "Deselect Range", "Esc", true);
            item (menu::selectAllClips, "Select All Clips", cmd + "A", true);
            return m;
        }
        const int numClips = arrangement.numSelectedClips();
        const bool hasClip = numClips > 0;
        const String clips = numClips > 1 ? "Clips" : "Clip";
        item (menu::cutClips, "Cut " + clips, cmd + "X", hasClip);
        item (menu::copyClips, "Copy " + clips, cmd + "C", hasClip);
        item (menu::pasteClips, "Paste at Start Marker", cmd + "V", arrangement.canPaste());
        item (menu::duplicate, "Duplicate " + clips, cmd + "D", hasClip);
        m.addSeparator();
        item (menu::joinClips, "Join Clips", cmd + "J", numClips > 1);
        item (menu::split, "Split " + clips + " at Start Marker", cmd + "E", hasClip);
        item (menu::deleteClip, "Delete " + clips, "Delete", hasClip);
        m.addSeparator();
        item (menu::selectAllClips, "Select All Clips", cmd + "A", true);
    }
    else if (index == 2)
    {
        item (menu::addAudio, "Add Audio Track", cmd + "T");
        item (menu::addMidi, "Add MIDI Track", cmd + "Shift+T");
        item (menu::addReturn, "Add Return Track", cmd + "Alt+T");
        m.addSeparator();
        auto t = edit.findTrack (ctx.selection.trackId);
        m.addSeparator();
        item (menu::groupTracks, ctx.selection.trackIds.size() > 1 ? "Group Selected Tracks" : "Group Track",
              cmd + "G", t != nullptr && t->holdsClips());
        item (menu::ungroupTracks, "Ungroup", cmd + "Shift+G", t != nullptr && t->groupId >= 0);
        m.addSeparator();
        item (menu::deleteTrack, "Delete Selected Track", {}, t != nullptr && ! t->isMaster());
        m.addSeparator();
        item (menu::addNote, "Add Comment at Start Marker...", cmd + "Alt+N", t != nullptr && t->holdsClips());
        item (menu::addSongNote, "Add Song Comment...", {});
    }
    else if (index == 3)
    {
        item (menu::showArrangement, "Arrangement", sessionShown || loopShown || mixerShown ? "Tab" : "", true, ! mixerShown && ! sessionShown && ! loopShown);
        item (menu::showSession, "Launch", sessionShown || loopShown || mixerShown ? "" : "Tab", true, ! mixerShown && sessionShown);
        item (menu::showLoops, "Looper", {}, true, ! mixerShown && loopShown);
        item (menu::showMixer, "Mixer", "Shift+Tab", true, mixerShown);
        m.addSeparator();
        item (menu::toggleDetail, "Show Bottom Panel", {}, true, detailShown);
        item (menu::followPlayhead, "Follow Playhead", "F", true, ctx.followPlayhead);
        item (menu::tempoLane, "Tempo Lane", {}, true, arrangement.isTempoLaneShown());
        item (menu::keyLane, "Key Lane", {}, true, arrangement.isKeyLaneShown());
        m.addSeparator();
        item (menu::playAlong, "Play Along...", {});
        item (menu::compareMixes, "Compare...", cmd + "K");
        item (menu::showNotes, "Comments...", cmd + "Shift+N");
        PopupMenu showOn;
        const auto show = notes->getShow();
        showOn.addItem (menu::notesAll, "Every Comment", true, show == NotesController::Show::all);
        showOn.addItem (menu::notesUnresolved, "Unresolved Comments Only", true, show == NotesController::Show::unresolved);
        showOn.addItem (menu::notesNone, "No Comments", true, show == NotesController::Show::none);
        m.addSubMenu ("Comments on Tracks", showOn);
        m.addSeparator();
        item (menu::zoomIn, "Zoom In", "+");
        item (menu::zoomOut, "Zoom Out", "-");
    }
    else if (index == 4)
    {
        item (menu::browser, "Plug-in Browser...", cmd + "B");
        item (menu::settings, "Audio / MIDI Settings...", cmd + ",");
        item (menu::scan, host.isScanning() ? "Scanning Plug-ins..." : "Scan for New Plug-ins", {}, ! host.isScanning());
        item (menu::metronome, "Metronome", "C", true, engine.metronomeOn.load());
        m.addSeparator();
        item (menu::assistant, "AI Assistant...", {}, true, aiAssistant != nullptr && aiAssistant->isOn());
        m.addSeparator();
        item (menu::checkUpdates, "Check for Updates...", {});
        item (menu::autoUpdates, "Check for Updates Automatically", {}, true,
              updateNotice != nullptr && updateNotice->checksAutomatically());
    }
    else if (index == 5 && cloud != nullptr)
    {
        cloud->addMenuItems (m);
    }
    else if (index == 6)
    {
        item (menu::gettingStartedItem, "Getting Started", {}, true, gettingStarted.wanted());
        item (menu::guide, "Lathe Guide", {});
        m.addSeparator();
        item (menu::contactLathe, "Contact Lathe...", {});
        item (menu::reportProblem, "Report a Problem...", {});
    }
    return m;
}

void MainComponent::menuItemSelected (int id, int)
{
    if (cloud != nullptr && id >= CloudController::menuBase && id < CloudController::menuEnd)
    {
        cloud->handleMenuItem (id);
        return;
    }
    // While the piano roll has the keys, the Edit menu's commands act on its notes.
    const bool onNotes = pianoRollShown && pianoRoll.editsNotes();
    if (loopShown && ! onNotes)   // in the Looper, the arrangement's clips can't be seen: they aren't touched
        for (int clipsOnly : { menu::deleteClip, menu::duplicate, menu::split, menu::cutClips, menu::copyClips, menu::pasteClips,
                               menu::joinClips, menu::selectAllClips, menu::bounceRange })
            if (id == clipsOnly)
                return;

    if (id >= menu::recentBase)
    {
        const int index = id - menu::recentBase;
        if (! isPositiveAndBelow (index, recentMenuFiles.size()))
            return;
        const auto f = recentMenuFiles[index];
        confirmDiscard ([this, f] { openProject (f); });
        return;
    }

    if (id == menu::restoreTemplates)
    {
        settings.removeValue ("hiddenTemplates");
        ensureBuiltInTemplates();
        menuItemsChanged();
        setStatus ("Restored the built-in templates.");
        return;
    }

    if (id >= menu::deleteTemplateBase)
    {
        const int index = id - menu::deleteTemplateBase;
        if (isPositiveAndBelow (index, templateMenuFiles.size()))
            deleteTemplate (templateMenuFiles[index]);
        return;
    }

    if (id >= menu::templateBase)
    {
        const int index = id - menu::templateBase;
        if (isPositiveAndBelow (index, templateMenuFiles.size()))
        {
            const auto f = templateMenuFiles[index];
            confirmDiscard ([this, f] { newProject (f); });
        }
        return;
    }

    switch (id)
    {
        case menu::newProject:
            confirmDiscard ([this]
            {
                newProject (getTemplatesDir().getChildFile (settings.getValue ("defaultTemplate", "Basic") + kProjectExtension));
            });
            break;
        case menu::openWelcome:
            confirmDiscard ([this] { openWelcomeSong(); });
            break;
        case menu::open:
            confirmDiscard ([this]
            {
                chooser = std::make_unique<FileChooser> ("Open project", getProjectsDir(), "*.lathe");
                chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                      [this] (const FileChooser& fc)
                {
                    if (fc.getResult().existsAsFile())
                        openProject (fc.getResult());
                });
            });
            break;
        case menu::save:          save(); break;
        case menu::saveAs:        saveAs(); break;
        case menu::saveTemplate:  saveAsTemplate(); break;
        case menu::importAudio:   importAudio(); break;
        case menu::importMidi:    importMidi(); break;
        case menu::importFolder:  importFolder(); break;
        case menu::exportAudio:   showExportDialog (ctx); break;
        case menu::missingFiles:  ctx.showMissing(); break;
        case menu::exportMidi:    arrangement.exportMidi (false); break;
        case menu::showFolder:    edit.workDir.revealToUser(); break;
        case menu::quit:          JUCEApplication::getInstance()->systemRequestedQuit(); break;

        case menu::undo:
            if (engine.isRecording()) setStatus ("Stop recording first, then undo.");
            else if (! edit.undo())   setStatus ("Nothing to undo.");
            else                      setStatus ("Undid: " + edit.getUndoneSteps().front().label);
            break;
        case menu::redo:
            if (engine.isRecording())  setStatus ("Stop recording first, then redo.");
            else if (edit.redo())      setStatus ("Redid: " + edit.getDoneSteps().back().label);
            break;
        case menu::compareMixes:
            if (compare != nullptr)
                CompareWindow::show (*compare, [this] (const String& st) { setStatus (st); });
            break;
        case menu::undoHistory:
            UndoHistoryWindow::show (edit,
                                     [this]
                                     {
                                         if (! engine.isRecording())
                                             return true;
                                         setStatus ("Stop recording first, then undo.");
                                         return false;
                                     },
                                     [this] (const String& st) { setStatus (st); });
            break;
        case menu::bounceRange:
            if (! sessionShown && ! onNotes && arrangement.hasRange())
                arrangement.showRangeMenu (arrangement.screenAreaFor (*ctx.range.trackIds.begin(), ctx.range.from));
            break;
        case menu::deselectRange: arrangement.clearRange(); break;
        case menu::deleteClip:    if (onNotes) pianoRoll.deleteNotes();    else if (sessionShown) session.deleteSelected(); else arrangement.deleteSelectedClip(); break;
        case menu::duplicate:     if (onNotes) pianoRoll.duplicateNotes(); else if (sessionShown) session.duplicateSelected(); else arrangement.duplicateSelectedClip(); break;
        case menu::split:         if (onNotes) pianoRoll.splitNotes(); else if (sessionShown) break; else arrangement.splitSelectedClip(); break;
        case menu::cutClips:      if (onNotes) pianoRoll.cutNotes();       else if (sessionShown) session.cutSelected(); else arrangement.cutSelectedClips(); break;
        case menu::copyClips:     if (onNotes) pianoRoll.copyNotes();      else if (sessionShown) session.copySelected(); else arrangement.copySelectedClips(); break;
        case menu::pasteClips:    if (onNotes) pianoRoll.pasteNotes();     else if (sessionShown) session.paste(); else arrangement.pasteClips(); break;
        case menu::joinClips:     if (onNotes) pianoRoll.glueNotes(); else if (sessionShown) break; else arrangement.joinSelectedClips(); break;
        case menu::selectAllClips: if (onNotes) pianoRoll.selectAllNotes(); else if (sessionShown) session.selectAll(); else arrangement.selectAllClips(); break;

        case menu::rename:        renameSelected(); break;

        case menu::addAudio:      ctx.selectTrack (edit.addTrack (TrackKind::audio)->id); break;
        case menu::addMidi:       ctx.selectTrack (edit.addTrack (TrackKind::midi)->id); break;
        case menu::addReturn:     ctx.selectTrack (edit.addTrack (TrackKind::bus)->id); break;
        case menu::groupTracks:   groupSelectedTracks (ctx, ctx.selection.trackId); break;
        case menu::ungroupTracks:
            if (auto t = edit.findTrack (ctx.selection.trackId); t != nullptr && t->groupId >= 0)
                edit.ungroup (t->groupId);
            break;
        case menu::deleteTrack:
            deleteTrack (ctx, edit.findTrack (ctx.selection.trackId));
            break;

        case menu::showArrangement: showView (MainView::arrange); break;
        case menu::showSession:   showView (MainView::session); break;
        case menu::showLoops:     showView (MainView::loops); break;
        case menu::showMixer:     showView (MainView::mixer); break;
        case menu::toggleDetail:  detailShown = ! detailShown; resized(); menuItemsChanged(); break;
        case menu::followPlayhead: ctx.setFollowPlayhead (! ctx.followPlayhead); menuItemsChanged(); break;
        case menu::tempoLane:     arrangement.setTempoLaneShown (! arrangement.isTempoLaneShown()); menuItemsChanged(); break;
        case menu::keyLane:       arrangement.setKeyLaneShown (! arrangement.isKeyLaneShown()); menuItemsChanged(); break;
        case menu::playAlong:     PlayAlongWindow::show (ctx); break;
        case menu::showNotes:     notes->showWindow(); break;
        case menu::notesAll:        notes->setShow (NotesController::Show::all); menuItemsChanged(); break;
        case menu::notesUnresolved: notes->setShow (NotesController::Show::unresolved); menuItemsChanged(); break;
        case menu::notesNone:       notes->setShow (NotesController::Show::none); menuItemsChanged(); break;
        case menu::addNote:
            if (auto t = edit.findTrack (ctx.selection.trackId); t != nullptr && t->holdsClips())
            {
                showView (MainView::arrange);
                arrangement.reveal (t->id, edit.insertMarker);
                notes->showCompose (t->id, edit.insertMarker, arrangement.screenAreaFor (t->id, edit.insertMarker));
            }
            break;
        case menu::addSongNote:
            notes->showCompose (-1, 0.0, transport.getScreenBounds().withSizeKeepingCentre (10, 10));
            break;
        case menu::zoomIn:        arrangement.zoom (1.25, 0.0f); break;
        case menu::zoomOut:       arrangement.zoom (0.8, 0.0f); break;

        case menu::settings:      showSettingsDialog (ctx); break;
        case menu::assistant:     showAssistantDialog (ctx, aiAssistant); break;
        case menu::scan:          host.startScan (false); break;
        case menu::browser:       openPluginBrowser(); break;
        case menu::checkUpdates:  openPatcher(); break;
        case menu::guide:         URL (contact::kGuideUrl).launchInDefaultBrowser(); break;
        case menu::gettingStartedItem:
            if (gettingStarted.wanted()) gettingstarted::hide (settings);
            else                         gettingstarted::show (settings);
            break;
        case menu::contactLathe:  contact::writeEmail(); break;
        case menu::reportProblem: contact::reportProblem(); break;
        case menu::autoUpdates:
            if (updateNotice != nullptr)
                updateNotice->setChecksAutomatically (! updateNotice->checksAutomatically());
            break;
        case menu::metronome:     engine.metronomeOn = ! engine.metronomeOn.load(); break;
        default: break;
    }
}

bool MainComponent::fileShortcutFromAnotherWindow (const KeyPress& k)
{
    // Lathe's main window in front: keyPressed handles it, with everything else.
    if (auto* peer = getPeer(); peer == nullptr || peer->isFocused())
        return false;
    const auto mods = k.getModifiers();
    if (! mods.isCommandDown() || mods.isAltDown())
        return false;
    const auto ch = CharacterFunctions::toLowerCase (k.getTextCharacter());
    const bool shift = mods.isShiftDown();
    int item = 0;
    if (ch == 's')                item = shift ? menu::saveAs : menu::save;
    else if (ch == 'o' && ! shift) item = menu::open;
    else if (ch == 'n' && ! shift) item = menu::newProject;
    else if (ch == 'e' && shift)   item = menu::exportAudio;
    else if ((ch == 'z' || (ch == 'y' && ! shift)) && latheDeviceWindowInFront())
    {
        // Lathe's own devices have no undo of their own: it's the song's. A name or value being
        // typed keeps the key. Later, not now: undo can take away the device whose window this is.
        if (dynamic_cast<TextInputTarget*> (Component::getCurrentlyFocusedComponent()) != nullptr)
            return false;
        const int undoItem = ch == 'y' || shift ? menu::redo : menu::undo;
        MessageManager::callAsync ([safe = SafePointer<MainComponent> (this), undoItem]
        {
            if (safe != nullptr)
                safe->menuItemSelected (undoItem, 0);
        });
        return true;
    }
    if (item == 0)
        return false;   // Cmd+C and the rest stay with the window, and Cmd+Z with other makers' plug-ins
    menuItemSelected (item, 0);
    return true;
}

void MainComponent::renameSelected()
{
    using Picked = AppContext::Selection::Picked;
    const auto& s = ctx.selection;
    const auto picked = mixerShown || loopShown ? Picked::track : s.picked;   // the mixer and the looper show only tracks

    if (picked == Picked::scene && sessionShown)
    {
        session.renameSelectedScene();
        return;
    }
    if (picked == Picked::group && ! sessionShown)
        if (auto group = edit.findGroup (s.groupId))
        {
            renameGroup (ctx, group);
            return;
        }
    if (picked == Picked::clip)
    {
        const int n = sessionShown ? session.numSelectedClips() : arrangement.numSelectedClips();
        if (n > 1)
        {
            setStatus ("Several clips are selected. Click just one to rename it.");
            return;
        }
        if (n == 1 && ! sessionShown)
        {
            renameClip (ctx, s.clipTrackId, s.clipId);
            return;
        }
        if (n == 1)
        {
            for (auto& slot : s.slots)
                if (auto t = edit.findTrack (slot.trackId))
                    if (auto* c = edit.slotClip (*t, slot.row))
                    {
                        renameClip (ctx, t->id, c->id);
                        return;
                    }
        }
        if (sessionShown && ! s.slots.empty())
        {
            setStatus ("That slot is empty. Click a clip or a track's name, then rename it.");
            return;
        }
    }
    auto t = edit.findTrack (s.trackId);
    if (t != nullptr && ! t->isMaster())
        renameTrack (ctx, t);
    else
        setStatus ("Click a clip or a track's name first, then rename it.");
}

bool MainComponent::keyStateChanged (bool isKeyDown)
{
    if (! isKeyDown)
        loopView.numberKeysChanged();   // holding a ring's key is different from tapping it
    return false;
}

bool MainComponent::keyPressed (const KeyPress& k)
{
    const auto mods = k.getModifiers();
    const bool cmd = mods.isCommandDown();
    const bool shift = mods.isShiftDown();
    const int code = k.getKeyCode();
    const auto ch = CharacterFunctions::toLowerCase (k.getTextCharacter());

    // Letter key codes arrive upper- or lower-case depending on the platform, and
    // with Ctrl held the text character can be a control code, so check both.
    auto is = [&] (juce_wchar c)
    {
        return ch == c || (code > 0 && code < 256 && CharacterFunctions::toLowerCase ((juce_wchar) code) == c);
    };

    if (code == KeyPress::spaceKey && ! cmd && ! shift && ! mods.isAltDown())
        return globalkeys::handleSpace();   // where there's no app-wide hook (Linux); see GlobalKeys.h
    if (code == KeyPress::homeKey)             { edit.insertMarker = 0.0; engine.seekTo (0.0); edit.sendChangeMessage(); return true; }
    if (code == KeyPress::tabKey && ! cmd)
    {
        // Tab: the arrangement or the session. Shift+Tab: the mixer, and back.
        if (shift)           setMixerShown (! mixerShown);
        else if (mixerShown) setMixerShown (false);
        else                 showView (sessionShown || loopShown ? MainView::arrange : MainView::session);
        return true;
    }

    if (cmd)
    {
        if (is ('z')) { menuItemSelected (k.getModifiers().isAltDown() ? menu::undoHistory : shift ? menu::redo : menu::undo, 0); return true; }
        if (is ('y')) { menuItemSelected (menu::redo, 0); return true; }
        if (is ('s')) { menuItemSelected (shift ? menu::saveAs : menu::save, 0); return true; }
        if (is ('o')) { menuItemSelected (menu::open, 0); return true; }
        if (is ('n'))
        {
            menuItemSelected (shift ? menu::showNotes : k.getModifiers().isAltDown() ? menu::addNote : menu::newProject, 0);
            return true;
        }
        if (is ('i')) { menuItemSelected (menu::importAudio, 0); return true; }
        if (is ('e')) { menuItemSelected (shift ? menu::exportAudio : menu::split, 0); return true; }
        if (is ('d')) { menuItemSelected (menu::duplicate, 0); return true; }
        if (is ('r') && ! shift && ! mods.isAltDown()) { menuItemSelected (menu::rename, 0); return true; }
        if (is ('c')) { menuItemSelected (menu::copyClips, 0); return true; }
        if (is ('x')) { menuItemSelected (menu::cutClips, 0); return true; }
        if (is ('v')) { menuItemSelected (menu::pasteClips, 0); return true; }
        if (is ('j')) { menuItemSelected (menu::joinClips, 0); return true; }
        if (is ('a')) { menuItemSelected (menu::selectAllClips, 0); return true; }
        if (is ('t')) { menuItemSelected (mods.isAltDown() ? menu::addReturn : shift ? menu::addMidi : menu::addAudio, 0); return true; }
        if (ch == ',') { menuItemSelected (menu::settings, 0); return true; }
        if (is ('b')) { openPluginBrowser(); return true; }
        if (is ('k')) { menuItemSelected (menu::compareMixes, 0); return true; }
        if (is ('g')) { menuItemSelected (shift ? menu::ungroupTracks : menu::groupTracks, 0); return true; }
        if (is ('q')) { JUCEApplication::getInstance()->systemRequestedQuit(); return true; }
        return false;
    }

    if (loopShown && ! mixerShown && loopView.numberKeyPressed (k))
        return true;

    if (code == KeyPress::deleteKey || code == KeyPress::backspaceKey)
        return loopShown ? false : sessionShown ? session.deleteSelected() : arrangement.deleteSelectedClip();
    if (code == KeyPress::escapeKey && ! sessionShown && ! loopShown && ! mixerShown && arrangement.hasRange())
    {
        arrangement.clearRange();
        return true;
    }

    if (is ('r')) { transport.record(); return true; }
    if (is ('c')) { engine.metronomeOn = ! engine.metronomeOn.load(); settings.setValue ("metronome", engine.metronomeOn.load()); return true; }
    if (is ('l')) { edit.loopEnabled = ! edit.loopEnabled; edit.changed(); return true; }
    if (is ('f')) { menuItemSelected (menu::followPlayhead, 0); return true; }
    if (ch == '+' || ch == '=') { arrangement.zoom (1.25, 0.0f); return true; }
    if (ch == '-') { arrangement.zoom (0.8, 0.0f); return true; }

    return false;
}
} // namespace lathe

namespace lathe
{
void MainComponent::openPatcher()
{
    // Lathe Patcher ships with Lathe: inside the app bundle on the Mac, beside the executable elsewhere.
    const auto exe = File::getSpecialLocation (File::currentExecutableFile);
   #if JUCE_MAC
    const auto patcher = exe.getParentDirectory().getSiblingFile ("Helpers").getChildFile ("LathePatcher.app");
   #elif JUCE_WINDOWS
    const auto patcher = exe.getSiblingFile ("LathePatcher.exe");
   #else
    const auto patcher = exe.getSiblingFile ("LathePatcher");
   #endif

    if (patcher.exists() && patcher.startAsProcess ("--from-lathe"))
        return;

    AlertWindow::showAsync (MessageBoxOptions()
                                .withIconType (MessageBoxIconType::NoIcon)
                                .withTitle ("Check for Updates")
                                .withMessage ("Lathe Patcher isn't installed with this copy of Lathe. "
                                              "Download the latest release from github.com/taddeimania/lathe/releases.")
                                .withButton ("Open Releases Page")
                                .withButton ("Cancel"),
                            [] (int result)
                            {
                                if (result == 1)
                                    URL ("https://github.com/taddeimania/lathe/releases").launchInDefaultBrowser();
                            });
}
} // namespace lathe

namespace lathe
{
void MainComponent::confirmQuit (std::function<void()> proceed)
{
    if (cloud == nullptr || ! cloud->isBusy())
    {
        confirmDiscard (std::move (proceed));
        return;
    }

    AlertWindow::showAsync (MessageBoxOptions()
                                .withIconType (MessageBoxIconType::NoIcon)
                                .withTitle ("Still working on the cloud")
                                .withMessage ("Lathe is still busy: " + cloud->getActivity() + ".\n\n"
                                              "If you quit now it stops. Nothing is lost: files already uploaded stay "
                                              "uploaded, and Cloud > Push finishes the job later.")
                                .withButton ("Stop and Quit")
                                .withButton ("Keep Working"),
                            [this, proceed] (int button)
    {
        // JUCE numbers buttons 1, 2, ... and the last one 0 (so Escape picks it).
        if (button != 1)
            return;
        if (cloud != nullptr)
            cloud->cancel();
        confirmDiscard (proceed);
    });
}

//==============================================================================
// Screenshots for the website: Lathe --screenshots <folder>
//==============================================================================
namespace
{
bool saveShot (Component& c, const File& f, Rectangle<int> area = {})
{
    // 2x, so they're sharp on high-density screens.
    const auto image = c.createComponentSnapshot (area.isEmpty() ? c.getLocalBounds() : area, true, 2.0f);
    f.deleteFile();
    FileOutputStream out (f);
    if (! out.openedOk())
        return false;
    JPEGImageFormat jpeg;
    jpeg.setQuality (0.9f);
    return jpeg.writeImageToStream (image, out);
}

/** The site must never show this computer's folders (they name the user). Labels inside `c` that
    show a path get the run's scratch folder shown as ~/Music/Lathe, and the home folder as ~. */
void hideHomeFolder (Component& c)
{
    if (auto* label = dynamic_cast<Label*> (&c))
    {
        auto text = label->getText();
        const int scratch = text.indexOf ("lathe-screenshots-");
        if (scratch >= 0)
        {
            const int slash = text.indexOfChar (scratch, File::getSeparatorChar());
            text = "~/Music/Lathe" + (slash >= 0 ? text.substring (slash) : String());
        }
        text = text.replace (File::getSpecialLocation (File::userHomeDirectory).getFullPathName(), "~");
        label->setText (text, dontSendNotification);
    }
    for (auto* child : c.getChildren())
        hideHomeFolder (*child);
}

/** The AI assistant demo on getlathe.app/ai.html: what an agent does, step by step, through
    the same tool calls it makes over MCP. After each step Lathe draws ai-<n>.jpg; ai-session.json
    lists every call with the status line Lathe showed for it. The chat on the page goes with it. */
struct AiStep
{
    const char* frame;
    const char* view;      // "arrange" or "mixer"
    const char* select;    // the track whose devices show at the bottom ("" for none)
    const char* human;     // what the person does first, no tool: "guitar" (records a take), "learn" (Mastering's Learn), or ""
    const char* panel;     // a device on the selected track whose own panel is drawn too, as ai-<n>-panel.jpg ("" for none)
    const char* calls;     // JSON: [ { "tool": ..., "args": { ... } } ]
};

const AiStep aiSteps[] = {
    // "New song at 100 BPM: drums, bass, electric piano, something sparkly on top, and a track for my guitar."
    { "ai-1.jpg", "arrange", "Sparkle", "", "", R"([
        { "tool": "new_project", "args": {} },
        { "tool": "edit_session", "args": { "changes": [
            { "action": "set_tempo", "bpm": 100 },
            { "action": "rename_track", "track": "Audio 1", "name": "Guitar" },
            { "action": "set_track", "track": "Guitar", "arm": true },
            { "action": "rename_track", "track": "MIDI 1", "name": "Drums" },
            { "action": "add_plugin", "track": "Drums", "plugin": "Drums" },
            { "action": "add_track", "kind": "midi", "name": "Bass", "plugins": [ "Bass Synth" ] },
            { "action": "add_track", "kind": "midi", "name": "Keys", "plugins": [ "Multi Synth" ] },
            { "action": "add_track", "kind": "midi", "name": "Sparkle", "plugins": [ "Random Notes", "Resonator", "Grains" ] },
            { "action": "add_track", "kind": "return", "name": "Verb", "plugins": [ "Reverb" ] },
            { "action": "set_send", "track": "Keys", "return": "Verb", "level_db": -12 },
            { "action": "set_send", "track": "Sparkle", "return": "Verb", "level_db": -8 } ] } },
        { "tool": "set_plugin_params", "args": { "track": "Drums", "plugin": "Drums", "params": [ { "param": "Kit", "value": "Simple 808" } ] } },
        { "tool": "set_plugin_params", "args": { "track": "Keys", "plugin": "Multi Synth", "params": [ { "param": "Model", "value": "Six-op FM: keys" } ] } }
    ])" },

    // "Write eight bars in A minor: Am, F, C, G, two bars each. Keep the drums laid back."
    { "ai-2.jpg", "arrange", "Keys", "", "Multi Synth", R"([
        { "tool": "write_notes", "args": { "track": "Drums", "from_bar": 1, "to_bar": 2, "repeat": 8, "notes": [
            { "pitch": 36, "start_bar": 1, "length_beats": 0.5, "velocity": 112 },
            { "pitch": 36, "start_bar": 1.625, "length_beats": 0.5, "velocity": 92 },
            { "pitch": 38, "start_bar": 1.25, "length_beats": 0.5, "velocity": 100 },
            { "pitch": 38, "start_bar": 1.75, "length_beats": 0.5, "velocity": 104 },
            { "pitch": 42, "start_bar": 1, "velocity": 80 }, { "pitch": 42, "start_bar": 1.125, "velocity": 56 },
            { "pitch": 42, "start_bar": 1.25, "velocity": 76 }, { "pitch": 42, "start_bar": 1.375, "velocity": 54 },
            { "pitch": 42, "start_bar": 1.5, "velocity": 80 }, { "pitch": 42, "start_bar": 1.625, "velocity": 58 },
            { "pitch": 46, "start_bar": 1.875, "length_beats": 0.5, "velocity": 70 } ] } },
        { "tool": "write_notes", "args": { "track": "Bass", "from_bar": 1, "to_bar": 9, "notes": [
            { "pitch": "A1", "start_bar": 1, "length_beats": 1.5 }, { "pitch": "A1", "start_bar": 1.375, "length_beats": 0.5 },
            { "pitch": "E2", "start_bar": 1.625, "length_beats": 0.5 }, { "pitch": "A1", "start_bar": 2, "length_beats": 1.5 },
            { "pitch": "G1", "start_bar": 2.75, "length_beats": 1 },
            { "pitch": "F1", "start_bar": 3, "length_beats": 1.5 }, { "pitch": "F1", "start_bar": 3.375, "length_beats": 0.5 },
            { "pitch": "C2", "start_bar": 3.625, "length_beats": 0.5 }, { "pitch": "F1", "start_bar": 4, "length_beats": 1.5 },
            { "pitch": "E1", "start_bar": 4.75, "length_beats": 1 },
            { "pitch": "C2", "start_bar": 5, "length_beats": 1.5 }, { "pitch": "C2", "start_bar": 5.375, "length_beats": 0.5 },
            { "pitch": "G2", "start_bar": 5.625, "length_beats": 0.5 }, { "pitch": "C2", "start_bar": 6, "length_beats": 1.5 },
            { "pitch": "B1", "start_bar": 6.75, "length_beats": 1 },
            { "pitch": "G1", "start_bar": 7, "length_beats": 1.5 }, { "pitch": "G1", "start_bar": 7.375, "length_beats": 0.5 },
            { "pitch": "D2", "start_bar": 7.625, "length_beats": 0.5 }, { "pitch": "G1", "start_bar": 8, "length_beats": 2 },
            { "pitch": "G#1", "start_bar": 8.75, "length_beats": 1 } ] } },
        { "tool": "write_notes", "args": { "track": "Keys", "from_bar": 1, "to_bar": 9, "notes": [
            { "pitch": "A2", "start_bar": 1, "length_beats": 3.5, "velocity": 84 }, { "pitch": "C3", "start_bar": 1, "length_beats": 3.5, "velocity": 80 },
            { "pitch": "E3", "start_bar": 1, "length_beats": 3.5, "velocity": 82 }, { "pitch": "G3", "start_bar": 1, "length_beats": 3.5, "velocity": 74 },
            { "pitch": "C3", "start_bar": 2.5, "length_beats": 2, "velocity": 70 }, { "pitch": "E3", "start_bar": 2.5, "length_beats": 2, "velocity": 72 },
            { "pitch": "A3", "start_bar": 2.5, "length_beats": 2, "velocity": 70 },
            { "pitch": "F2", "start_bar": 3, "length_beats": 3.5, "velocity": 84 }, { "pitch": "A2", "start_bar": 3, "length_beats": 3.5, "velocity": 80 },
            { "pitch": "C3", "start_bar": 3, "length_beats": 3.5, "velocity": 82 }, { "pitch": "E3", "start_bar": 3, "length_beats": 3.5, "velocity": 74 },
            { "pitch": "A2", "start_bar": 4.5, "length_beats": 2, "velocity": 70 }, { "pitch": "C3", "start_bar": 4.5, "length_beats": 2, "velocity": 72 },
            { "pitch": "F3", "start_bar": 4.5, "length_beats": 2, "velocity": 70 },
            { "pitch": "G2", "start_bar": 5, "length_beats": 3.5, "velocity": 84 }, { "pitch": "C3", "start_bar": 5, "length_beats": 3.5, "velocity": 80 },
            { "pitch": "E3", "start_bar": 5, "length_beats": 3.5, "velocity": 82 }, { "pitch": "B3", "start_bar": 5, "length_beats": 3.5, "velocity": 70 },
            { "pitch": "C3", "start_bar": 6.5, "length_beats": 2, "velocity": 70 }, { "pitch": "E3", "start_bar": 6.5, "length_beats": 2, "velocity": 72 },
            { "pitch": "G3", "start_bar": 6.5, "length_beats": 2, "velocity": 70 },
            { "pitch": "G2", "start_bar": 7, "length_beats": 3.5, "velocity": 84 }, { "pitch": "B2", "start_bar": 7, "length_beats": 3.5, "velocity": 80 },
            { "pitch": "D3", "start_bar": 7, "length_beats": 3.5, "velocity": 82 }, { "pitch": "F3", "start_bar": 7, "length_beats": 3.5, "velocity": 72 },
            { "pitch": "B2", "start_bar": 8.5, "length_beats": 2, "velocity": 70 }, { "pitch": "D3", "start_bar": 8.5, "length_beats": 2, "velocity": 72 },
            { "pitch": "G3", "start_bar": 8.5, "length_beats": 2, "velocity": 74 } ] } },
        { "tool": "set_loop", "args": { "from_bar": 1, "to_bar": 9 } }
    ])" },

    // "Make the sparkle stay in key, and have it repeat itself more, so it sounds like a hook."
    { "ai-3.jpg", "arrange", "Sparkle", "", "Random Notes", R"([
        { "tool": "set_plugin_params", "args": { "track": "Sparkle", "plugin": "Random Notes", "params": [
            { "param": "Scale", "value": "Major" }, { "param": "Lowest note", "value": 69 },
            { "param": "Steps", "value": "1/8" }, { "param": "Deja vu", "value": "75%" }, { "param": "Loop", "value": "8" } ] } },
        { "tool": "set_plugin_params", "args": { "track": "Sparkle", "plugin": "Resonator", "params": [
            { "param": "Model", "value": "Bells & bars" }, { "param": "Brightness", "value": "70%" } ] } },
        { "tool": "set_plugin_params", "args": { "track": "Sparkle", "plugin": "Grains", "params": [ { "param": "Mix", "value": "35%" } ] } }
    ])" },

    // (They record a guitar part over bars 5 to 8.) "I put guitar on the second half. Mix it so the guitar sits on top."
    { "ai-4.jpg", "mixer", "", "guitar", "", R"([
        { "tool": "analyze_mix", "args": { "from_bar": 1, "to_bar": 9 } },
        { "tool": "edit_session", "args": { "changes": [
            { "action": "add_plugin", "track": "Guitar", "plugin": "Compressor" },
            { "action": "set_mixer", "track": "Guitar", "volume_db": -6, "pan": 0.3 },
            { "action": "set_mixer", "track": "Bass", "volume_db": -9 },
            { "action": "set_mixer", "track": "Drums", "volume_db": -5 },
            { "action": "set_mixer", "track": "Keys", "volume_db": -6, "pan": -0.3 },
            { "action": "set_mixer", "track": "Sparkle", "volume_db": -2, "pan": -0.35 },
            { "action": "set_send", "track": "Guitar", "return": "Verb", "level_db": -16 },
            { "action": "set_track", "track": "Guitar", "arm": false } ] } },
        { "tool": "analyze_mix", "args": { "from_bar": 1, "to_bar": 9 } }
    ])" },

    // "Master it for streaming."
    { "ai-5.jpg", "arrange", "Master", "", "Mastering", R"([
        { "tool": "edit_session", "args": { "changes": [ { "action": "add_plugin", "track": "Master", "plugin": "Mastering" } ] } },
        { "tool": "set_plugin_params", "args": { "track": "Master", "plugin": "Mastering", "params": [
            { "param": "Target", "value": "Streaming" }, { "param": "Style", "value": "Warm" } ] } }
    ])" },

    // (They press Learn and play the song through.) "Export it."
    { "ai-6.jpg", "arrange", "Master", "learn", "Mastering", R"([
        { "tool": "export_audio", "args": { "from_bar": 1, "to_bar": 9, "tail_seconds": 3 } }
    ])" },
};
} // namespace

void MainComponent::runScreenshots (const File& outDir)
{
    struct Run
    {
        File out, work;
        demo::Songs songs;
        StringArray written;
        bool ok = true;
    };
    auto run = std::make_shared<Run>();
    run->out = outDir;
    run->work = File::getSpecialLocation (File::tempDirectory)
                    .getChildFile ("lathe-screenshots-" + String (Time::currentTimeMillis()));

    auto finish = [run]
    {
        run->work.deleteRecursively();
        std::cout << (run->ok ? "Wrote " : "Failed. Wrote ") << run->written.joinIntoString (", ")
                  << " in " << run->out.getFullPathName() << std::endl;
        JUCEApplicationBase::getInstance()->setApplicationReturnValue (run->ok ? 0 : 1);
        JUCEApplicationBase::quit();
    };
    auto shot = [run] (Component& c, const String& name, Rectangle<int> area = {})
    {
        if (saveShot (c, run->out.getChildFile (name), area))
            run->written.add (name);
        else
            run->ok = false;
    };

    run->out.createDirectory();
    if (auto r = demo::write (run->work, run->songs); r.failed())
    {
        std::cerr << "Couldn't make the demo song: " << r.getErrorMessage() << std::endl;
        run->ok = false;
        finish();
        return;
    }

    // A fixed window size, so the pictures are the same size every time.
    if (auto* window = findParentComponentOfClass<DocumentWindow>())
        window->setContentComponentSize (1440, 860);
    else
        setSize (1440, 860);
    loadProjectFile (run->songs.plain, run->songs.plain);
    detailShown = false;   // no plug-in panel: more room for the song
    resized();

    Component::SafePointer<MainComponent> self (this);
    // Give the waveform overviews a moment to build, then take the pictures in turn.
    Timer::callAfterDelay (2000, [self, run, shot, finish]
    {
        if (self == nullptr) return;
        self->setStatus ("Opened Night Drive");
        shot (*self, "arrange.jpg");

        // The note on the vocal, open, the way clicking its marker shows it.
        if (auto view = self->notes->makeThreadView (run->songs.noteId))
        {
            const auto area = self->getLocalArea (nullptr, self->arrangement.screenAreaFor (run->songs.noteTrackId, run->songs.noteBeat));
            {
                CallOutBox box (*view, area, self.getComponent());
                shot (*self, "notes.jpg");
                // A close-up: the open note and the lanes around it.
                const auto around = box.getBounds().getUnion (area).expanded (260, 150).getIntersection (self->getLocalBounds());
                shot (*self, "notes-detail.jpg", around);
            }
        }
        else
        {
            run->ok = false;
        }

        self->setMixerShown (true);
        Timer::callAfterDelay (500, [self, run, shot, finish]
        {
            if (self == nullptr) return;
            shot (*self, "mixer.jpg");

            // Lathe Cloud's track-limited share, as the bandmate who may push only Guitar sees it
            // (cloud.html): the banner, Guitar outlined and marked Yours, everything else dimmed.
            for (auto& t : self->edit.tracks)
                if (t->name == "Guitar")
                {
                    self->ctx.pushTracks = { t->id };
                    self->ctx.pushTrackNames = t->name;
                }
            self->showPushBanner();
            Timer::callAfterDelay (500, [self, run, shot, finish]
            {
                if (self == nullptr) return;
                const bool limited = self->ctx.isPushLimited();
                if (limited)
                    shot (*self, "cloud-push-guitar-mixer.jpg", { 0, 0, 700, 689 });
                self->setMixerShown (false);
                Timer::callAfterDelay (500, [self, run, shot, finish, limited]
                {
                    if (self == nullptr) return;
                    if (limited)
                        shot (*self, "cloud-push-guitar.jpg", { 0, 0, 900, 432 });
                    else
                        run->ok = false;   // the demo song has no Guitar track any more
                    self->ctx.pushTracks.clear();
                    self->ctx.pushTrackNames = {};
                    self->showPushBanner();

                    // The shared copy, for its History window.
                    self->loadProjectFile (run->songs.shared, run->songs.shared);
                    Timer::callAfterDelay (1000, [self, run, shot, finish]
                    {
                        if (self == nullptr) return;
                        auto view = self->cloud->makeHistoryView();
                        view->setSize (900, 540);
                        shot (*view, "history.jpg");
                        self->runDawShots (run->out, run->work, run->songs.plain, [self, run, finish] (bool dawOk, StringArray dawWritten)
                        {
                            run->ok = run->ok && dawOk;
                            run->written.addArray (dawWritten);
                            if (self == nullptr) return;
                            self->runDocShots (run->out, run->songs.plain, [self, run, finish] (bool docsOk, StringArray docsWritten)
                            {
                                run->ok = run->ok && docsOk;
                                run->written.addArray (docsWritten);
                                if (self == nullptr) return;
                                self->runAssistantShots (run->out, run->work, [run, finish] (bool ok, StringArray written)
                                {
                                    run->ok = run->ok && ok;
                                    run->written.addArray (written);
                                    finish();
                                });
                            });
                        });
                    });
                });
            });
        });
    });
}

void MainComponent::runDawShots (const File& outDir, const File& work, const File& song, std::function<void (bool, StringArray)> done)
{
    struct Run
    {
        StringArray written;
        bool ok = true;
        File outDir;
    };
    auto run = std::make_shared<Run>();
    run->outDir = outDir;
    auto shot = [outDir, run] (Component& c, const String& name)
    {
        if (saveShot (c, outDir.getChildFile (name)))
            run->written.add (name);
        else
        {
            run->ok = false;
            std::cerr << "Couldn't draw " << name << std::endl;
        }
    };
    auto fail = [run] (const String& why) { run->ok = false; std::cerr << why << std::endl; };

    loadProjectFile (song, song);
    auto named = [this] (const String& name) -> std::shared_ptr<Track>
    {
        for (auto* list : { &edit.tracks, &edit.buses })
            for (auto& t : *list)
                if (t->name == name)
                    return t;
        return {};
    };
    // Some of Lathe's own devices, as a band would put them on Night Drive.
    auto add = [this] (Track& t, const String& id)
    {
        for (auto& info : devices::all())
            if (info.id == id)
            {
                String error;
                auto slot = engine.makeSlot (devices::describe (info), {}, error);
                if (slot->instance != nullptr && t.isBus())
                    devices::startOnReturn (*slot->instance);
                t.plugins.push_back (slot);
                return slot->instance != nullptr;
            }
        return false;
    };
    auto keys = named ("Keys"), lead = named ("Lead"), plate = named ("Plate"), echo = named ("Echo"), bass = named ("Bass"), vocal = named ("Vocal");
    if (keys == nullptr || lead == nullptr || plate == nullptr || echo == nullptr || bass == nullptr || vocal == nullptr
        || ! add (*keys, "poly") || ! add (*keys, "compressor") || ! add (*keys, "saturator") || ! add (*lead, "multi") || ! add (*plate, "reverb") || ! add (*echo, "delay"))
    {
        fail ("The DAW pictures need Night Drive's tracks and Lathe's devices");
        done (false, {});
        return;
    }
    // The synths come in hot: bring the master down to a level a mix would sit at.
    edit.master->volumeDb = -9.0f;
    edit.changed();
    engine.rebuild();
    edit.clearUndo();
    edit.dirty = false;
    // A loop over the chorus.
    edit.loopEnabled = true;
    edit.loopStart = 32.0;
    edit.loopEnd = 48.0;

    Component::SafePointer<MainComponent> self (this);

    // 1. The piano roll, open on the lead line, with the loop on.
    ctx.selection = {};
    ctx.selection.trackId = lead->id;
    if (! lead->clips.empty())
        ctx.openClipEditor (lead->id, lead->clips.front().id);
    arrangement.refresh();
    Timer::callAfterDelay (800, [self, run, shot, fail, keys, bass, vocal, work, done]
    {
        if (self == nullptr) return;
        shot (*self, "daw-pianoroll.jpg");

        // 2. Lathe's own synth on the keys, in the panel under the song.
        self->ctx.selection = {};
        self->ctx.selection.trackId = keys->id;
        if (self->ctx.selectionChanged)
            self->ctx.selectionChanged();
        self->showDetail (false);
        self->detailHeight = 290;
        self->resized();
        Timer::callAfterDelay (800, [self, run, shot, fail, bass, vocal, work, done]
        {
            if (self == nullptr) return;
            shot (*self, "daw-devices.jpg");

            // 3. Compare: Before, then a few mix moves (they make the Undo History too), Now, and
            // a reference: the same song mixed brighter and louder, rendered to a file.
            auto& cmp = *self->compare;
            auto r = cmp.render (Compare::before, [self, run, shot, fail, bass, vocal, work, done] (Result rb)
            {
                if (self == nullptr) return;
                if (rb.failed()) fail ("Compare Before: " + rb.getErrorMessage());
                auto& e = self->edit;

                // Your moves, one step each, then the assistant's (labelled the way its tools do).
                e.commitUndoStep();
                vocal->volumeDb = vocal->volumeDb.load() + 1.5f;
                e.adjusted();
                e.commitUndoStep();
                bass->eq.bands[2].freq = 250.0f;
                bass->eq.bands[2].gainDb = -3.0f;
                bass->eq.bands[2].q = 1.2f;
                e.adjusted();
                e.commitUndoStep();
                vocal->getSend (vocal->sends.empty() ? -1 : vocal->sends.front()->busId, false);
                for (auto& s : vocal->sends) s->levelDb = s->levelDb.load() - 3.0f;
                e.adjusted();
                e.labelNextStep ("\"Vocal\": send to \"Plate\" -9.0 dB; \"Vocal\": send to \"Echo\" -15.0 dB", true);
                e.commitUndoStep();
                // One more of yours, taken back, so the list shows a step that can be redone.
                if (auto g = self->edit.tracks.size() > 2 ? self->edit.tracks[2] : nullptr)
                {
                    g->pan = -0.3f;
                    e.adjusted();
                    e.commitUndoStep();
                    e.undo();
                }
                self->engine.rebuild();

                // The reference: master up and brighter for one render, then back as it was.
                const auto refFile = work.getChildFile ("Finished single.wav");
                {
                    auto& m = *e.master;
                    const float oldVol = m.volumeDb.load();
                    const auto oldOn = m.eq.bands[4].on.load();
                    const float oldGain = m.eq.bands[4].gainDb.load(), oldFreq = m.eq.bands[4].freq.load();
                    m.volumeDb = oldVol + 4.0f;
                    m.eq.bands[4].on = true;
                    m.eq.bands[4].freq = 6000.0f;
                    m.eq.bands[4].gainDb = 3.5f;
                    AudioBuffer<float> mix;
                    Engine::ExportSettings s;
                    s.mix = true;
                    s.stems = false;
                    s.startBeat = e.loopStart;
                    s.endBeat = e.loopEnd;
                    s.tailSeconds = 0.0;
                    auto rr = self->engine.renderOffline (s, [] (double) { return true; },
                        [&mix] (const std::vector<Engine::RenderTap>&, int64 length) { mix.setSize (2, (int) length); mix.clear(); return Result::ok(); },
                        [&mix] (int tap, const AudioBuffer<float>& b, int start, int count, int64 at)
                        {
                            if (tap != 0 || at >= mix.getNumSamples()) return;
                            const int n = (int) jmin ((int64) count, (int64) mix.getNumSamples() - at);
                            for (int ch = 0; ch < 2; ++ch)
                                mix.copyFrom (ch, (int) at, b, jmin (ch, b.getNumChannels() - 1), start, n);
                        });
                    m.volumeDb = oldVol;
                    m.eq.bands[4].on = oldOn;
                    m.eq.bands[4].gainDb = oldGain;
                    m.eq.bands[4].freq = oldFreq;
                    if (rr.failed())
                        fail ("The reference render: " + rr.getErrorMessage());
                    refFile.deleteFile();
                    std::unique_ptr<OutputStream> stream (refFile.createOutputStream());
                    WavAudioFormat wav;
                    if (auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (self->engine.getSampleRate())
                                                                  .withNumChannels (2).withBitsPerSample (24)))
                        w->writeFromAudioSampleBuffer (mix, 0, mix.getNumSamples());
                }

                auto& cmp2 = *self->compare;
                auto rn = cmp2.render (Compare::now, [self, run, shot, fail, refFile, done] (Result rnow)
                {
                    if (self == nullptr) return;
                    if (rnow.failed()) fail ("Compare Now: " + rnow.getErrorMessage());
                    auto rl = self->compare->loadReference (refFile, [self, run, shot, fail, done] (Result rref)
                    {
                        if (self == nullptr) return;
                        if (rref.failed()) fail ("Compare reference: " + rref.getErrorMessage());
                        self->compare->setHeard (Compare::now);
                        self->compare->setPositionSeconds (self->compare->getLengthSeconds() * 0.38);
                        CompareWindow::show (*self->compare, nullptr);
                        UndoHistoryWindow::show (self->edit, nullptr, nullptr);
                        // Play Along, halfway through the bar before a key change (not an undo step).
                        const auto markerWas = self->edit.insertMarker;
                        const double bar = self->edit.beatsPerBar();
                        self->edit.keys = { { 0.0, 9, Scale::minorPentatonic }, { 4.0 * bar, 0, Scale::major } };
                        self->edit.insertMarker = 3.5 * bar;
                        self->settings.setValue ("playAlong.instruments", "Guitar");
                        // The bass has a key of its own from bar 3: A dorian, which Play Along's Bass follows.
                        for (auto& t : self->edit.tracks)
                            if (t->name == "Bass")
                                t->keys = { { 2.0 * bar, 9, Scale::dorian } };
                        self->arrangement.refresh();
                        PlayAlongWindow::show (self->ctx);
                        Timer::callAfterDelay (600, [self, run, shot, done, markerWas]
                        {
                            if (self == nullptr) return;
                            for (int i = 0; i < TopLevelWindow::getNumTopLevelWindows(); ++i)
                            {
                                auto* w = TopLevelWindow::getTopLevelWindow (i);
                                if (dynamic_cast<CompareWindow*> (w) != nullptr)
                                    shot (*dynamic_cast<DocumentWindow*> (w)->getContentComponent(), "daw-compare.jpg");
                                else if (dynamic_cast<UndoHistoryWindow*> (w) != nullptr)
                                    shot (*dynamic_cast<DocumentWindow*> (w)->getContentComponent(), "daw-undo-history.jpg");
                                else if (dynamic_cast<PlayAlongWindow*> (w) != nullptr)
                                    shot (*dynamic_cast<DocumentWindow*> (w)->getContentComponent(), "daw-play-along.jpg");
                            }
                            // Play Along again, with the chord sheet: Am7 picked, its open voicing on the guitar.
                            PlayAlongWindow::closeIfOpen();
                            self->settings.setValue ("playAlong.instruments", "Guitar,Chords");
                            self->settings.setValue ("playAlong.chord", "0,1,0");
                            PlayAlongWindow::show (self->ctx);
                            for (int i = 0; i < TopLevelWindow::getNumTopLevelWindows(); ++i)
                                if (auto* w = dynamic_cast<PlayAlongWindow*> (TopLevelWindow::getTopLevelWindow (i)))
                                    shot (*w->getContentComponent(), "daw-play-along-chords.jpg");
                            if (saveShot (self->arrangement, run->outDir.getChildFile ("daw-key-lane.jpg"),
                                          { 0, 0, jmin (self->arrangement.getWidth(), 900), theme::rulerHeight + theme::keyLaneHeight + 140 }))
                                run->written.add ("daw-key-lane.jpg");
                            {
                                // The Tempo lane (docs/automation.md): a faster chorus, and a gradual slow-down after it.
                                const double bar = self->edit.beatsPerBar();
                                const auto was = self->edit.tempoLane;
                                const double marker = self->edit.insertMarker;
                                self->edit.retime ([&]
                                {
                                    self->edit.tempoLane.points = { { 0.0, (float) self->edit.tempo, AutoShape::step, 0.0f },
                                                                    { 4.0 * bar, 104.0f, AutoShape::step, 0.0f },
                                                                    { 8.0 * bar, 104.0f, AutoShape::curve, -0.4f },
                                                                    { 10.0 * bar, 84.0f, AutoShape::step, 0.0f } };
                                });
                                self->edit.insertMarker = 5.0 * bar;
                                self->arrangement.refresh();
                                self->transport.refresh();
                                if (saveShot (self->arrangement, run->outDir.getChildFile ("daw-tempo-lane.jpg"),
                                              { 0, 0, jmin (self->arrangement.getWidth(), 900),
                                                theme::rulerHeight + TempoLaneView::kHeight + theme::keyLaneHeight + 140 }))
                                    run->written.add ("daw-tempo-lane.jpg");
                                self->edit.retime ([&] { self->edit.tempoLane = was; });
                                self->edit.insertMarker = marker;
                                self->arrangement.refresh();
                                self->transport.refresh();
                            }
                            if (self->edit.tracks.size() > 1)
                            {
                                // Automation (docs/automation.md): a ride on the first track, and an LFO on the second's.
                                const double bar = self->edit.beatsPerBar();
                                auto& ride = *self->edit.tracks[0];
                                auto& wobble = *self->edit.tracks[1];
                                const auto rideWas = ride.automation, wobbleWas = wobble.automation;
                                const bool rideShown = ride.showAutomation, wobbleShown = wobble.showAutomation;
                                AutoLane a, b;
                                a.target = b.target = AutoTarget::volume();
                                a.height = b.height = 76.0f;
                                a.points = { { 0.0, -24.0f, AutoShape::curve, 0.4f }, { 2.0 * bar, -3.0f, AutoShape::linear, 0.0f },
                                             { 4.0 * bar, -3.0f, AutoShape::linear, 0.0f }, { 4.5 * bar, -12.0f, AutoShape::linear, 0.0f },
                                             { 6.0 * bar, 0.0f, AutoShape::linear, 0.0f } };
                                b.points = { { 0.0, -6.0f, AutoShape::linear, 0.0f }, { 2.0 * bar, -18.0f, AutoShape::linear, 0.0f },
                                             { 5.0 * bar, -4.0f, AutoShape::linear, 0.0f } };
                                LfoRegion lfo;
                                lfo.start = 2.0 * bar;
                                lfo.end = 5.0 * bar;
                                lfo.shape = LfoShape::triangle;
                                lfo.rate = "1/4";
                                lfo.depth = 0.35f;
                                b.lfos = { lfo };
                                ride.automation = { a };
                                wobble.automation = { b };
                                ride.showAutomation = wobble.showAutomation = true;
                                self->arrangement.refresh();
                                if (saveShot (self->arrangement, run->outDir.getChildFile ("daw-automation.jpg"),
                                              { 0, 0, jmin (self->arrangement.getWidth(), 900), jmin (self->arrangement.getHeight(), 410) }))
                                    run->written.add ("daw-automation.jpg");
                                ride.automation = rideWas;
                                wobble.automation = wobbleWas;
                                ride.showAutomation = rideShown;
                                wobble.showAutomation = wobbleShown;
                                self->arrangement.refresh();
                            }
                            {
                                // A range of bars across two tracks (docs/arranging.md, "Selecting a range").
                                Edit::TimeRange r;
                                r.from = 2.0 * self->edit.beatsPerBar();
                                r.to = 4.0 * self->edit.beatsPerBar();
                                for (size_t i = 0; i < self->edit.tracks.size() && r.trackIds.size() < 2; ++i)
                                    r.trackIds.insert (self->edit.tracks[i]->id);
                                self->ctx.setRange (r);
                                self->arrangement.refresh();
                                if (saveShot (self->arrangement, run->outDir.getChildFile ("daw-range.jpg"),
                                              { 0, 0, jmin (self->arrangement.getWidth(), 900), theme::rulerHeight + theme::keyLaneHeight + 260 }))
                                    run->written.add ("daw-range.jpg");
                                self->ctx.setRange ({});
                            }
                            PlayAlongWindow::closeIfOpen();
                            self->edit.keys.clear();
                            for (auto& t : self->edit.tracks)
                                t->keys.clear();
                            self->arrangement.refresh();
                            self->edit.insertMarker = markerWas;
                            {
                                // The one-time question about anonymous milestones (privacy page).
                                const auto f = run->outDir.getChildFile ("welcome-milestones.jpg");
                                f.deleteFile();
                                FileOutputStream out (f);
                                JPEGImageFormat jpeg;
                                jpeg.setQuality (0.9f);
                                if (out.openedOk() && jpeg.writeImageToStream (milestonesDialogImage(), out))
                                    run->written.add (f.getFileName());
                            }
                            CompareWindow::closeIfOpen();
                            UndoHistoryWindow::closeIfOpen();
                            self->compare->projectChanged();
                            self->showDetail (false);
                            self->detailHeight = 190;
                            // Leave nothing behind for the assistant pictures, which start a new song.
                            self->edit.loopEnabled = false;
                            self->edit.clearUndo();
                            self->edit.dirty = false;
                            done (run->ok, run->written);
                        });
                    });
                    if (rl.failed()) { fail ("Compare reference: " + rl.getErrorMessage()); done (false, run->written); }
                });
                if (rn.failed()) { fail ("Compare Now: " + rn.getErrorMessage()); done (false, run->written); }
            });
            if (r.failed()) { fail ("Compare Before: " + r.getErrorMessage()); done (false, run->written); }
        });
    });
}

void MainComponent::runDocShots (const File& outDir, const File& song, std::function<void (bool, StringArray)> done)
{
    struct Run { StringArray written; bool ok = true; };
    auto run = std::make_shared<Run>();
    auto shot = [outDir, run] (Component& c, const String& name, Rectangle<int> area = {})
    {
        if (saveShot (c, outDir.getChildFile (name), area))
            run->written.add (name);
        else
        {
            run->ok = false;
            std::cerr << "Couldn't draw " << name << std::endl;
        }
    };

    // Every built-in device's own panel, as it opens (docs-device-<id>.jpg).
    for (auto& info : devices::all())
    {
        auto device = info.create();
        device->prepareToPlay (48000.0, 256);
        if (auto* ds = dynamic_cast<devices::DrumSampler*> (device.get()))
            devices::loadShowcaseKit (*ds);   // a kit on its pads, not sixteen empty ones
        if (auto* ks = dynamic_cast<devices::KeysSampler*> (device.get()))
            devices::loadShowcaseSample (*ks);   // a piano note on it, not an empty waveform
        std::unique_ptr<AudioProcessorEditor> editor (device->createEditor());
        if (editor == nullptr)
            continue;
        shot (*editor, "docs-device-" + info.id + ".jpg");
        editor.reset();
    }

    loadProjectFile (song, song);
    auto named = [this] (const String& name) -> std::shared_ptr<Track>
    {
        for (auto& t : edit.tracks)
            if (t->name == name)
                return t;
        return {};
    };
    edit.master->volumeDb = -9.0f;
    detailShown = true;
    detailHeight = 250;
    if (auto vocal = named ("Vocal"))
    {
        ctx.selection = {};
        ctx.selection.trackId = vocal->id;
        if (ctx.selectionChanged)
            ctx.selectionChanged();
    }
    resized();
    arrangement.refresh();

    Component::SafePointer<MainComponent> self (this);
    Timer::callAfterDelay (1500, [self, run, shot, named, done]
    {
        if (self == nullptr) return;
        auto& me = *self;
        me.setStatus ("Opened Night Drive");
        shot (me, "docs-window.jpg");
        shot (me, "docs-transport.jpg", me.transport.getBounds());
        const auto lanes = me.arrangement.getBounds();
        shot (me, "docs-tracks.jpg", { lanes.getX(), lanes.getY(), jmin (lanes.getWidth(), 820), jmin (lanes.getHeight(), 360) });
        shot (me, "docs-devices.jpg", me.devices.getBounds());

        // Help > Getting Started, two steps in, the next one's Show Me ring on the record button.
        {
            gettingstarted::show (me.settings);
            gettingstarted::tick (me.settings, "played");
            gettingstarted::tick (me.settings, "interface");
            const auto size = me.gettingStarted.preferredSize();
            me.gettingStarted.setBounds (me.songArea.getRight() - size.x - 22, me.songArea.getBottom() - size.y - 22, size.x, size.y);
            me.gettingStarted.setVisible (true);
            me.gettingStarted.refresh();
            me.gettingStarted.toFront (false);
            const auto card = me.gettingStarted.getBounds();
            shot (me, "docs-getting-started.jpg", card.expanded (40, 30).getIntersection (me.getLocalBounds()));
            me.spotlight.setBounds (me.getLocalBounds());
            me.pointAt (me.transport.getRecordButton());
            shot (me, "docs-show-me.jpg", me.transport.getBounds().withTrimmedRight (me.transport.getWidth() / 2).withHeight (me.transport.getHeight() + 12));
            me.spotlight.setVisible (false);
            me.gettingStarted.setVisible (false);
            gettingstarted::hide (me.settings);
        }

        // The channel EQ, with a low cut and a dip on the bass.
        if (auto bass = named ("Bass"))
        {
            bass->eq.bands[0].on = true;
            bass->eq.bands[0].freq = 40.0f;
            bass->eq.bands[2].freq = 250.0f;
            bass->eq.bands[2].gainDb = -3.0f;
            bass->eq.bands[2].q = 1.2f;
            bass->eq.bands[3].freq = 900.0f;
            bass->eq.bands[3].gainDb = 2.5f;
            me.edit.adjusted();
            me.ctx.selection = {};
            me.ctx.selection.trackId = bass->id;
            if (me.ctx.selectionChanged)
                me.ctx.selectionChanged();
        }
        else
            run->ok = false;

        // A group of the keys and the lead, with its own bus.
        auto keys = named ("Keys"), lead = named ("Lead");
        if (keys != nullptr && lead != nullptr)
        {
            if (auto g = me.edit.createGroup ({ keys->id, lead->id }, "Synths"))
                me.edit.makeGroupBus (g->id);
            me.edit.changed();
        }
        else
            run->ok = false;
        me.arrangement.refresh();
        me.resized();

        Timer::callAfterDelay (800, [self, run, shot, done]
        {
            if (self == nullptr) return;
            auto& me = *self;
            shot (me, "docs-eq.jpg", me.devices.getBounds());
            const auto lanes = me.arrangement.getBounds();
            shot (me, "docs-group.jpg", { lanes.getX(), lanes.getY(), jmin (lanes.getWidth(), 820), jmin (lanes.getHeight(), 420) });
            me.setMixerShown (true);
            me.openPluginBrowser();
            showExportDialog (me.ctx);

            Timer::callAfterDelay (800, [self, run, shot, done]
            {
                if (self == nullptr) return;
                auto& me = *self;
                shot (me, "docs-mixer.jpg");
                if (me.browserWindow != nullptr)
                {
                    shot (*me.browserWindow->getContentComponent(), "docs-browser.jpg");
                    me.browserWindow.reset();
                }
                for (int i = TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
                    if (auto* w = dynamic_cast<DialogWindow*> (TopLevelWindow::getTopLevelWindow (i)))
                        if (w->getName() == "Export")
                        {
                            hideHomeFolder (*w->getContentComponent());
                            shot (*w->getContentComponent(), "docs-export.jpg");
                            w->exitModalState (0);
                        }
                me.setMixerShown (false);

                // The Drum Sequencer: a beat on a Drum Sampler (the Simple 909 kit) under the song.
                auto beat = me.edit.addTrack (TrackKind::midi, "Beat");
                int beatClip = -1;
                for (auto& info : devices::all())
                    if (info.id == "drumsampler")
                    {
                        String error;
                        auto slot = me.engine.makeSlot (devices::describe (info), {}, error);
                        if (auto* ds = dynamic_cast<devices::DrumSampler*> (slot->instance.get()))
                        {
                            devices::loadShowcaseKit (*ds);
                            beat->plugins.push_back (slot);
                        }
                    }
                {
                    Clip c;
                    c.id = beatClip = me.edit.newId();
                    c.kind = ClipKind::midi;
                    c.name = "Beat";
                    c.start = 0.0;
                    c.length = 2.0 * me.edit.beatsPerBar();
                    const std::pair<int, const char*> beatLanes[] {
                        { 36, "x... .... x.x. .... | x... .... x... ..x." },
                        { 38, ".... X... .... X... | .... X... .... X..o" },
                        { 39, ".... .... .... .... | .... .... .... X..." },
                        { 42, "x.6. x.6. x.6. x.6. | x.6. x.6. x.6. x..." },
                        { 46, ".... .... .... .... | .... .... .... ..x." },
                        { 49, "X... .... .... .... | .... .... .... ...." } };
                    for (auto& [pitch, steps] : beatLanes)
                        drumgrid::writeLane (c.notes, pitch, steps, 0.25, c.length);
                    c.notes.push_back ({ 41, 7.37, 0.3, 0.7f });   // a tom played by hand, off the grid
                    drumgrid::writeChance (c.notes, 42, "x.5.", 0.25, c.length);   // the hat's off-beats half the time
                    drumgrid::writeLane (c.notes, 37, "x..", 0.25, c.length);      // a 3-step rim against the bar
                    drumgrid::setLoop (c, 37, 0.75);
                    beat->clips.push_back (c);
                }
                me.edit.changed();
                me.ctx.selection = {};
                me.ctx.selection.trackId = beat->id;
                if (me.ctx.selectionChanged)
                    me.ctx.selectionChanged();
                me.detailHeight = 420;
                me.arrangement.refresh();
                me.ctx.openClipEditor (beat->id, beatClip);
                me.drumSequencer.focusPitch (42);

                Timer::callAfterDelay (800, [self, run, shot, done, beat]
                {
                    if (self == nullptr) return;
                    auto& me = *self;
                    shot (me, "docs-drum-sequencer.jpg", me.drumSequencer.getBounds());
                    shot (me, "daw-drumsequencer.jpg");
                    me.showDetail (false);
                    me.detailHeight = 190;

                    // The Launch view: the song's own parts in four-bar pieces, a scene playing and
                    // two clips waiting for the next bar.
                    {
                        auto& e = me.edit;
                        e.ensureScenes();
                        const double piece = 4.0 * e.beatsPerBar();
                        const char* const names[] { "Intro", "Verse", "Chorus", "Break", "Outro" };
                        for (int row = 0; row < 5; ++row)
                        {
                            e.scenes[(size_t) row].name = names[row];
                            for (auto& t : e.tracks)
                                for (auto& c : t->clips)
                                {
                                    const double from = row * piece;
                                    if (from < c.start - 1.0e-6 || from >= c.end() - 1.0e-6)
                                        continue;
                                    Clip s = c;
                                    s.name = t->name + " " + String (row + 1);
                                    s.length = jmin (piece, c.end() - from);
                                    if (c.kind == ClipKind::audio)
                                    {
                                        if (auto src = me.pool.get (c.file))
                                            s.sourceOffset += (int64) e.clipMap (c, src->sampleRate).samplesBetween (c.start, from);
                                    }
                                    else
                                    {
                                        s.notes.clear();
                                        for (auto n : c.notes)
                                            if ((n.start -= from - c.start) >= -1.0e-6 && n.start < s.length)
                                                s.notes.push_back (n);
                                    }
                                    e.setSlotClip (*t, row, s);
                                    break;
                                }
                        }
                        if (auto* c = e.slotClip (*beat, 0))
                        {
                            c->launch.actionA = FollowAction::next;
                            c->launch.actionB = FollowAction::again;
                            c->launch.chanceA = 25;
                        }
                        e.tracks.front()->arm = true;
                        e.changed();
                        e.needsRebuild = false;
                        me.engine.rebuild();
                        me.showView (MainView::session);
                        me.engine.launchScene (0);
                        // Nothing plays in a screenshot run: hand the engine its blocks here.
                        AudioBuffer<float> out (8, 128);
                        auto play = [&me, &out] (double seconds)
                        {
                            for (int i = 0; i < (int) (seconds * 48000.0 / 128.0); ++i)
                                me.engine.audioDeviceIOCallbackWithContext (nullptr, 0, out.getArrayOfWritePointers(), 8, 128, {});
                        };
                        play (3.1);
                        for (size_t i = 0; i < e.tracks.size(); ++i)
                            if (i % 3 == 1 && e.slotClip (*e.tracks[i], 1) != nullptr)
                                me.engine.launchSlot (e.tracks[i]->id, 1);
                        play (0.05);
                        me.session.refresh();
                        me.session.reveal (beat->id, 0);
                        me.openNoteEditor (beat->id, e.slotClip (*beat, 0) != nullptr ? e.slotClip (*beat, 0)->id : -1, NoteView::pianoRoll);
                        me.session.tick();
                    }

                    Timer::callAfterDelay (440, [self, run, shot, done]
                    {
                        if (self == nullptr) return;
                        auto& me = *self;
                        shot (me, "docs-launch.jpg");
                        shot (me, "docs-launch-settings.jpg", me.launchPanel.getBounds());
                        me.engine.stop();
                        me.engine.backToArrangement();
                        me.showDetail (false);
                        me.startLooperShot();

                        Timer::callAfterDelay (900, [self, run, shot, done]   // (the waveforms are read in the background)
                        {
                            if (self == nullptr) return;
                            auto& me = *self;
                            me.loopView.refresh();
                            me.loopView.tick();
                            shot (me, "docs-looper.jpg");
                            me.engine.stop();
                            me.engine.backToArrangement();
                            me.showView (MainView::arrange);
                            me.detailShown = false;
                            me.edit.clearUndo();
                            me.edit.dirty = false;
                            me.resized();
                            done (run->ok, run->written);
                        });
                    });
                });
            });
        });
    });
}

/** The Looper's picture: five rings of different lengths, recorded from the demo song's own tracks, with a
    layer being added to one. Nothing plays in a screenshot run, so the engine is handed its blocks here. */
void MainComponent::startLooperShot()
{
    struct Plan { const char* name; int bars, beats; };
    const Plan plans[] { { "Beat", 2, 4 }, { "Low", 1, 8 }, { "Riff", 3, 4 }, { "Voice", 1, 5 }, { "Wide", 4, 4 } };
    std::vector<std::shared_ptr<Track>> sources;
    for (auto& t : edit.tracks)
        if (t->isAudio() && ! t->clips.empty())   // (the demo song's MIDI tracks have no instruments)
            sources.push_back (t);
    if (sources.empty())
        return;
    edit.loopEnabled = false;
    edit.setUpLooper (numElementsInArray (plans), sources.front()->id, 0, false);
    const auto rings = edit.rings();
    for (size_t i = 0; i < rings.size(); ++i)
    {
        rings[i]->name = plans[i].name;
        rings[i]->loopSetup.bars = plans[i].bars;
        rings[i]->loopSetup.beatsInBar = plans[i].beats;
        rings[i]->input.track = sources[i % sources.size()]->id;
    }
    engine.setLoopKnob (rings[2], devices::loopfx::kFilter, 0.32f);
    engine.setLoopKnob (rings[3], devices::loopfx::kEcho, 0.4f);
    engine.setLoopKnob (rings[3], devices::loopfx::kSpace, 0.55f);
    engine.setLoopKnob (rings[4], devices::loopfx::kFade, 0.3f);
    edit.changed();
    edit.needsRebuild = false;
    engine.rebuild();
    edit.insertMarker = 16.0;
    engine.seekTo (16.0);   // past the intro, where everyone plays
    AudioBuffer<float> out (8, 128);
    auto play = [&] (double seconds)
    {
        for (int i = 0; i < (int) (seconds * 48000.0 / 128.0); ++i)
        {
            engine.audioDeviceIOCallbackWithContext (nullptr, 0, out.getArrayOfWritePointers(), 8, 128, {});
            if (i % 40 == 0)
            {
                engine.waitForLoopFiles();
                engine.serviceLoops();
            }
        }
    };
    auto tap = [&] (const Track& t)
    {
        engine.loopPress (t.id, -1, 0);
        play (0.05);
        engine.loopRelease (t.id, 0);
    };
    engine.serviceLoops();
    engine.play();
    play (0.05);
    for (auto& t : rings)
        tap (*t);
    const double beat = 60.0 / edit.tempo;
    play (beat * 21.0);
    tap (*rings[0]);
    play (beat * 8.0);
    tap (*rings[0]);
    play (beat * 3.3);
    edit.needsRebuild = false;
    engine.rebuild();
    play (beat * 2.0);
    for (auto& t : rings)
        t->input.track = rings[0]->input.track;
    edit.keepAsScene (engine.playingClips(), "Bridge");
    showView (MainView::loops);
    ctx.selectTrack (sources.front()->id);
}

void MainComponent::runAssistantShots (const File& outDir, const File& work, std::function<void (bool, StringArray)> done)
{
    struct State
    {
        assistant::Tools tools;
        Array<var> log;
        StringArray written;
        bool ok = true;
        size_t step = 0;
        std::function<void()> next;
        State (Edit& e, Engine& en) : tools (e, en) {}
    };
    auto st = std::make_shared<State> (edit, engine);
    // New, as File > New does it; never Open or Save (that would touch the real projects folder).
    st->tools.project.newProject = [this, work] (const File& templateFile) -> String
    {
        newProject (templateFile);
        // Its audio and exports go in the run's scratch folder, not the real Unsaved folder.
        edit.workDir = work.getChildFile ("AI assistant demo");
        updateTitle();
        return {};
    };
    st->tools.showStatus = [this] (const String& s) { setStatus (s); };

    // A smaller window than the other pictures: on the page it's shown beside the chat, and
    // the controls need to be big enough to read there.
    if (auto* window = findParentComponentOfClass<DocumentWindow>())
        window->setContentComponentSize (1180, 720);
    else
        setSize (1180, 720);
    detailHeight = 190;

    Component::SafePointer<MainComponent> self (this);
    using Calls = std::shared_ptr<Array<var>>;

    // One call, the way the connection makes it: long tools (analyze_mix, export_audio) run on
    // their own thread while this waits for them, without blocking the message thread.
    auto callTool = [self, weak = std::weak_ptr<State> (st)] (const var& c, std::function<void (var result, String status)> then)
    {
        auto st = weak.lock();
        if (st == nullptr)
            return;
        const auto name = c["tool"].toString();
        if (! assistant::Tools::isLongTool (name))
        {
            String status;
            const auto result = st->tools.call (name, c["args"], status);
            then (result, status);
            return;
        }
        var immediate;
        auto job = st->tools.startLongTool (name, c["args"], immediate);
        if (job == nullptr)
        {
            then (immediate, {});
            return;
        }
        auto poll = std::make_shared<std::function<void()>>();
        *poll = [self, job, then, poll, waited = 0]() mutable
        {
            if (self == nullptr)
                return;
            if (job->done.wait (0) || (waited += 50) > assistant::kLongToolSeconds * 1000)
            {
                const auto result = job->done.wait (0) ? job->result : assistant::toolText ("timed out", true);
                auto callback = then;
                MessageManager::callAsync ([poll] { *poll = nullptr; });   // it holds itself: let it go, once it's finished
                callback (result, {});
                return;
            }
            Timer::callAfterDelay (50, [poll] { if (*poll) (*poll)(); });
        };
        (*poll)();
    };

    // The state owns the step function, which only holds the state weakly; each pending step holds
    // it strongly. Once the last step is done nothing holds it, and it all goes.
    st->next = [self, weak = std::weak_ptr<State> (st), outDir, work, done, callTool]
    {
        auto st = weak.lock();
        if (self == nullptr || st == nullptr)
            return;
        if (st->step >= std::size (aiSteps))
        {
            outDir.getChildFile ("ai-session.json").replaceWithText (JSON::toString (var (st->log)));
            st->written.add ("ai-session.json");
            self->setMixerShown (false);
            done (st->ok, st->written);
            return;
        }
        const auto& step = aiSteps[st->step++];
        const String human (step.human);

        DynamicObject::Ptr entry = new DynamicObject();
        entry->setProperty ("frame", step.frame);

        if (human == "guitar")
        {
            // The person records their part: the take lands on Guitar at bar 5, as a recording would.
            const auto wav = work.getChildFile ("Guitar take.wav");
            if (auto r = demo::writeGuitarTake (wav, self->edit.tempo); r.failed())
                st->ok = false;
            int guitarIndex = -1;
            for (size_t i = 0; i < self->edit.tracks.size(); ++i)
                if (self->edit.tracks[i]->name == "Guitar")
                    guitarIndex = (int) i;
            self->arrangement.importFiles ({ wav }, guitarIndex, 4.0 * self->edit.beatsPerBar(), {}, false);
            entry->setProperty ("person", "Recorded a guitar take over bars 5 to 8");
        }
        else if (human == "learn")
        {
            // The person presses Learn on Mastering, plays the song through, and presses Learn again.
            devices::Device* mastering = nullptr;
            for (auto& slot : self->edit.master->plugins)
                if (auto* d = dynamic_cast<devices::Device*> (slot->instance.get()); d != nullptr && slot->getName() == "Mastering")
                    mastering = d;
            if (mastering == nullptr)
            {
                st->ok = false;
                std::cerr << step.frame << ": no Mastering to learn with" << std::endl;
            }
            else
            {
                mastering->action();
                Engine::ExportSettings s;
                s.mix = true;
                s.stems = false;
                s.startBeat = 0.0;
                s.endBeat = self->edit.getEndBeat();
                s.tailSeconds = 2.0;
                auto playThrough = [&]
                {
                    return self->engine.renderOffline (s, [] (double) { return true; },
                                                       [] (const std::vector<Engine::RenderTap>&, int64) { return Result::ok(); },
                                                       [] (int, const AudioBuffer<float>&, int, int, int64) {});
                };
                auto r = playThrough();
                // Learn again: Mastering takes it at its next block, so play a moment more.
                mastering->action();
                s.endBeat = 1.0;
                s.tailSeconds = 0.0;
                if (r.wasOk())
                    r = playThrough();
                if (r.failed())
                {
                    st->ok = false;
                    std::cerr << step.frame << ": couldn't play it through for Learn: " << r.getErrorMessage() << std::endl;
                }
            }
            entry->setProperty ("person", "Pressed Learn on Mastering and played the song through");
        }

        const auto script = JSON::parse (String (step.calls));
        Calls calls = std::make_shared<Array<var>>();
        if (script.getArray() == nullptr || script.getArray()->isEmpty())
        {
            st->ok = false;
            std::cerr << step.frame << ": its calls aren't readable JSON" << std::endl;
        }
        Calls todo = std::make_shared<Array<var>> (script.getArray() != nullptr ? *script.getArray() : Array<var>());

        // After the calls: show it the way someone watching would see it, then draw it.
        auto show = [self, st, outDir, step, entry, calls]
        {
            entry->setProperty ("calls", *calls);
            st->log.add (var (entry.get()));

            self->setMixerShown (String (step.view) == "mixer");
            const String select (step.select);
            if (select.isNotEmpty())
                if (auto track = st->tools.findTrack (select))
                {
                    self->ctx.selectTrack (track->id);
                    self->showDetail (false);
                }
            if (select.isEmpty())
            {
                self->detailShown = false;
                self->resized();
            }
            self->refreshAll();

            Timer::callAfterDelay (900, [self, st, outDir, step]
            {
                if (self == nullptr)
                    return;
                if (saveShot (*self, outDir.getChildFile (step.frame)))
                    st->written.add (step.frame);
                else
                    st->ok = false;

                // The device's own panel, as Open shows it in its window.
                if (String (step.panel).isNotEmpty())
                {
                    bool drawn = false;
                    if (auto track = st->tools.findTrack (String (step.select)))
                        for (auto& slot : track->plugins)
                            if (slot->instance != nullptr && slot->getName() == step.panel)
                                if (std::unique_ptr<AudioProcessorEditor> editor (slot->instance->createEditor()); editor != nullptr)
                                {
                                    const auto name = String (step.frame).upToLastOccurrenceOf (".", false, false) + "-panel.jpg";
                                    if (saveShot (*editor, outDir.getChildFile (name)))
                                    {
                                        st->written.add (name);
                                        drawn = true;
                                    }
                                    break;
                                }
                    if (! drawn)
                    {
                        st->ok = false;
                        std::cerr << step.frame << ": couldn't draw " << step.panel << "'s panel" << std::endl;
                    }
                }
                st->next();
            });
        };

        // The calls, one after another.
        auto runNext = std::make_shared<std::function<void()>>();
        *runNext = [self, st, step, todo, calls, callTool, show, runNext]
        {
            if (self == nullptr)
                return;
            if (todo->isEmpty())
            {
                auto finish = show;
                MessageManager::callAsync ([runNext] { *runNext = nullptr; });   // it holds itself: let it go, once it's finished
                finish();
                return;
            }
            const auto c = todo->removeAndReturn (0);
            callTool (c, [self, st, step, c, calls, runNext] (var result, String status)
            {
                if (self == nullptr)
                    return;
                if (status.isNotEmpty())
                    self->setStatus (status);   // as the connection shows it
                const bool failed = (bool) result.getProperty ("isError", false);
                String text;
                if (auto* content = result["content"].getArray(); content != nullptr && ! content->isEmpty())
                    text = (*content)[0]["text"].toString();
                if (failed)
                {
                    st->ok = false;
                    std::cerr << step.frame << ": " << c["tool"].toString() << " failed: " << text << std::endl;
                }
                DynamicObject::Ptr call = new DynamicObject();
                call->setProperty ("tool", c["tool"]);
                call->setProperty ("args", c["args"]);
                call->setProperty ("status", status);
                call->setProperty ("result", text.substring (0, 6000));
                if (failed)
                    call->setProperty ("error", true);
                calls->add (var (call.get()));
                MessageManager::callAsync ([runNext] { if (*runNext) (*runNext)(); });
            });
        };
        // After Learn, give Mastering a moment to set what it learned (its timer does it).
        Timer::callAfterDelay (human == "learn" ? 600 : 1, [runNext] { if (*runNext) (*runNext)(); });
    };
    st->next();
}
} // namespace lathe
