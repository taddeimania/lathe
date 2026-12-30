#include "MissingWindow.h"
#include "Theme.h"

namespace lathe
{
Component::SafePointer<MissingWindow> MissingWindow::current;

namespace
{
/** Looks for the files, and copies what it finds into the song's Audio folder unless it's already
    in the song's folder, off the message thread, with a progress window and Cancel. */
class FindThread : public ThreadWithProgressWindow
{
public:
    struct Result
    {
        std::map<String, File> found;   // as Engine::useFoundFiles takes them
        StringArray unsure, errors;
        bool cancelled = false;
    };
    using Done = std::function<void (Result)>;

    /** `picked`: the file somebody chose for `wanted`'s first; the rest are looked for beside it. */
    FindThread (AppContext& c, std::vector<missing::AudioFile> w, File where, File pickedFile, Done d)
        : ThreadWithProgressWindow ("Looking for missing files...", true, true, 10000, "Cancel"),
          pool (c.pool), wanted (std::move (w)), folder (std::move (where)), picked (std::move (pickedFile)),
          songFolder (c.edit.workDir), audioDir (c.edit.getAudioDir()), sampleRate (c.edit.sampleRate), done (std::move (d)) {}

    void run() override
    {
        setProgress (-1.0);
        setStatusMessage ("In " + folder.getFileName());
        std::map<String, File> sources;
        auto rest = wanted;
        if (picked != File() && ! rest.empty())
        {
            sources[rest.front().file.getFullPathName()] = picked;
            rest.erase (rest.begin());
        }
        const auto search = missing::search (rest, folder, [this] { return ! threadShouldExit(); }, picked == File());
        if (threadShouldExit())
            return;
        if (picked == File())
            result.unsure = search.unsure;
        sources.insert (search.found.begin(), search.found.end());

        int i = 0;
        for (auto& [path, source] : sources)
        {
            if (missing::playsInPlace (source, songFolder, sampleRate))
                result.found[path] = source;
            else
            {
                setStatusMessage ("Copying " + source.getFileName() + " (" + String (i + 1) + " of " + String ((int) sources.size()) + ")");
                String error;
                const auto copy = pool.importFile (source, audioDir, sampleRate, error, [&] (double p)
                {
                    setProgress ((i + p) / (double) sources.size());
                    return ! threadShouldExit();
                });
                if (copy.existsAsFile())
                {
                    copies.push_back (copy);
                    result.found[path] = copy;
                }
                else if (threadShouldExit())
                    return;
                else
                    result.errors.add (error);
            }
            ++i;
        }
    }

    void threadComplete (bool cancelled) override
    {
        result.cancelled = cancelled;
        if (cancelled)
            for (auto& f : copies)
                f.deleteFile();   // nothing plays them
        done (std::move (result));
        MessageManager::callAsync ([this] { delete this; });
    }

private:
    AudioPool& pool;
    std::vector<missing::AudioFile> wanted;
    File folder, picked, songFolder, audioDir;
    double sampleRate;
    Done done;
    std::vector<File> copies;
    Result result;
};
} // namespace

//==============================================================================
class MissingWindow::Content : public Component, private ListBoxModel
{
public:
    Content (AppContext& c, const missing::List& l, std::function<void()> ch) : ctx (c), gone (l), changed (std::move (ch))
    {
        hint.setText ("The song expects these, but they aren't on this computer. Files you find are copied into the song's folder.",
                      dontSendNotification);
        hint.setColour (Label::textColourId, theme::textDim);
        hint.setFont (theme::font (12.5f));
        hint.setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (hint);

        list.setModel (this);
        list.setRowHeight (46);
        list.setColour (ListBox::backgroundColourId, theme::lane);
        list.setColour (ListBox::outlineColourId, theme::border);
        list.setOutlineThickness (1);
        addAndMakeVisible (list);

        news.setFont (theme::font (12.5f));
        news.setMinimumHorizontalScale (1.0f);
        news.setColour (Label::textColourId, theme::text);
        news.setJustificationType (Justification::topLeft);
        addAndMakeVisible (news);

        search.setTooltip ("Looks for every missing audio file in a folder and the folders in it");
        search.onClick = [this] { searchFolder(); };
        addAndMakeVisible (search);
        scan.setTooltip ("After you've installed a plug-in: Lathe looks for new ones and loads it into the song");
        scan.onClick = [this]
        {
            ctx.host.startScan (false);
            news.setText ("Scanning. Plug-ins that turn up load into the song when it's done.", dontSendNotification);
        };
        addAndMakeVisible (scan);
        setSize (600, 420);
        setList (l);
    }

