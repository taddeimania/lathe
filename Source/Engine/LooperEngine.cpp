#include "LooperEngine.h"
#include "TakeNote.h"
#include "../Devices/LoopEffects.h"

// The looper's side of the engine on the message thread (docs/looper-engine.md): what the button sends, and
// what the rings have recorded, undone and cleared going into the song.

namespace lathe
{
using namespace loops;

//==============================================================================
Engine::LoopRing* Engine::ringFor (const std::shared_ptr<Track>& t, double rate)
{
    bool loopsIn = false;
    if (t->isAudio())
        for (auto& [uid, c] : t->slots)
            loopsIn = loopsIn || c.isLoop();
    const bool listens = t->isAudio() && t->looper, wanted = listens || loopsIn;

    LoopRing* found = nullptr;
    for (auto& r : loopRings)
        if (! r->retired && r->track == t)
        {
            if (wanted && r->ring->listens == listens && exactlyEqual (r->ring->rate, rate))
                found = r.get();
            else
                r->retired = true;
        }
    if (found != nullptr || ! wanted)
        return found;

    auto made = std::make_unique<LoopRing>();
    made->track = t;
    made->ring = std::make_shared<Ring> (rate, listens);
    loopRings.push_back (std::move (made));
    found = loopRings.back().get();
    if (listens)
        supplyLoops();
    return found;
}

void Engine::retireRings()
{
    for (auto& r : loopRings)
        if (edit == nullptr || graph == nullptr || edit->findTrack (r->track->id) != r->track)
            r->retired = true;
}

/** Recordings and memory, ready for the next tap. */
bool Engine::supplyLoops()
{
    bool any = false;
    for (auto& r : loopRings)
    {
        if (r->retired || ! r->ring->listens || edit == nullptr)
            continue;
        any = true;
        const auto folder = edit->getAudioDir();
        const auto name = File::createLegalFileName (r->track->name + " loop");
        for (auto& t : r->takes)
            if (! t->started && ! t->inUse)
                t->setTarget (folder, name);
        for (int missing = 3 - r->ring->getNumSpares(); missing > 0; --missing)
        {
            auto take = std::make_unique<Take> (diskThread, r->ring->rate);
            take->setTarget (folder, name);
            take->room = diskRoomForTests;
            r->ring->addSpare (take.get());
            r->takes.push_back (std::move (take));
        }
    }
    if (loopFeeder != nullptr)
    {
        loopFeeder->wanted = any;
        if (any)
            loopFeeder->feed();
    }
    return any;
}

//==============================================================================
void Engine::loopPress (int trackId, int row, int samplesAgo, double atMs)
{
    SessionCommand c;
    c.type = cmdLoopPress;
    c.trackId = trackId;
    c.row = row;
    c.ms = atMs >= 0.0 ? atMs : Time::getMillisecondCounterHiRes();
    c.ago = samplesAgo;
    pushSessionCommand (c);
}

void Engine::loopRelease (int trackId, int samplesAgo, double atMs)
{
    SessionCommand c;
    c.type = cmdLoopRelease;
    c.trackId = trackId;
    c.ms = atMs >= 0.0 ? atMs : Time::getMillisecondCounterHiRes();
    c.ago = samplesAgo;
    pushSessionCommand (c);
}

void Engine::loopAction (int trackId, Action a, int row)
{
    SessionCommand c;
    c.type = cmdLoopAction;
    c.trackId = trackId;
    c.row = row;
    c.ms = Time::getMillisecondCounterHiRes();
    c.action = a;
    pushSessionCommand (c);
}

Engine::LoopStatus Engine::getLoopStatus (int trackId, bool takeLevel)
{
    LoopStatus s;
    for (auto& r : loopRings)
        if (! r->retired && r->track->id == trackId)
        {
            auto& ring = *r->ring;
            s.state = (State) ring.shownState.load();
            s.row = ring.shownRow;
            s.layers = ring.shownLayers;
            s.undone = ring.shownUndone;
            s.beats = ring.shownBeats;
            s.length = ring.shownLength;
            s.level = takeLevel ? ring.shownLevel.exchange (0.0f) : ring.shownLevel.load();
            s.busy = ring.busy;
        }
    return s;
}

void Engine::pressRingButton (int trackId, RingButton b)
{
    if (b == RingButton::undo || b == RingButton::redo || b == RingButton::stop)
    {
        loopAction (trackId, b == RingButton::undo ? Action::undo : b == RingButton::redo ? Action::redo : Action::stop);
        return;
    }
    const auto st = getLoopStatus (trackId);
    auto t = edit != nullptr ? edit->findTrack (trackId) : nullptr;
    auto* c = t != nullptr && st.row >= 0 ? edit->slotClip (*t, st.row) : nullptr;
    if (st.busy || st.state == State::recording || st.state == State::closing || st.state == State::adding)
    {
        status ("Finish recording first, then change the loop's speed or direction.");
        return;
    }
    if (c == nullptr || ! c->isLoop())
        return;
    const bool half = c->loop.half != (b == RingButton::half), reverse = c->loop.reverse != (b == RingButton::reverse);
    edit->commitUndoStep();
    edit->setLoopSpeed (*c, half, reverse);
    edit->labelNextStep ("Set the loop on \"" + t->name + "\" to " + (half ? "half speed" : "normal speed") + (reverse ? ", backwards" : ", forwards"), false);
    edit->changed();
    edit->commitUndoStep();
}

//==============================================================================
std::shared_ptr<PluginSlot> Engine::loopEffectsOf (const Track& t)
{
    for (auto& p : t.plugins)
        if (p->instance != nullptr && p->description.fileOrIdentifier == String ("lathe:") + devices::loopfx::kId)
            return p;
    return nullptr;
}

std::shared_ptr<PluginSlot> Engine::needLoopEffects (const std::shared_ptr<Track>& t)
{
    if (t == nullptr)
        return nullptr;
    if (auto slot = loopEffectsOf (*t))
        return slot;
    for (auto& info : devices::all())
        if (info.id == devices::loopfx::kId)
        {
            String error;
            auto slot = makeSlot (devices::describe (info), {}, error);
            if (slot->instance == nullptr)
                return nullptr;
            insertPluginAt (*t, -1, slot);
            edit->labelNextStep ("Added Loop Effects to " + t->name, false);
            edit->changed();
            return slot;
        }
    return nullptr;
}

AudioProcessorParameter* Engine::loopKnobParameter (const Track& t, const char* id)
{
    if (auto slot = loopEffectsOf (t))
        for (auto* p : slot->instance->getParameters())
            if (Edit::parameterId (*p) == id)
                return p;
    return nullptr;
}

float Engine::loopKnob (const Track& t, const char* id)
{
    if (auto* p = loopKnobParameter (t, id))
        return p->getValue();
    return String (id) == devices::loopfx::kFilter ? 0.5f : 0.0f;   // (the middle is off)
}

void Engine::setLoopKnob (const std::shared_ptr<Track>& t, const char* id, float value, bool gesture)
{
    auto slot = needLoopEffects (t);
    auto* p = t != nullptr ? loopKnobParameter (*t, id) : nullptr;
    if (slot == nullptr || p == nullptr)
        return;
    const auto target = Edit::parameterTarget (*slot, *p);
    const bool automated = edit->isAutomated (*t, target);
    if (gesture)
        p->beginChangeGesture();
    p->setValueNotifyingHost (jlimit (0.0f, 1.0f, value));
    if (gesture)
        p->endChangeGesture();
    if (automated)
        edit->overrideAutomation (*t, target);
    edit->markDirty();
}

std::shared_ptr<Fold> Engine::foldFor (const File& file, const Window& w, double length, const std::vector<LoopFade>& fades)
{
    const auto dest = foldFileFor (file, w, length, fades);
    auto& fold = loopFolds[dest.getFullPathName()];
    if (fold == nullptr)
    {
        fold = std::make_shared<Fold>();
        fold->file = dest;
        fold->window = foldWindow (length, w.fade);
        if (dest.existsAsFile())
            fold->state = Fold::ready;
        else
        {
            if (loopJobs == nullptr)
                loopJobs = std::make_unique<ThreadPool> (1);
            loopJobs->addJob ([fold, file, w, length, fades]
            {
                const auto r = renderFold (file, w, length, fold->file,
                                           [] { auto* job = ThreadPoolJob::getCurrentThreadPoolJob(); return job != nullptr && job->shouldExit(); }, fades);
                fold->state.store (r.wasOk() ? Fold::ready : Fold::failed, std::memory_order_release);
            });
        }
    }
    return fold;
}

namespace
{
    Window scaled (const Window& w, double by)
    {
        auto at = [by] (int64 x) { return (int64) std::llround ((double) x * by); };
        return { at (w.offset), at (w.start), jmax ((int64) 1, at (w.start + w.length) - at (w.start)), jmax (1, roundToInt (w.fade * by)) };
    }

