#pragma once

#include "Arrangement.h"
#include "CloudUI.h"
#include "DeviceChain.h"
#include "Dialogs.h"
#include "Mixer.h"
#include "LaunchView.h"
#include "LoopView.h"
#include "Notes.h"
#include "PianoRoll.h"
#include "DrumSequencer.h"
#include "PluginBrowser.h"
#include "TransportBar.h"
#include "UpdateNotice.h"
#include "GettingStartedCard.h"
#include "../Control/UserMaps.h"
#include "MissingWindow.h"

namespace lathe
{
class MainComponent : public Component,
                      public MenuBarModel,
                      public DragAndDropContainer,   // clips between slots and views
                      private ChangeListener,
                      private Timer
{
public:
    /** forScreenshots: Lathe --screenshots. No audio device, no plug-in scan, no network;
        runScreenshots() then draws the demo song's windows to files and quits. */
    explicit MainComponent (PropertiesFile& settings, bool forScreenshots = false);
    ~MainComponent() override;

    /** Opens a file from the command line, the last project, or the default template. */
    void startup (const String& commandLine);

    /** Writes the demo song's screenshots (arrange, notes, mixer, history .jpg) into outDir,
        then quits Lathe (exit code 0, or 1 if something failed). */
    void runScreenshots (const File& outDir);
    /** The AI assistant demo's pictures (ai-1.jpg ... and ai-session.json), after the others. */
    void runAssistantShots (const File& outDir, const File& work, std::function<void (bool, StringArray)> done);
    /** The pictures for the site's DAW page (daw-*.jpg): the piano roll with a loop, Lathe's
        own devices, Compare and Undo History, from Night Drive with some built-ins added. */
    void runDawShots (const File& outDir, const File& work, const File& song, std::function<void (bool, StringArray)> done);
    /** The pictures in the user guide (getlathe.app/docs): parts of the window, a group with its bus,
        the channel EQ, the plug-in browser, the export dialog, and every built-in device, as docs-*.jpg. */
    void runDocShots (const File& outDir, const File& song, std::function<void (bool, StringArray)> done);

    void newProject (const File& templateFile, bool blank = false);   // blank: no tracks at all
    void openProject (const File&);
    /** Writes "Welcome to Lathe" to the projects folder (if it isn't there) and opens it. */
    void openWelcomeSong();
    void save (std::function<void (bool)> done = {});
    void saveAs (std::function<void (bool)> done = {});
    /** Save As to this file without asking: Name/Name.lathe in its own folder, audio copied in. */
    /** Saves into chosen's own folder, copying the project's audio there first. In the background
        (a progress bar with Cancel) unless `inBackground` is false; `done` gets whether it saved. */
    void saveTo (const File& chosen, std::function<void (bool)> done = {}, bool inBackground = true);
    /** Lets the AI assistant's tools make, open and save projects. */
    void connectAssistantToProjects();
    void saveAsTemplate();
    /** Runs `proceed` once unsaved changes are saved or discarded (not if the user cancels). */
    void confirmDiscard (std::function<void()> proceed);
    /** Quitting: warns if the cloud is still uploading or downloading, then confirmDiscard. */
    void confirmQuit (std::function<void()> proceed);

    // MenuBarModel
    StringArray getMenuBarNames() override;
    PopupMenu getMenuForIndex (int index, const String& name) override;
    void menuItemSelected (int itemId, int topLevelMenuIndex) override;

    bool keyPressed (const KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;
    /** Cmd/Ctrl+S, Shift+S, O, N and Shift+E pressed in another of Lathe's windows (a plug-in's);
        undo and redo too in the window of one of Lathe's own devices. */
    bool fileShortcutFromAnotherWindow (const KeyPress&);
    void resized() override;
    void paint (Graphics&) override;

private:
    class Divider;

    void changeListenerCallback (ChangeBroadcaster*) override;
    void timerCallback() override;

    void refreshAll();
    void updateTitle();
    void setStatus (const String&);
    /** Shows the mixer, or goes back to the song (the arrangement or the session, whichever was last). */
    /** Cmd/Ctrl+R: renames the clip, track, group or scene that was clicked last. */
    void renameSelected();
    void setMixerShown (bool);
    void startLooperShot();
    /** The view under the mixer. */
    MainView songView() const   { return loopShown ? MainView::loops : sessionShown ? MainView::session : MainView::arrange; }
    void showView (MainView);
    void dragOperationEnded (const DragAndDropTarget::SourceDetails&) override;
    void showDetail (bool pianoRoll, bool takeKeys = true);
    /** Opens a MIDI clip in the piano roll or the Drum Sequencer. */
    void openNoteEditor (int trackId, int clipId, NoteView, bool takeKeys = true);
    /** With a clip's notes open, picking another MIDI clip shows its notes instead. */
    void followPickedClip();
    std::pair<int, int> lastPicked { -1, -1 };
    /** The Drum Sampler's way back: its track's drum part in the Drum Sequencer, at a pad. */
    void showPadInSequencer (devices::DrumSampler&, int pad);
    void loadProjectFile (const File& file, const File& readFrom);   // all at once: the assistant and screenshots wait for it
    /** The same, but the plug-ins load one at a time between events, with a progress window and
        Cancel (the open song stays until they're all loaded). `then` runs once it has opened. */
    void loadProjectFile (const File& file, const File& readFrom, std::function<void()> then);
    bool readProject (const File& readFrom, var& data);
    void matchProjectRate (const var& data);
    void finishLoading (const File& file, const var& data, const Edit::PluginFactory&, StringArray& missing);
    class ProjectOpener;
    std::unique_ptr<ProjectOpener> opener;   // while a project's plug-ins load
    bool stillOpening();
    Edit::PluginFactory makePluginFactory (StringArray& missing);
    void reloadMissingPlugins();
    String crashedPluginNote;   // a plug-in that crashed Lathe while loading, moved out (Engine::loadGuardFile)
    void ensureBuiltInTemplates();
    Array<File> templateFiles();
    void deleteTemplate (const File&);
    void importAudio();
    void importMidi();
    void importFolder();                       // File > Import Folder as New Project
    void newProjectFromFolder (const File& folder);
    void openPluginBrowser();
    void openPatcher();
    void writeAutosave();   // if there's anything to
    void autosaveNow();
    File newestAutosaveFor (const File& project) const;   // beside it, or the safety copy (Edit::isAway)
    /** Notices the song's disk or folder going away and coming back: the bar, its audio, and where
        its changes are autosaved. */
    void checkAway();
    File awaySong;   // the song, while it's away
    void recoverSafetyCopy (const File& song, const File& copy, std::function<void()> otherwise);
    /** Lathe closed unexpectedly with a song open that was never saved: offers to bring it back.
        `otherwise` goes on starting up when there's none, or it isn't wanted now. */
    void recoverUnsavedSong (std::function<void()> otherwise);
    void openLastOrNew();
    /** After a crash in the middle of a recording: puts the takes in the note into the song. */
    bool recoverTakes (const File& note, bool audioOnly = false);   // whether there were any
    File autosaveFileFor (const File& project) const   { return Edit::autosaveFileFor (project); }

    PropertiesFile& settings;
    const bool forScreenshots;
    PluginHost host;
    AudioPool pool;
    Edit edit;
    Engine engine;
    AppContext ctx;

    TransportBar transport;
    ArrangementView arrangement;
    LaunchView session;
    LoopView loopView;
    LaunchPanel launchPanel;
    MixerView mixer;
    DeviceChainView devices;
    PianoRoll pianoRoll;
    DrumSequencer drumSequencer;
    std::unique_ptr<PluginBrowserWindow> browserWindow;
    std::unique_ptr<CloudController> cloud;
    std::unique_ptr<UpdateNotice> updateNotice;
    /** Over the arrangement on a song shared so you push only some tracks: which ones. */
    Label pushBanner;
    void showPushBanner();
    /** Under the transport while your changes are set aside to listen to a newer revision. */
    struct SetAsideBar : public Component
    {
        SetAsideBar();
        void resized() override;
        void paint (Graphics&) override;
        Label text;
        TextButton putBack { "Put My Changes Back" }, forget { "Forget Them..." };
    } setAsideBar;
    void showSetAsideBar();
    /** Under the transport when the song that was opened has audio files or plug-ins that aren't on
        this computer: what, and a way to put it right. */
    struct MissingBar : public Component
    {
        MissingBar();
        void resized() override;
        void paint (Graphics&) override;
        Label text;
        TextButton show { "Show..." }, close { "Hide" };
    } missingBar, awayBar;   // awayBar: the song's own disk or folder is gone
    missing::List missingNow;
    bool missingHidden = false;   // Hide, until another song is opened
    /** Looks for what's missing again. `opened`: another song has just been opened. */
    void refreshMissing (bool opened = false);
    /** Under the transport while an AI app is working in the session: what it did last, and Pause
        (Continue while paused). Paused, the assistant is turned away at its next step. */
    struct AssistantBar : public Component
    {
        AssistantBar();
        void resized() override;
        void paint (Graphics&) override;
        Label text;
        TextButton pause { "Pause" };
        bool paused = false;
    } assistantBar;
    void showAssistantBar();
    std::unique_ptr<NotesController> notes;
    std::unique_ptr<Compare> compare;                  // View > Compare's versions
    std::unique_ptr<control::UserMaps> userMaps;          // your own controller maps (Documents/Lathe/Controllers)
    std::unique_ptr<control::ControlSurfaces> surfaces;   // APC mini mk2, APC Key 25 mk2, Launchpad Pro MK3 (docs/controllers.md)
    std::shared_ptr<assistant::Service> aiAssistant;   // AI assistant (MCP) connection
    std::unique_ptr<LearnOverlay> learnOverlay;        // over everything while a controller is being mapped
    std::unique_ptr<Divider> divider;
    Label statusLeft, statusRight;
    TooltipWindow tooltips { this, 600 };
    /** Help > Getting Started: the checklist in the corner, and Show Me's ring around a control. */
    GettingStartedCard gettingStarted { settings };
    Spotlight spotlight;
    Rectangle<int> songArea;   // where the arrangement or mixer is (the card sits in its corner)
    void placeGettingStarted();
    void showMeStep (const String& stepId);
    /** Points the Show Me ring at a control anywhere in the window. */
    void pointAt (Component&);

    RecentlyOpenedFilesList recentFiles;
    // The files behind the File menu's items, as they were when the menu was built. The Mac
    // keeps its menu bar between rebuilds, so a click must open what that item showed, not
    // whatever is at that position in the list now.
    Array<File> recentMenuFiles, templateMenuFiles;
    std::unique_ptr<FileChooser> chooser;

    // pianoRollShown: a clip's notes are open (in the Drum Sequencer when drumsShown).
    // loopShown: the song's view is the Looper. sessionShown: the song's view is the Launch view (the mixer can be over it).
    bool mixerShown = false, sessionShown = false, loopShown = false, pianoRollShown = false, drumsShown = false, detailShown = true;
    int detailHeight = 190;
    int dragHover = 0;   // timer ticks a clip drag has been held over a view's button
    uint32 statusTime = 0;
    // The welcome song's "Press Space to play it": it comes back when another message times out,
    // until the song has played or another project is open (it's easy to miss behind the
    // first-launch question).
    String welcomeHint;
    String suggestedName;   // Save As's name for a project that's never been saved (the stems' folder)
    File welcomeSongFile;
    int ticks = 0;
    int64 lastAutosave = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
} // namespace lathe
