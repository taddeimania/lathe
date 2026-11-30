#include "GettingStarted.h"

namespace lathe::gettingstarted
{
namespace
{
constexpr const char* kShown = "gettingStarted";            // "1" shown, "0" closed, missing: never asked
constexpr const char* kCollapsed = "gettingStartedCollapsed";
constexpr const char* kDone = "gettingStartedDone";         // "played,recorded"

CriticalSection& lock()
{
    static CriticalSection l;
    return l;
}

StringArray doneList (PropertiesFile& s)
{
    return StringArray::fromTokens (s.getValue (kDone), ",", {});
}

void changed()
{
    // Ticks come from the audio device's thread or a worker too: tell the card on the message thread.
    if (MessageManager::getInstanceWithoutCreating() != nullptr)
        changes().sendChangeMessage();
}
} // namespace

const std::vector<Step>& steps()
{
    static const std::vector<Step> s {
        { "played",    "Play the welcome song",      "Press Space, or the play button at the top.", false },
        { "interface", "Hook up your audio interface", "Pick your interface and its inputs in Audio / MIDI Settings.", false },
        { "recorded",  "Record a take",              "Select a track and press R (or the record button). Press R again to stop.", false },
        { "exported",  "Export a mix",               "File > Export Audio writes the song to a WAV, MP3 or FLAC.", false },
        { "shared",    "Share a song with a bandmate", "Optional: push it to Lathe Cloud, and your bandmates can pull it into the same song.", true },
    };
    return s;
}

const Step* find (const String& id)
{
    for (auto& s : steps())
        if (id == s.id)
            return &s;
    return nullptr;
}

bool isDone (PropertiesFile& s, const String& id)
{
    const ScopedLock sl (lock());
    return doneList (s).contains (id);
}

void tick (PropertiesFile& s, const String& id)
{
    if (find (id) == nullptr)
        return;
    {
        const ScopedLock sl (lock());
        auto done = doneList (s);
        if (done.contains (id))
            return;
        done.add (id);
        s.setValue (kDone, done.joinIntoString (","));
    }
    changed();
}

int doneCount (PropertiesFile& s)
{
    int n = 0;
    for (auto& st : steps())
        n += isDone (s, st.id) ? 1 : 0;
    return n;
}

int requiredCount()
{
    int n = 0;
    for (auto& st : steps())
        n += st.optional ? 0 : 1;
    return n;
}

bool isFinished (PropertiesFile& s)
{
    for (auto& st : steps())
        if (! st.optional && ! isDone (s, st.id))
            return false;
    return true;
}

const Step* next (PropertiesFile& s)
{
    for (auto& st : steps())
        if (! isDone (s, st.id))
            return &st;
    return nullptr;
}

bool isShown (PropertiesFile& s)            { return s.getValue (kShown) == "1"; }
void show (PropertiesFile& s)               { s.setValue (kShown, "1"); s.setValue (kCollapsed, false); changed(); }
void hide (PropertiesFile& s)               { s.setValue (kShown, "0"); changed(); }
bool isCollapsed (PropertiesFile& s)        { return s.getBoolValue (kCollapsed, false); }
void setCollapsed (PropertiesFile& s, bool c) { s.setValue (kCollapsed, c); changed(); }

void markNewInstall (PropertiesFile& s)
{
    if (! s.containsKey (kShown))
        s.setValue (kShown, "1");
}

ChangeBroadcaster& changes()
{
    static ChangeBroadcaster b;
    return b;
}

var status (PropertiesFile& s)
{
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("shown", isShown (s));
    o->setProperty ("done", doneCount (s));
    o->setProperty ("of", (int) steps().size());
    o->setProperty ("finished", isFinished (s));
    Array<var> list;
    for (auto& st : steps())
    {
        DynamicObject::Ptr step = new DynamicObject();
        step->setProperty ("id", String (st.id));
        step->setProperty ("title", String (st.title));
        step->setProperty ("how", String (st.detail));
        step->setProperty ("done", isDone (s, st.id));
        if (st.optional)
            step->setProperty ("optional", true);
        list.add (var (step.get()));
    }
    o->setProperty ("steps", list);
    if (auto* n = next (s))
        o->setProperty ("next", String (n->id));
    return var (o.get());
}
} // namespace lathe::gettingstarted