    /** How long a loop is where a layer was recorded, in samples of its file. */
    double lengthFor (const Clip& c, const LoopLayer& l, double rate)
    {
        const double once = c.loop.isFree() ? (double) c.loop.samples : c.loop.length * 60.0 / l.bpm * rate;
        return l.half ? once * 2.0 : once;
    }
}

std::shared_ptr<LoopPlay> Engine::makeLoop (const Clip& c, double rate, double bpm)
{
    auto loop = std::make_shared<LoopPlay>();
    loop->free = c.loop.isFree();
    loop->half = c.loop.half;
    loop->reverse = c.loop.reverse;
    loop->once = ! c.launch.loop;
    loop->length = jmax (1.0, loop->free ? (double) c.loop.samples : c.loop.length * 60.0 / bpm * rate);
    for (auto& l : c.layers)
    {
        LayerPlay p;
        p.uid = l.uid;
        p.half = l.half;
        p.reverse = l.reverse;
        p.gain = Decibels::decibelsToGain (l.gainDb, -100.0f);
        p.muted = l.muted;
        p.undone = l.undone;
        p.rtGain = l.muted || l.undone ? 0.0f : p.gain;
        p.window = { l.offset, l.start, l.length, l.fade };
        p.length = loop->length * (l.half ? 2.0 : 1.0);
        File file = l.file;
        const double was = l.bpm > 0.0 || loop->free ? lengthFor (c, l, rate) : p.length;
        p.leaves = loopfade::leftAfter (l.fades, (double) l.length / was);
        const bool sinks = loopfade::any (l.fades) && (double) (p.window.last() - p.window.first()) > was;
        if ((sinks || p.window.passes (was) > kFoldPasses) && file.existsAsFile())
        {
            p.fold = foldFor (file, p.window, was, l.fades);
            p.waiting = p.fold->state.load (std::memory_order_acquire) != Fold::ready;
            if (p.waiting)
                loopFoldsWaiting = loopFoldsWaiting || p.fold->state.load() == Fold::working;
            else
            {
                file = p.fold->file;
                p.window = p.fold->window;
            }
        }
        if (! p.waiting)
        {
            const double ratio = jlimit (1.0 / 16.0, 16.0, p.length / was);
            p.stretched = pool.getStretches().get (file, std::abs (ratio - 1.0) < 1.0e-9 ? 1.0 : ratio, c.pitchShift());
            p.source = pool.get (file);
            if (p.stretched != nullptr)
                p.window = scaled (p.window, ratio);
        }
        loop->layers.push_back (std::move (p));
    }
    float left = 1.0f;
    for (auto i = loop->layers.size(); i-- > 0;)
    {
        auto& p = loop->layers[i];
        p.rtGain *= left;
        if (! p.undone)
            left *= p.leaves;
    }
    return loop;
}

//==============================================================================
bool Engine::applyLoopEvent (LoopRing& r, const Event& e)
{
    if (edit == nullptr || edit->findTrack (r.track->id) != r.track)
        return false;
    auto& t = *r.track;
    String uid;
    int row = -1;
    for (size_t i = 0; i < edit->scenes.size(); ++i)
        if (edit->scenes[i].uid.hashCode64() == e.scene)
        {
            uid = edit->scenes[i].uid;
            row = (int) i;
        }
    if (row < 0)
        return false;
    auto* clip = edit->slotClip (t, row);
    const auto name = "\"" + t.name + "\"";

    LoopLayer layer;
    if (e.type == Event::recorded || e.type == Event::layerAdded)
    {
        // If the disk filled up or went away, there's as much of it as got written.
        const auto there = jmin (e.window.length, e.take->getWritten() - e.window.offset);
        if (there <= 0)
            return false;
        layer.uid = e.uid;
        layer.file = e.take->getFile();
        layer.offset = e.window.offset;
        layer.start = e.window.start;
        layer.length = there;
        layer.fade = e.window.fade;
        layer.half = e.half;
        layer.reverse = e.reverse;
        layer.bpm = e.free ? 0.0 : e.bpm;
        layer.pass = e.pass;
        if (loopfade::any (e.take->fades))
            layer.fades = e.take->fades;
    }

    String what;
    switch (e.type)
    {
        case Event::recorded:
        {
            if (clip != nullptr)
                return false;   // something was put there meanwhile
            edit->commitUndoStep();
            Clip c;
            c.kind = ClipKind::audio;
            c.name = layer.file.getFileNameWithoutExtension();
            c.launch.loop = ! e.once;
            c.loop.samples = e.free ? jmax ((int64) 1, (int64) std::llround (e.length)) : 0;
            c.loop.length = e.free ? 0.0 : e.beats;
            c.loop.bars = e.bars;
            c.loop.beatsInBar = e.beatsInBar;
            c.layers.push_back (std::move (layer));
            edit->updateLoopClip (c);
            if (! edit->setSlotClip (t, row, c))
                return false;
            what = "Recorded a loop on " + name;
            break;
        }
        case Event::layerAdded:
            if (clip == nullptr || ! clip->isLoop())
                return false;
            edit->commitUndoStep();
            clip->layers.erase (std::remove_if (clip->layers.begin(), clip->layers.end(), [] (const LoopLayer& l) { return l.undone; }), clip->layers.end());
            if (clip->loop.isFree())
                layer.bpm = 0.0;
            clip->layers.push_back (std::move (layer));
            what = "Added a layer on " + name;
            break;
        case Event::undid:
        case Event::redid:
        {
            if (clip == nullptr)
                return false;
            auto it = std::find_if (clip->layers.begin(), clip->layers.end(), [&] (const LoopLayer& l) { return l.uid == e.uid; });
            if (it == clip->layers.end() || it->undone == (e.type == Event::undid))
                return false;
            edit->commitUndoStep();
            it->undone = e.type == Event::undid;
            what = (it->undone ? "Undid a layer on " : "Brought back a layer on ") + name;
            break;
        }
        case Event::cleared:
            if (clip == nullptr)
                return false;
            edit->commitUndoStep();
            t.slots.erase (uid);
            what = "Cleared the loop on " + name;
            break;
        default:
            return false;
    }
    edit->labelNextStep (what, false);
    edit->changed();
    edit->commitUndoStep();
    return true;
}

int Engine::serviceLoops()
{
    serviceFold();
    if (keepSince != 0)
        keepScene (keepName);
    if (loopRings.empty())
    {
        checkWaitingTempo();
        return 0;
    }
    retireRings();
    int made = 0;
    bool caughtUp = false, recorded = false;
    for (auto& r : loopRings)
    {
        auto& ring = *r->ring;
        // In order; one whose file isn't closed yet holds up the ones after it.
        while (ring.events.getNumReady() > 0)
        {
            Event e;
            {
                int a = 0, na = 0, b = 0, nb = 0;
                ring.events.prepareToRead (1, a, na, b, nb);
                e = ring.eventQueue[(size_t) (na > 0 ? a : b)];
            }
            if (e.take != nullptr && ! e.take->isWritten())
                break;
            ring.events.finishedRead (1);
            r->applied = e.seq;
            if (e.take != nullptr)
                r->doneUid = jmax (r->doneUid, e.uid);
            caughtUp = true;
            const bool failed = e.take != nullptr && e.take->hasFailed();
            const bool done = e.type != Event::nothingHeard && applyLoopEvent (*r, e);
            if (done)
            {
                ++made;
                recorded = recorded || e.take != nullptr;
            }
            else if (e.take != nullptr)
                e.take->discard();   // it didn't go into the song
            if (e.type == Event::nothingHeard)
                status ("Nothing was heard on \"" + r->track->name + "\", so there's no loop. Check its input.");
            if (failed && onRecordingProblem)
            {
                takeWaitsOnDisk = edit != nullptr && edit->isAway();
                onRecordingProblem ("There's no more room on the disk, or it's gone, so a loop on \"" + r->track->name + "\" couldn't be saved whole.", done);
            }
        }

        if (ring.noRoom.exchange (false))
            status ("The looper wasn't ready to record. Try again.");
        if (ring.tempoChanges.exchange (false))
            status ("This song's tempo changes, so loops can't go by its bars. Set the loop to Free to record one.");
        if (ring.outOfMemory.exchange (false))
            status ("The looper ran out of memory for a moment: a piece of the loop is silent until it has been saved.");
    }
    if (loopFoldsWaiting)
    {
        bool working = false;
        for (auto& [path, fold] : loopFolds)
            working = working || fold->state.load (std::memory_order_acquire) == Fold::working;
        if (! working)
        {
            loopFoldsWaiting = false;
            caughtUp = true;
        }
    }
    if (caughtUp)
        rebuild();   // the rings hand over what the song has now

    // Recordings nobody needs: dropped, or in the song with their memory no longer played.
    for (auto& r : loopRings)
        r->takes.erase (std::remove_if (r->takes.begin(), r->takes.end(), [&] (const std::unique_ptr<Take>& t)
        {
            if (r->retired ? r->ring->events.getNumReady() == 0 && ! (t->started && t->isWritten()) : t->dropped.load())
            {
                t->discard();
                return true;
            }
            return t->started && t->isWritten() && (r->retired || ! t->inUse);
        }), r->takes.end());
    loopRings.erase (std::remove_if (loopRings.begin(), loopRings.end(), [] (const std::unique_ptr<LoopRing>& r) { return r->retired && r->takes.empty(); }),
                     loopRings.end());

    supplyLoops();
    if (made > 0)
        tempoWaiting.renders.clear();   // there may be more to stretch
    checkWaitingTempo();
    if (recorded && onRecordingFinished)
        onRecordingFinished();
    return made;
}

/** The song has stopped: what the rings were recording goes into it (quitting, or opening another). */
void Engine::finishLoops()
{
    if (loopRings.empty())
        return;
    auto* d = deviceManager.getCurrentAudioDevice();
    const bool running = d != nullptr && d->isPlaying();
    for (int i = 0; i < 400; ++i)
    {
        serviceLoops();
        bool busy = false;
        for (auto& r : loopRings)
            busy = busy || (! r->retired && (r->ring->events.getNumReady() > 0 || (running && r->ring->busy)));
        if (! busy)
            break;
        Thread::sleep (5);
    }
    noteTakes();
}

/** The loops being recorded, for the note beside the song (Engine::noteTakes). */
void Engine::noteLoops (takes::Note& note, String& which) const
{
    for (auto& r : loopRings)
    {
        if (r->retired)
            continue;
        for (auto& t : r->takes)
        {
            if (! t->started.load (std::memory_order_acquire) || t->dropped || (t->isWritten() && ! t->inUse) || t->getFile() == File())
                continue;
            const auto& o = t->origin;
            if (r->doneUid >= o.uid)
                continue;   // in the song
            takes::Note::Loop l;
            l.trackUid = r->track->uid;
            l.trackName = r->track->name;
            for (auto& s : edit->scenes)
                if (s.uid.hashCode64() == o.scene)
                    l.sceneUid = s.uid;
            l.file = t->getFile();
            l.row = o.row;
            l.first = o.first;
            l.once = o.once;
            l.layer.uid = o.uid;
            l.layer.offset = o.offset;
            l.layer.start = o.start;
            l.layer.half = o.half;
            l.layer.reverse = o.reverse;
            l.layer.bpm = o.bpm;
            l.layer.pass = o.pass;
            if (o.fade > 0.0f)
                l.layer.fades = { { 1, o.fade } };
            const double once = o.half ? o.length * 0.5 : o.length;
            l.info.samples = o.free ? jmax ((int64) 1, (int64) std::llround (once)) : 0;
            l.info.length = o.free ? 0.0 : std::round (once / o.perBeat * 1000.0) / 1000.0;
            l.info.bars = o.bars;
            l.info.beatsInBar = o.beatsInBar;
            note.loops.push_back (std::move (l));
            which << o.uid << " ";
        }
    }
}

void Engine::waitForLoopFiles()
{
    for (auto& r : loopRings)
        for (auto& t : r->takes)
            while (t->started && ! t->isCaughtUp())
                Thread::sleep (1);
    if (loopFeeder != nullptr && loopFeeder->wanted)
        loopFeeder->feed();
}

//==============================================================================
// Loops into songs (docs/looper-engine.md, "Into a song")

std::vector<Edit::SlotRef> Engine::playingClips() const
{
    std::vector<Edit::SlotRef> out;
    if (edit != nullptr)
        for (auto& t : edit->tracks)
            if (const auto st = getSessionStatus (t->id); st.playing >= 0)
                out.push_back ({ t->id, st.playing });
    return out;
}

bool Engine::isLoopGoingIn()
{
    if (edit != nullptr)
        for (auto& t : edit->rings())
        {
            const auto st = getLoopStatus (t->id);
            if (st.state == State::closing || (st.busy && st.state != State::recording && st.state != State::adding))
                return true;
        }
    return false;
}

String Engine::keepScene (const String& name, int* rowOut)
{
    if (rowOut != nullptr)
        *rowOut = -1;
    auto said = [this] (const String& s) { status (s); return s; };
    if (edit == nullptr)
        return {};
    const auto now = jmax ((uint32) 1, Time::getMillisecondCounter());
    if (isLoopGoingIn() && (keepSince == 0 || now - keepSince < 15000))
    {
        // A loop that's just closing belongs to what's playing.
        if (keepSince != 0)
            return {};
        keepSince = now;
        keepName = name;
        return said ("The scene is kept as soon as the loop that's closing is in.");
    }
    keepSince = 0;
    const auto going = playingClips();
    if (going.empty())
        return said ("Nothing's playing. Play the loops you want in the scene, then keep them.");
    bool without = false;
    for (auto& t : edit->rings())
    {
        const auto st = getLoopStatus (t->id).state;
        without = without || st == State::recording || st == State::adding;
    }
    edit->commitUndoStep();
    const int row = edit->keepAsScene (going, name);
    if (row < 0)
        return said ("There's no room for another scene: a song can have at most " + String (Edit::kMaxScenes) + ".");
    edit->labelNextStep ("Kept what's playing as " + edit->sceneName (row), false);
    edit->changed();
    edit->commitUndoStep();
    rebuild();
    edit->needsRebuild = false;
    if (rowOut != nullptr)
        *rowOut = row;
    return said ("Kept as " + edit->sceneName (row) + (without ? ", without what's still being recorded." : ". Carry on: changing the loops leaves it as it is."));
}

int Engine::ringRow (const Track& t)
{
    const auto st = getLoopStatus (t.id);
    if (st.row >= 0)
        return st.row;
    for (auto& r : edit->rings())
        if (const int row = getLoopStatus (r->id).row; row >= 0)
            return row;   // beside the others
    return 0;
}

namespace
{
    bool isGoingIn (State s) noexcept   { return s == State::listening || s == State::armed || s == State::recording || s == State::closing || s == State::adding; }
}

String Engine::splitLoop (int trackId, int row)
{
    auto t = edit != nullptr ? edit->findTrack (trackId) : nullptr;
    if (t == nullptr)
        return "That ring isn't there anymore.";
    const auto st = getLoopStatus (trackId);
    if (st.busy || isGoingIn (st.state))
        return "Finish recording on \"" + t->name + "\" first, then split it.";
    if (const auto why = edit->whyNotSplit (*t, row); why.isNotEmpty())
        return why;
    edit->commitUndoStep();
    const auto made = edit->splitLayers (t, row, [this] (const PluginDescription& d, const MemoryBlock& state, bool separate)
    {
        String error;
        return makeSlot (d, state, error, separate);
    });
    edit->labelNextStep ("Split the layers of \"" + t->name + "\" onto " + String ((int) made.size() + 1) + " rings", false);
    edit->changed();
    edit->commitUndoStep();
    if (getSessionStatus (trackId).playing == row)
    {
        loopJoins.clear();
        loopJoins.push_back ({ trackId, row, -1, LoopJoin::kAsItWas, {} });
        for (auto& m : made)
        {
            auto silence = std::make_shared<LoopPlay>();
            silence->length = 48000.0;
            loopJoins.push_back ({ m->id, row, trackId, LoopJoin::kAsItWas, std::move (silence) });
        }
    }
    rebuild();
    loopJoins.clear();
    edit->needsRebuild = false;
    return {};
}

String Engine::putOnRing (const std::shared_ptr<Track>& ring, const Clip& source, bool fromArrangement)
{
    if (edit == nullptr || ring == nullptr || ! ring->looper)
        return "That isn't a ring.";
    const auto st = getLoopStatus (ring->id);
    if (st.busy || isGoingIn (st.state))
        return "Finish recording on \"" + ring->name + "\" first.";
    if (source.kind != ClipKind::audio)
        return "Only audio goes on a ring, and \"" + source.name + "\" is MIDI. Have the ring record its track instead: right-click the ring and choose Record From, then play the clip and tap the ring.";
    const auto file = source.isLoop() ? nullptr : pool.get (source.file);
    String why;
    auto loop = edit->loopFrom (source, fromArrangement, file != nullptr ? file->lengthInSamples : 0, file != nullptr ? file->sampleRate : 0.0, why);
    if (! loop)
        return why;
    edit->ensureScenes();
    const int row = ringRow (*ring);
    const bool had = edit->slotClip (*ring, row) != nullptr;
    edit->commitUndoStep();
    loop->launch.loop = ! ring->loopSetup.once;
    edit->setSlotClip (*ring, row, *loop);
    edit->labelNextStep ("Put \"" + source.name + "\" on \"" + ring->name + "\"", false);
    edit->changed();
    edit->commitUndoStep();
    rebuild();
    edit->needsRebuild = false;
    if (playing)
        launchSlot (ring->id, row);
    status ("\"" + source.name + "\" is on \"" + ring->name + "\"" + (playing ? " and comes in on the next start point." : ". Tap the ring to play it.")
            + (had ? " Undo brings back the loop that was there." : ""));
    return {};
}

//==============================================================================
String Engine::startFold (int intoTrackId, const std::vector<int>& trackIds)
{
    if (edit == nullptr)
        return "There's no song open.";
    if (foldJob != nullptr)
        return "Some rings are being folded already. Wait until that's done.";
    if (! playing)
        return "Play the loops first: folding records them together, as they sound.";
    if (edit->hasTempoLane())
        return "This song's tempo changes, so loops can't be folded in it.";
    auto job = std::make_unique<FoldJob>();
    job->into = intoTrackId;
    job->tempo = edit->tempo;
    job->rate = deviceRate.load();
    auto ids = trackIds;
    ids.insert (ids.begin(), intoTrackId);
    std::vector<double> periods;
    for (int id : ids)
    {
        if (std::find (job->ids.begin(), job->ids.end(), id) != job->ids.end())
            continue;
        const auto t = edit->findTrack (id);
        if (t == nullptr || ! t->looper)
            return "That isn't a ring.";
        const auto st = getLoopStatus (id);
        const auto name = "\"" + t->name + "\"";
        if (st.busy || isGoingIn (st.state))
            return "Finish recording on " + name + " first, then fold it.";
        const auto* c = st.row >= 0 ? edit->slotClip (*t, st.row) : nullptr;
        if (st.state != State::playing || c == nullptr || ! c->isLoop())
            return name + " isn't playing. Only loops that are playing can be folded together.";
        if (c->loop.isFree())
            return name + " is a Free loop, which doesn't go by the bars, so it never comes round together with the others.";
        if (! c->launch.loop)
            return name + " plays once a tap, so it can't be folded.";
        job->ids.push_back (id);
        job->rows.push_back (st.row);
        job->clips.push_back (*c);
        periods.push_back (c->length);
        if (id == intoTrackId)
            job->beatsInBar = c->loop.beatsInBar;
    }
    if (job->ids.size() < 2)
        return "Folding needs two or more rings that are playing.";
    const auto every = loopview::togetherEvery (periods);
    job->beats = every.value_or (0.0);
    job->length = job->beats * 60.0 / job->tempo * job->rate;
    constexpr double kLongest = 300.0;
    if (! every || job->length / job->rate > kLongest)
        return "Those loops only come round together every " + (every ? String (roundToInt (job->length / job->rate / 60.0)) + " minutes" : String ("once in a very long while"))
               + ", and a fold can be at most " + String (roundToInt (kLongest / 60.0)) + " minutes. Fold ones whose lengths fit together.";
    job->whole = Cycle { job->length }.whole();
    job->fade = seamFade (job->rate, job->length);
    job->sum.setSize (2, (int) job->whole + job->fade);
    job->sum.clear();
    if (! readFoldTimes (*job, job->launched))
        return "One of those loops isn't playing yet. Try again when they all are.";
    {
        const ScopedLock sl (graphLock);
        foldJob = std::move (job);
    }
    const auto into = edit->findTrack (intoTrackId);
    status ("Folding " + String ((int) foldJob->ids.size()) + " rings into \"" + into->name + "\": it takes " + String (roundToInt (std::ceil (foldJob->length / foldJob->rate)))
            + " seconds, once round of all of them. Keep playing.");
    return {};
}

Engine::FoldStatus Engine::getFoldStatus() const
{
    FoldStatus s;
    if (foldJob == nullptr)
        return s;
    s.going = true;
    s.into = foldJob->into;
    s.tracks = foldJob->ids;
    const double all = jmax (1, foldJob->sum.getNumSamples()), got = jmin (all, (double) foldJob->got.load());
    s.progress = got / all;
    s.secondsLeft = (all - got) / foldJob->rate;
    return s;
}

void Engine::cancelFold (const String& why)
{
    std::unique_ptr<FoldJob> old;
    {
        const ScopedLock sl (graphLock);
        old = std::move (foldJob);
    }
    if (old != nullptr && why.isNotEmpty())
        status (why);
}

void Engine::serviceFold()
{
    if (foldJob == nullptr)
        return;
    auto& job = *foldJob;
    if (edit == nullptr || ! playing)
    {
        cancelFold ("The song stopped, so the rings weren't folded. Nothing was changed.");
        return;
    }
    std::vector<int64> launched;
    std::shared_ptr<Track> into;
    String changed;
    for (size_t i = 0; i < job.ids.size() && changed.isEmpty(); ++i)
    {
        const auto t = edit->findTrack (job.ids[i]);
        const auto* c = t != nullptr ? edit->slotClip (*t, job.rows[i]) : nullptr;
        if (i == 0)
            into = t;
        if (c == nullptr)
            changed = "a loop was taken away";
        else if (c->layers != job.clips[i].layers || c->loop != job.clips[i].loop || getLoopStatus (job.ids[i]).state != State::playing)
            changed = "\"" + t->name + "\" changed";
    }
    if (changed.isEmpty() && (std::abs (edit->tempo - job.tempo) > 1.0e-9 || edit->hasTempoLane()))
        changed = "the tempo changed";
    if (changed.isEmpty() && (! readFoldTimes (job, launched) || launched != job.launched || ! exactlyEqual (job.rate, deviceRate.load())))
        changed = "one of them started again";
    if (changed.isNotEmpty())
    {
        cancelFold ("The rings weren't folded: " + changed + " while they were being recorded. Nothing was lost.");
        return;
    }
    if (! job.isFull())
        return;
    std::unique_ptr<FoldJob> done;
    {
        const ScopedLock sl (graphLock);
        done = std::move (foldJob);
    }

    // It can have begun anywhere: turned so it starts where they all start together (or the ring it goes on does).
    auto& sum = done->sum;
    const auto whole = (int) done->whole;
    if (sum.getMagnitude (0, whole) < 1.0e-5f)
    {
        status ("Nothing was heard from those rings (are they muted?), so they weren't folded.");
        return;
    }
    for (int ch = 0; ch < 2; ++ch)   // its own seam: from what comes after the end to the start
    {
        auto* d = sum.getWritePointer (ch);
        for (int i = 0; i < done->fade; ++i)
        {
            const float in = (float) i / (float) done->fade;
            d[i] = d[i] * in + d[whole + i] * (1.0f - in);
        }
    }
    const double perBeat = 60.0 / done->tempo * done->rate;
    std::vector<loopview::Going> going;
    for (size_t i = 0; i < done->ids.size(); ++i)
        going.push_back ({ done->clips[i].length, (double) (done->from - launched[i]) / perBeat });
    const double period = done->clips.front().length * perBeat;
    const auto wait = loopview::togetherIn (going);
    const double passes = wait ? std::round (((double) (done->from - launched.front()) + *wait * perBeat) / period)
                               : std::ceil ((double) (done->from - launched.front()) / period);
    const int64 began = launched.front() + (int64) std::llround (passes * period);
    const int first = (int) ((((began - done->from) % whole) + whole) % whole);

    const auto window = foldWindow (done->length, done->fade);
    const int margin = (int) window.offset;
    edit->ensureWorkDir();
    const auto file = edit->getAudioDir().getNonexistentChildFile (File::createLegalFileName (into->name) + " fold", ".wav", false);
    bool written = file.getParentDirectory().createDirectory();
    {
        std::unique_ptr<OutputStream> stream (file.createOutputStream());
        WavAudioFormat wav;
        std::unique_ptr<AudioFormatWriter> writer;
        if (stream != nullptr)
            writer = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (done->rate).withNumChannels (2).withBitsPerSample (32)
                                                      .withSampleFormat (AudioFormatWriterOptions::SampleFormat::floatingPoint));
        written = written && writer != nullptr;
        int64 at = ((int64) first - margin) % whole;
        if (at < 0)
            at += whole;
        for (int64 left = (int64) whole + 2 * margin; left > 0 && written;)
        {
            const auto n = (int) jmin (left, (int64) whole - at);
            written = writer->writeFromAudioSampleBuffer (sum, (int) at, n);
            left -= n;
            at = 0;
        }
    }
    if (! written)
    {
        file.deleteFile();
        status (cantWrite (file) + " So the rings weren't folded.");
        return;
    }