    void setList (const missing::List& l)
    {
        gone = l;
        list.updateContent();
        list.repaint();
        search.setEnabled (! gone.audio.empty());
        scan.setEnabled (! gone.plugins.empty());
    }

    void paint (Graphics& g) override   { g.fillAll (theme::panel); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 10);
        hint.setBounds (r.removeFromTop (34));
        r.removeFromTop (6);
        auto buttons = r.removeFromBottom (28);
        search.setBounds (buttons.removeFromLeft (170));
        buttons.removeFromLeft (8);
        scan.setBounds (buttons.removeFromLeft (170));
        r.removeFromBottom (8);
        news.setBounds (r.removeFromBottom (36));
        r.removeFromBottom (6);
        list.setBounds (r);
    }

private:
    AppContext& ctx;
    missing::List gone;
    std::function<void()> changed;
    Label hint, news;
    ListBox list;
    TextButton search { "Search a Folder..." }, scan { "Scan for Plug-ins" };
    std::unique_ptr<FileChooser> chooser;

    int getNumRows() override   { return gone.empty() ? 1 : (int) (gone.audio.size() + gone.plugins.size()); }

    void paintListBoxItem (int row, Graphics& g, int w, int h, bool) override
    {
        g.fillAll (row % 2 == 0 ? theme::lane : theme::laneAlt);
        auto area = Rectangle<int> (0, 0, w, h).reduced (12, 5);
        if (gone.empty())
        {
            g.setColour (theme::text);
            g.setFont (theme::font (13.0f));
            g.drawText ("Nothing is gone.", area, Justification::centredLeft);
            return;
        }
        if (row >= getNumRows())
            return;
        area.removeFromRight (100);

        String title, detail;
        const int files = (int) gone.audio.size();
        if (row < files)
        {
            const auto& a = gone.audio[(size_t) row];
            title = a.file.getFileName();
            const auto folder = a.file.getParentDirectory();
            detail = "Audio on " + a.usedBy.joinIntoString (", ") + ". It was in " + folder.getParentDirectory().getFileName() + "/" + folder.getFileName();
        }
        else
        {
            const auto& p = gone.plugins[(size_t) (row - files)];
            title = p.name;
            StringArray on;
            for (auto& t : p.tracks)
                on.add ("\"" + t + "\"");
            detail = "Plug-in" + (p.maker.isNotEmpty() ? " by " + p.maker : String()) + " (" + p.format + ") on " + on.joinIntoString (", ")
                     + ". Its settings are kept";
        }
        g.setColour (theme::text);
        g.setFont (theme::font (13.5f, true));
        g.drawText (title, area.removeFromTop (area.getHeight() / 2), Justification::centredLeft, true);
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.0f));
        g.drawText (detail, area, Justification::centredLeft, true);
        if (row >= files)
        {
            g.setColour (theme::textDim);
            g.drawText ("Not installed", Rectangle<int> (w - 106, 0, 94, h), Justification::centredRight, false);
        }
    }

    /** The Locate button over an audio file's row. */
    struct RowButton : public Component
    {
        RowButton()                 { setInterceptsMouseClicks (false, true); addAndMakeVisible (locate); }
        void resized() override     { locate.setBounds (getWidth() - 98, (getHeight() - 26) / 2, 86, 26); }
        TextButton locate { "Locate..." };
    };

    Component* refreshComponentForRow (int row, bool, Component* existing) override
    {
        if (row >= (int) gone.audio.size())
        {
            delete existing;
            return nullptr;
        }
        auto* b = dynamic_cast<RowButton*> (existing);
        if (b == nullptr)
        {
            delete existing;
            b = new RowButton();
        }
        b->locate.onClick = [this, file = gone.audio[(size_t) row].file] { locate (file); };
        return b;
    }

    void searchFolder()
    {
        chooser = std::make_unique<FileChooser> ("Search this folder for the missing files", getProjectsDir());
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& fc)
        {
            if (fc.getResult().isDirectory())
                find (gone.audio, fc.getResult(), {});
        });
    }

    void locate (const File& file)
    {
        chooser = std::make_unique<FileChooser> ("Where is " + file.getFileName() + "?", getProjectsDir(), ctx.pool.formats.getWildcardForAllFormats());
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this, file] (const FileChooser& fc)
        {
            const auto picked = fc.getResult();
            if (! picked.existsAsFile())
                return;
            auto wanted = gone.audio;   // the picked one first; the others may be beside it
            const auto it = std::find_if (wanted.begin(), wanted.end(), [&] (const missing::AudioFile& a) { return a.file == file; });
            if (it == wanted.end())
                return;                    // it turned up meanwhile
            std::rotate (wanted.begin(), it, it + 1);
            find (std::move (wanted), picked.getParentDirectory(), picked);
        });
    }

    void find (std::vector<missing::AudioFile> wanted, const File& folder, const File& picked)
    {
        if (wanted.empty())
            return;
        ctx.edit.ensureWorkDir();
        Component::SafePointer<Content> self (this);
        auto* c = &ctx;
        const auto song = ctx.edit.workDir;
        (new FindThread (ctx, std::move (wanted), folder, picked, [self, c, song, folder, tell = changed] (FindThread::Result r)
        {
            if (r.cancelled || c->edit.workDir != song)
            {
                if (self != nullptr)
                    self->news.setText ("Cancelled. Nothing was changed.", dontSendNotification);
                return;
            }
            c->engine.useFoundFiles (r.found);
            if (tell)
                tell();
            if (self == nullptr)
                return;
            const int n = (int) r.found.size();
            String s = n == 0 ? "None of the missing files are in " + folder.getFileName() + "."
                              : "Found " + String (n) + (n == 1 ? " file." : " files.")
                                    + (c->edit.dirty ? " Save the song to keep the change." : "");
            if (! r.unsure.isEmpty())
                s << " Not sure about " << r.unsure.joinIntoString (", ") << ": there are different files with that name, or it's too short. Use Locate.";
            if (! r.errors.isEmpty())
                s << " " << r.errors.joinIntoString (". ") << ".";
            self->news.setText (s, dontSendNotification);
        }))->launchThread();
    }
};

//==============================================================================
MissingWindow::MissingWindow (AppContext& ctx, const missing::List& l, std::function<void()> changed)
    : DocumentWindow ("Missing Files and Plug-ins", theme::panel, DocumentWindow::closeButton)
{
    setUsingNativeTitleBar (true);
    setContentOwned (new Content (ctx, l, std::move (changed)), true);
    setResizable (true, false);
    setResizeLimits (460, 300, 1200, 1000);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
}

void MissingWindow::closeButtonPressed()   { delete this; }

void MissingWindow::show (AppContext& ctx, const missing::List& l, std::function<void()> changed)
{
    if (current == nullptr)
        current = new MissingWindow (ctx, l, std::move (changed));
    else
        update (l);
    current->toFront (true);
}

void MissingWindow::update (const missing::List& l)
{
    if (current != nullptr)
        if (auto* c = dynamic_cast<Content*> (current->getContentComponent()))
            c->setList (l);
}

void MissingWindow::closeIfOpen()   { delete current.getComponent(); }

std::unique_ptr<Component> MissingWindow::makeContent (AppContext& ctx, const missing::List& l, std::function<void()> changed)
{
    return std::make_unique<Content> (ctx, l, std::move (changed));
}
} // namespace lathe
