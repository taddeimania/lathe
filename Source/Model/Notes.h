#pragma once

#include "../Common.h"

namespace lathe
{
/** A reply in a note's thread. */
struct SongNoteReply
{
    String id, author, authorId, text;
    int64 createdAt = 0;
};

/** A note left on the song (track < 0) or on a track at a time, with its replies.
    Cloud songs keep notes on the server; songs that aren't in the cloud keep them in
    the project file. The same shape (JSON) serves both. */
struct SongNote
{
    String id;
    int track = -1;              // the track's id; -1 for a note about the whole song
    String trackName;            // what the track was called when the note was left
    String trackUid;             // the track's permanent tag (Edit::trackForNote); "" from older Lathes
    double beat = 0.0;
    int revision = 0;            // the cloud revision (seq) the commenter's copy was on; 0: not known (older comments, local songs)
    int trackRevision = 0;       // the revision that had last changed the track then (0: not known)
    bool moved = false;          // revision is where it was moved to, not where it was left
    String text, author, authorId;
    int64 createdAt = 0, updatedAt = 0;
    bool resolved = false;
    String resolvedBy;
    std::vector<SongNoteReply> replies;
    bool pending = false;        // written while Lathe couldn't reach the cloud; not sent yet

    bool isSongNote() const noexcept   { return track < 0; }

    /** The newest thing in the thread (the note or a reply). */
    int64 lastActivity() const
    {
        auto t = createdAt;
        for (auto& r : replies)
            t = jmax (t, r.createdAt);
        return t;
    }

    var toVar() const
    {
        DynamicObject::Ptr o = new DynamicObject();
        o->setProperty ("id", id);
        o->setProperty ("track", track >= 0 ? var (track) : var());
        o->setProperty ("trackName", trackName);
        if (trackUid.isNotEmpty())
            o->setProperty ("trackUid", trackUid);
        o->setProperty ("beat", track >= 0 ? var (beat) : var());
        if (revision > 0)
            o->setProperty ("revision", revision);
        if (trackRevision > 0)
            o->setProperty ("trackRevision", trackRevision);
        if (moved)
            o->setProperty ("moved", true);
        o->setProperty ("text", text);
        o->setProperty ("author", author);
        o->setProperty ("createdAt", createdAt);
        o->setProperty ("updatedAt", updatedAt);
        o->setProperty ("resolved", resolved);
        o->setProperty ("resolvedBy", resolvedBy);
        if (pending)
            o->setProperty ("pending", true);
        Array<var> list;
        for (auto& r : replies)
        {
            DynamicObject::Ptr ro = new DynamicObject();
            ro->setProperty ("id", r.id);
            ro->setProperty ("author", r.author);
            ro->setProperty ("text", r.text);
            ro->setProperty ("createdAt", r.createdAt);
            list.add (var (ro.get()));
        }
        o->setProperty ("replies", list);
        return var (o.get());
    }

    /** Reads the server's JSON or Lathe's own. */
    static SongNote fromVar (const var& v)
    {
        SongNote n;
        n.id = v["id"].toString();
        n.track = v["track"].isVoid() ? -1 : (int) v["track"];
        n.trackName = v["trackName"].toString();
        n.trackUid = v["trackUid"].toString();
        n.beat = v["beat"].isVoid() ? 0.0 : (double) v["beat"];
        n.revision = v["revision"].isVoid() ? 0 : jmax (0, (int) v["revision"]);
        n.trackRevision = v["trackRevision"].isVoid() ? 0 : jmax (0, (int) v["trackRevision"]);
        n.moved = (bool) v["moved"];
        n.text = v["text"].toString();
        n.author = v["author"].toString();
        n.authorId = v["authorId"].toString();
        n.createdAt = (int64) v["createdAt"];
        n.updatedAt = (int64) v["updatedAt"];
        n.resolved = (bool) v["resolved"];
        n.resolvedBy = v["resolvedBy"].toString();
        n.pending = (bool) v["pending"];
        if (auto* list = v["replies"].getArray())
            for (auto& r : *list)
                n.replies.push_back ({ r["id"].toString(), r["author"].toString(), r["authorId"].toString(),
                                       r["text"].toString(), (int64) r["createdAt"] });
        return n;
    }
};

/** Puts a note on a track (its number, permanent tag and name) at a beat: a dragged bubble. */
inline void placeNote (SongNote& n, int trackId, const String& trackUid, const String& trackName, double beat)
{
    n.track = trackId;
    n.trackUid = trackUid;
    n.trackName = trackName;
    n.beat = jmax (0.0, beat);
}

/** The revision that has changed the note's track since the note was left (or moved) there; 0 if
    none has, or it can't be known (a song note, a comment from before stamps or from an older
    Lathe, a track without a tag). trackRevisions: the cloud song's {track tag: the revision that
    last changed its clips, plug-ins, EQ or automation}. */
inline int trackChangedSince (const SongNote& n, const std::map<String, int>& trackRevisions)
{
    if (n.isSongNote() || n.revision <= 0 || n.trackUid.isEmpty())
        return 0;
    const auto it = trackRevisions.find (n.trackUid);
    return it != trackRevisions.end() && it->second > n.revision ? it->second : 0;
}

/** "Left on revision 12", "Moved on revision 14", with " · this track has changed since" when
    changedIn > 0. "" for a note without a stamp. */
inline String describeNoteRevision (const SongNote& n, int changedIn)
{
    if (n.revision <= 0)
        return {};
    String s = (n.moved ? "Moved on revision " : "Left on revision ") + String (n.revision);
    if (changedIn > 0)
        s << String::fromUTF8 (" \xc2\xb7 this track has changed since");
    return s;
}
} // namespace lathe