    std::vector<Edit::SlotRef> from;
    for (size_t i = 0; i < done->ids.size(); ++i)
        from.push_back ({ done->ids[i], done->rows[i] });
    const int row = done->rows.front(), count = (int) done->ids.size();
    edit->commitUndoStep();
    edit->placeFold (*into, row, file, window.offset, window.length, window.fade, done->beats, done->beatsInBar, done->tempo, from);
    // It plays on from where they are.
    const auto now = done->from;
    const auto rounds = (int64) std::ceil (jmax (0.0, (double) (began - now)) / done->length);
    loopJoins = { { into->id, row, -1, began - Cycle { done->length }.startOf (rounds), {} } };
    for (auto& ref : from)
        if (auto t = edit->findTrack (ref.trackId); t != into)
            for (auto& p : t->plugins)
                if (p->description.fileOrIdentifier.startsWith ("lathe:"))
                    loopsToQuiet.push_back (p);
    atLoopJoin = [into] { Edit::flatten (*into); };
    rebuild();
    Edit::flatten (*into);   // (if there was no snapshot just now: an export has it)
    atLoopJoin = nullptr;
    loopJoins.clear();
    loopsToQuiet.clear();
    edit->labelNextStep ("Folded " + String (count) + " rings into \"" + into->name + "\"", false);
    edit->changed();
    edit->commitUndoStep();
    edit->needsRebuild = false;
    status ("Folded " + String (count) + " rings into \"" + into->name + "\". The others are free again, and Undo takes them apart.");
}

//==============================================================================
bool Engine::changeTempo (double beat, double bpm)
{
    if (edit == nullptr)
        return true;
    tempoWaiting = {};
    bool follow = false;
    for (auto& t : edit->tracks)
        for (auto& [uid, c] : t->slots)
            follow = follow || (c.isLoop() && ! c.loop.isFree());
    for (auto& r : loopRings)
        follow = follow || (! r->retired && r->ring->busy);
    if (! follow || ! playing || edit->hasTempoLane())
    {
        edit->setTempoAt (beat, bpm);
        return true;
    }
    tempoWaiting.beat = beat;
    tempoWaiting.bpm = jlimit ((double) kMinTempo, (double) kMaxTempo, bpm);
    checkWaitingTempo();
    if (isTempoWaiting())
        status ("The loops are being fitted to the new tempo. It changes on a bar, in a moment.");
    return ! isTempoWaiting();
}

void Engine::checkWaitingTempo()
{
    if (tempoWaiting.bpm <= 0.0 || edit == nullptr)
        return;
    const double rate = deviceRate.load();
    for (auto& r : loopRings)
        if (! r->retired && r->ring->busy)
            return;
    if (tempoWaiting.renders.empty())
        for (auto& t : edit->tracks)
            for (auto& [uid, c] : t->slots)
                if (c.isLoop() && ! c.loop.isFree())
                {
                    const auto loop = makeLoop (c, rate, tempoWaiting.bpm);
                    for (auto& l : loop->layers)
                        if (l.stretched != nullptr)
                            tempoWaiting.renders.push_back (l.stretched);
                }
    for (auto& s : tempoWaiting.renders)
        if (s->isRendering())
            return;
    if (playing)
    {
        // Just after a bar: the loops are where they were in it, at the new tempo.
        const double into = std::fmod (getPlayheadBeats(), edit->beatsPerBar());
        if (into * 60.0 / edit->tempo > 0.15)
            return;
    }
    const auto to = tempoWaiting;
    tempoWaiting = {};
    edit->setTempoAt (to.beat, to.bpm);
    rebuild();
    status ("The tempo is " + String (to.bpm, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " now.");
}
} // namespace lathe
