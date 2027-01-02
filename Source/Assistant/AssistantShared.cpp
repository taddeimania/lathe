#include "AssistantShared.h"

#include <random>

#if ! JUCE_WINDOWS
 #include <sys/socket.h>
 #include <sys/stat.h>
#endif

namespace lathe::assistant
{
File settingsFolder()
{
    // The same folder PropertiesFile uses for Lathe.settings (see Main.cpp).
    const auto data = File::getSpecialLocation (File::userApplicationDataDirectory);
   #if JUCE_MAC
    return data.getChildFile ("Application Support").getChildFile ("Lathe");
   #else
    return data.getChildFile ("Lathe");
   #endif
}

File endpointFile()
{
    return settingsFolder().getChildFile ("assistant.json");
}

std::optional<Endpoint> readEndpoint (const File& f)
{
    if (! f.existsAsFile())
        return std::nullopt;
    const auto v = JSON::parse (f.loadFileAsString());
    Endpoint e;
    e.port = (int) v.getProperty ("port", 0);
    e.token = v.getProperty ("token", {}).toString();
    if (e.port <= 0 || e.port > 65535 || e.token.length() < 32)
        return std::nullopt;
    return e;
}

bool writeEndpoint (const Endpoint& e, const File& f)
{
    auto* o = new DynamicObject();
    o->setProperty ("port", e.port);
    o->setProperty ("token", e.token);
    o->setProperty ("note", "Written by Lathe while its AI assistant connection is on. Keep this key private.");

    f.getParentDirectory().createDirectory();
    // Make the file private before the key goes in it, then write into that same file
    // (replaceWithText would swap in a new one, with default permissions).
    if (! f.existsAsFile() && ! f.create())
        return false;
   #if ! JUCE_WINDOWS
    if (::chmod (f.getFullPathName().toRawUTF8(), 0600) != 0)
        return false;
   #endif
    FileOutputStream out (f);
    if (! out.openedOk())
        return false;
    out.setPosition (0);
    out.truncate();
    out.writeText (JSON::toString (var (o)), false, false, nullptr);
    out.flush();
    return out.getStatus().wasOk();
}

String makeToken()
{
    std::random_device rd;   // the OS's secure source (getrandom/arc4random/RtlGenRandom)
    String s;
    for (int i = 0; i < 8; ++i)
        s << String::toHexString ((int) rd()).paddedLeft ('0', 8);
    return s;
}

bool tokensMatch (const String& a, const String& b)
{
    const auto x = a.toStdString(), y = b.toStdString();
    unsigned diff = (unsigned) (x.size() ^ y.size());
    for (size_t i = 0; i < x.size(); ++i)
        diff |= (unsigned) (uint8) x[i] ^ (unsigned) (uint8) (i < y.size() ? y[i] : 0);
    return diff == 0 && ! x.empty();
}

//==============================================================================
namespace
{
bool readSome (StreamingSocket& s, MemoryBlock& into, uint32 deadline)
{
    const auto now = Time::getMillisecondCounter();
    if (now >= deadline)
        return false;
    if (s.waitUntilReady (true, (int) (deadline - now)) != 1)
        return false;
    char buf[8192];
    const int n = s.read (buf, (int) sizeof (buf), false);
    if (n <= 0)
        return false;
    into.append (buf, (size_t) n);
    return true;
}
} // namespace

bool readHttp (StreamingSocket& s, HttpMessage& m, bool isRequest, int timeoutMs)
{
    const auto deadline = Time::getMillisecondCounter() + (uint32) timeoutMs;
    MemoryBlock data;
    int headerEnd = -1;

    while (headerEnd < 0)
    {
        if (data.getSize() > 16384 || ! readSome (s, data, deadline))
            return false;
        const String sofar (static_cast<const char*> (data.getData()), data.getSize());
        headerEnd = sofar.indexOf ("\r\n\r\n");
    }

    const String head (static_cast<const char*> (data.getData()), (size_t) headerEnd);
    auto lines = StringArray::fromTokens (head, "\r\n", {});
    lines.removeEmptyStrings();
    if (lines.isEmpty())
        return false;

    const auto first = StringArray::fromTokens (lines[0], " ", {});
    if (first.size() < 2)
        return false;
    if (isRequest)
    {
        m.method = first[0];
        m.path = first[1];
    }
    else
    {
        m.status = first[1].getIntValue();
    }

    for (int i = 1; i < lines.size(); ++i)
    {
        const int colon = lines[i].indexOfChar (':');
        if (colon > 0)
            m.headers.set (lines[i].substring (0, colon).trim().toLowerCase(), lines[i].substring (colon + 1).trim());
    }

    const auto lengthText = m.header ("content-length");
    const int64 length = lengthText.isEmpty() ? (isRequest ? 0 : -1) : lengthText.getLargeIntValue();
    if (length > kMaxBody)
        return false;

    const size_t bodyStart = (size_t) headerEnd + 4;
    if (length < 0)
    {
        // A response without a length: read until the other end closes.
        while (data.getSize() - bodyStart <= (size_t) kMaxBody && readSome (s, data, deadline)) {}
    }
    else
    {
        while (data.getSize() < bodyStart + (size_t) length)
            if (! readSome (s, data, deadline))
                return false;
    }

    const auto bodySize = length < 0 ? data.getSize() - bodyStart : (size_t) length;
    m.body = String::fromUTF8 (static_cast<const char*> (data.getData()) + bodyStart, (int) bodySize);
    return true;
}

bool writeAll (StreamingSocket& s, const String& text)
{
    // Writing to a connection the other end already closed must fail, not raise SIGPIPE
    // (which would quit Lathe or LatheMCP). JUCE's write() doesn't ask for that.
    const int fd = s.getRawSocketHandle();
    if (! s.isConnected() || fd < 0)
        return false;
   #if JUCE_MAC || JUCE_IOS
    int one = 1;
    ::setsockopt (fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof (one));
   #endif

    const auto* p = text.toRawUTF8();
    const int total = (int) text.getNumBytesAsUTF8();
    int done = 0;
    while (done < total)
    {
       #if JUCE_LINUX || JUCE_BSD || JUCE_ANDROID
        const int n = (int) ::send (fd, p + done, (size_t) (total - done), MSG_NOSIGNAL);
       #else
        const int n = s.write (p + done, total - done);
       #endif
        if (n <= 0)
            return false;
        done += n;
    }
    return true;
}

String httpResponse (int status, const String& body, const String& contentType)
{
    const char* reason = status == 200 ? "OK" : status == 202 ? "Accepted" : status == 400 ? "Bad Request"
                       : status == 401 ? "Unauthorized" : status == 403 ? "Forbidden" : status == 404 ? "Not Found"
                       : status == 405 ? "Method Not Allowed" : status == 413 ? "Payload Too Large" : "Error";
    String r;
    r << "HTTP/1.1 " << status << " " << reason << "\r\n";
    if (body.isNotEmpty())
        r << "Content-Type: " << contentType << "\r\n";
    r << "Content-Length: " << (int) body.getNumBytesAsUTF8() << "\r\n"
      << "Cache-Control: no-store\r\n"
      << "Connection: close\r\n\r\n"
      << body;
    return r;
}

int postToLathe (const Endpoint& e, const String& json, String& responseBody, int timeoutMs)
{
    StreamingSocket s;
    if (! s.connect ("127.0.0.1", e.port, 2000))
        return 0;

    String req;
    req << "POST /mcp HTTP/1.1\r\n"
        << "Host: 127.0.0.1:" << e.port << "\r\n"
        << "Authorization: Bearer " << e.token << "\r\n"
        << "Content-Type: application/json\r\n"
        << "Accept: application/json, text/event-stream\r\n"
        << "Content-Length: " << (int) json.getNumBytesAsUTF8() << "\r\n"
        << "Connection: close\r\n\r\n"
        << json;
    if (! writeAll (s, req))
        return 0;

    HttpMessage m;
    if (! readHttp (s, m, false, timeoutMs))
        return 0;
    responseBody = m.body;
    return m.status;
}

//==============================================================================
namespace
{
var object (std::initializer_list<std::pair<const char*, var>> props)
{
    auto* o = new DynamicObject();
    for (auto& [k, v] : props)
        o->setProperty (k, v);
    return var (o);
}

var schema (std::initializer_list<std::pair<const char*, var>> props, StringArray required = {})
{
    auto* p = new DynamicObject();
    for (auto& [k, v] : props)
        p->setProperty (k, v);
    var s = object ({ { "type", "object" }, { "properties", var (p) } });
    if (! required.isEmpty())
    {
        Array<var> r;
        for (auto& x : required)
            r.add (x);
        s.getDynamicObject()->setProperty ("required", r);
    }
    return s;
}

var prop (const char* type, const char* description)
{
    return object ({ { "type", type }, { "description", description } });
}

var tool (const char* name, const char* title, const char* description, var inputSchema, bool readOnly, bool destructive = false)
{
    return object ({ { "name", name },
                     { "title", title },
                     { "description", description },
                     { "inputSchema", inputSchema },
                     { "annotations", object ({ { "readOnlyHint", readOnly },
                                                { "destructiveHint", destructive },
                                                { "idempotentHint", readOnly },
                                                { "openWorldHint", false } }) } });
}
} // namespace

var toolDefinitions()
{
    Array<var> tools;
    tools.add (tool ("describe_session", "Describe the session",
                     "Overview of the project open in Lathe: tempo (at the playhead) and any tempo changes, time signature, key changes (the key lane), transport (playing, recording, "
                     "position), every track with its kind, input, output, monitoring, arm/mute/solo, volume and pan, "
                     "plug-ins in signal order (and which ones generate notes), number of clips, the returns and "
                     "the master. Also lists likely reasons a track can't be heard. Start here.",
                     schema ({}), true));
    tools.add (tool ("describe_track", "Describe a track",
                     "Everything about one track (or a return, or \"Master\"): input, output, monitoring, plug-ins "
                     "in signal order, sends, EQ, and every clip with its id, position in bars and length "
                     "(MIDI clips: note count and pitch range; audio clips: file and gain).",
                     schema ({ { "track", prop ("string", "Track name (as shown in Lathe) or numeric id") } }, { "track" }),
                     true));
    tools.add (tool ("get_notes", "Get MIDI notes",
                     "The notes in a MIDI track's clips. By default in Lathe's note notation (see notation_guide): drum grids "
                     "and token lines, with the bars they cover, ready to edit and write back with write_notes' pattern over the "
                     "same bars. format \"list\" gives one JSON object per note instead: pitch (number and name, C3 = middle C), "
                     "start in bars (1-based) and beats, length in beats, velocity 1-127, at most 2000 notes. "
                     "Optionally one clip, or only notes between two bars.",
                     schema ({ { "track", prop ("string", "MIDI track name or id") },
                               { "format", prop ("string", "\"pattern\" (default) or \"list\"") },
                               { "clip", prop ("integer", "Only this clip (id from describe_track)") },
                               { "from_bar", prop ("number", "Only notes starting at or after this bar (1-based)") },
                               { "to_bar", prop ("number", "Only notes starting before this bar (1-based)") } },
                             { "track" }),
                     true));
    {
        auto note = schema ({
            { "pitch", object ({ { "type", var (Array<var> { "integer", "string" }) },
                                 { "description", "MIDI number (60 = C3, middle C) or a name like \"C1\", \"F#2\", \"Bb3\"" } }) },
            { "start_bar", prop ("number", "Song position in bars, 1-based, as get_notes gives it: 1.25 is the second beat of bar 1 in 4/4") },
            { "length_beats", prop ("number", "Length in beats (default 0.25, a 16th note)") },
            { "velocity", prop ("integer", "1-127 (default 100)") },
            { "chance", prop ("number", "1-100: the % of times it plays, each time round (default 100: always)") } },
            { "pitch", "start_bar" });

        tools.add (tool ("write_notes", "Write MIDI notes",
                         "Writes notes into a MIDI track, as one undo step in Lathe. Give pattern (Lathe's note notation; "
                         "notation_guide has the full reference) or notes (a JSON list). A pattern is lines; each loops to fill "
                         "from_bar to to_bar. Drum grid: a lane then one character per step (16ths by default; . rest, x hit, "
                         "X accent, o ghost, 1-9 velocity levels), e.g. \"kick x... ..x. x... ....\". Token line: notes split "
                         "each bar evenly (| between bars; ~ rest, _ hold, [a b] share a step, [a,b] chord), each with optional "
                         ":velocity, +8ms/-5ms or +20% timing, =beats length, e.g. \"bass: c2:110 ~ [c2 c2:70-6ms] ~ | f1=2 _ ~ g1+4ms\". "
                         "\"swing 58%\" and \"humanize 6ms 8vel seed 3\" lines set the feel for the lines after. "
                         "The notes go in a clip covering from_bar to "
                         "to_bar: with mode \"replace\" (the default) whatever was in those bars on that track goes first; with "
                         "\"add\" they join the notes already there. Every note must start inside the bars. repeat plays the "
                         "notes again that many times back to back (a one-bar beat with repeat 4 fills four bars). "
                         "Lathe's Drums play the usual drum notes: 36 kick, 37 rim, 38 snare, 39 clap, 42 closed hat, "
                         "46 open hat, 41/45/48 low/mid/high tom, 49 crash, 51 ride, 56 cowbell.",
                         schema ({ { "track", prop ("string", "MIDI track name or id") },
                                   { "from_bar", prop ("number", "Where the clip starts (1-based bar)") },
                                   { "to_bar", prop ("number", "Where it ends: from_bar 1, to_bar 2 is one bar") },
                                   { "pattern", prop ("string", "The notes in Lathe's note notation (instead of notes)") },
                                   { "notes", object ({ { "type", "array" }, { "items", note },
                                                        { "description", "The notes as a list, instead of pattern (at most 4000 with the repeats)" } }) },
                                   { "repeat", prop ("integer", "Play the notes this many times in a row, each copy (to_bar - from_bar) bars later, "
                                                                "and make the clip that much longer (default 1)") },
                                   { "mode", prop ("string", "\"replace\" (default) or \"add\"") } },
                                 { "track", "from_bar", "to_bar" }),
                         false, true));
    }
    tools.add (tool ("import_midi", "Import a MIDI file",
                     "Puts a Standard MIDI File (.mid) from the computer into the song as MIDI clips, like dragging it onto "
                     "Lathe's arrangement: a groove from a drum library, a part exported from another program. Use this "
                     "instead of reading a file and writing its notes out. With track (a MIDI track), the whole file goes "
                     "onto it as one clip, clearing whatever was there in those bars. Without track, each part of the file "
                     "(a track of it, or a channel of a one-track file) gets a new MIDI track named after it, or one new track "
                     "with one_track; new tracks have no instrument, so add one with edit_session. Clips run to the end of "
                     "the bar their last note ends in. Notes keep their place in beats: the song's tempo is not changed (the "
                     "reply gives the file's tempo and time signature, so you can match them with edit_session). One undo step.",
                     schema ({ { "path", prop ("string", "The .mid file: a full path or ~/...") },
                               { "track", prop ("string", "A MIDI track (name or id) to put it all on. Without it: new tracks") },
                               { "bar", prop ("number", "Where it starts (1-based bar, default 1)") },
                               { "one_track", prop ("boolean", "Without track: put every part on one new track (default false)") } },
                             { "path" }),
                     false, true));
    tools.add (tool ("convert_to_midi", "Convert audio to MIDI",
                     "Finds the notes in an audio track's clips and puts them on a new MIDI track right under it, named "
                     "\"<track> MIDI\", a MIDI clip for each audio clip at the same place, like the clip menu's Convert to MIDI. "
                     "kind \"melody\" hears one note at a time (a voice, a bass, a lead; not chords): each note's pitch, start, "
                     "length and velocity. kind \"drums\" finds each hit and makes it a kick (36), snare (38) or closed hi-hat (42), "
                     "General MIDI's notes; \"one_drum\" makes every hit the same drum, for a track of one drum. The audio track is "
                     "left as it is. The new track has no instrument: add one with edit_session (a drum plug-in for drums). "
                     "Use get_notes to read what was found. One undo step.",
                     schema ({ { "track", prop ("string", "The audio track (name or id)") },
                               { "kind", prop ("string", "\"melody\", \"drums\" or \"one_drum\"") },
                               { "clip", prop ("integer", "Just this clip (its id, from describe_track). Default: every audio clip on the track") } },
                             { "track", "kind" }),
                     false, true));
    tools.add (tool ("clip_tempo_pitch", "Tempo and pitch of audio clips",
                     "An audio clip's own tempo and pitch, changed apart from each other (Signalsmith time-stretching): a clip "
                     "that follows the song's tempo is stretched to it and keeps its pitch; a pitch shift keeps its tempo. For "
                     "DJ-style mashups: a 160 BPM track in A minor and a 143 BPM one in F# minor play together by setting the song "
                     "to 143 (edit_session set_tempo), the first clip's bpm to 160 with follow_tempo, its key to A minor, and "
                     "match_song_key (-3 semitones, the smaller move, not +9). Like the clip menu's Tempo and Pitch.\n"
                     "action \"get\" (default) reads them. \"set\" changes what's given: bpm (the tempo the audio was played at; "
                     "0 forgets it), follow_tempo, semitones, cents, key. \"detect_tempo\" listens for the clip's tempo and sets "
                     "bpm (give follow_tempo to set that too). \"match_song_tempo\" turns follow_tempo on, detecting bpm first if "
                     "it isn't known. \"match_song_key\" sets semitones so the clip's key (give key if it isn't set) lands on the "
                     "song's key where the clip starts, by the smaller move; a minor key matches its relative major. "
                     "Following the song's tempo changes the clip's length in bars so it plays the same audio. Changes are one undo "
                     "step. The audio is rendered in the background: a clip is silent until it's ready (render shows how far it "
                     "has got); exports wait for it.",
                     schema ({ { "track", prop ("string", "The audio track (name or id)") },
                               { "clip", prop ("integer", "The clip's id (describe_track lists them). Default: every audio clip on the track") },
                               { "action", object ({ { "type", "string" },
                                                     { "enum", Array<var> { "get", "set", "detect_tempo", "match_song_tempo", "match_song_key" } },
                                                     { "description", "What to do (default \"get\")" } }) },
                               { "bpm", prop ("number", "set: the tempo the audio was played at, 20 to 400 (0 forgets it)") },
                               { "follow_tempo", prop ("boolean", "set, detect_tempo: stretch to the song's tempo (needs bpm), keeping the pitch. false plays it at its own speed") },
                               { "semitones", prop ("integer", "set: pitch shift, -24 to 24, keeping the tempo") },
                               { "cents", prop ("integer", "set: fine pitch, -100 to 100") },
                               { "key", prop ("string", "set, match_song_key: the key the audio was played in (before any shift): \"A minor\", \"F#m\", \"Eb major\"; \"none\" forgets it") } },
                             { "track" }),
                     false));
    tools.add (tool ("export_midi", "Export a MIDI file",
                     "Saves MIDI clips as a Standard MIDI File (.mid), like File > Export MIDI File: for another program, "
                     "or for someone to play. Without track: every MIDI track that has notes, one track each in the file, "
                     "from the start of the song. With track: just that track; with clip too, just that clip, measured from "
                     "the bar it starts in. The file has the song's tempo, its tempo changes and its time signature, each track's name and MIDI "
                     "channel, and the clips' notes, controllers and pitch bend: notes, not sound (an instrument's sound "
                     "isn't in a MIDI file). Without path it goes in the song's Exports folder. A file already there is "
                     "never replaced. Doesn't change the song.",
                     schema ({ { "track", prop ("string", "A MIDI track (name or id). Without it: every MIDI track") },
                               { "clip", prop ("integer", "With track: one clip's id (describe_track lists them)") },
                               { "path", prop ("string", "Optional: the .mid file's full path (or ~/...), only when the person "
                                                         "asks for a place. Default: the song's Exports folder") } }),
                     false));
    tools.add (tool ("notation_guide", "Note notation guide",
                     "The full reference for Lathe's note notation, used by write_notes' pattern and get_notes: every symbol, "
                     "velocities, timing, swing and humanize, with examples. Read it before writing a detailed part.",
                     schema ({}), true));
    tools.add (tool ("play", "Play",
                     "Starts playback, from the given bar or from Lathe's insert marker. With to_bar, Lathe stops by "
                     "itself exactly when the playhead gets there. With loop_times, it plays the loop that many times "
                     "and stops at the loop end (the loop must be on: see set_loop). When it stops, the playhead goes "
                     "back to the insert marker, as with Stop. Without from_bar or to_bar it does nothing if Lathe is "
                     "already playing; from_bar jumps there, to_bar alone sets where the current playback stops.",
                     schema ({ { "from_bar", prop ("number", "Bar to start from (1-based)") },
                               { "to_bar", prop ("number", "Stop when the playhead reaches this bar (1-based; 5 = the start of bar 5)") },
                               { "loop_times", prop ("integer", "Play the loop this many times, then stop at its end. Starts at the loop start unless from_bar is inside the loop") } }),
                     false));
    tools.add (tool ("set_loop", "Set the loop",
                     "Sets the loop region and turns looping on, or turns it off. The loop is saved with the "
                     "project, like moving the loop brackets in Lathe. Bars are 1-based: from_bar 1 to_bar 5 loops "
                     "the first four bars.",
                     schema ({ { "from_bar", prop ("number", "Loop start (1-based)") },
                               { "to_bar", prop ("number", "Loop end: the bar it jumps back from") },
                               { "on", prop ("boolean", "false turns the loop off (the region is kept). Default true") } }),
                     false));
    tools.add (tool ("list_plugins", "List installed plug-ins",
                     "The plug-ins Lathe can load on this computer: Lathe's own built-in devices first (instruments such as "
                     "Multi Synth and Drums, the Random Notes generator, and effects such as Reverb and Mastering), then the installed ones, with name, maker, kind (instrument, note "
                     "generator or effect) and format. The person's favourites (starred in Lathe's Plug-in Browser, or with "
                     "favourite_plugin) are marked \"favourite\": true; they're the ones they reach for first. Use the names "
                     "with edit_session's add_plugin and add_track's plugins.",
                     schema ({ { "kind", prop ("string", "Only this kind: \"instrument\", \"note generator\" or \"effect\"") },
                               { "search", prop ("string", "Only plug-ins whose name or maker contains this") },
                               { "favourites", prop ("boolean", "true: only the person's favourites") } }),
                     true));
    tools.add (tool ("favourite_plugin", "Favourite a plug-in",
                     "Adds a plug-in to the person's favourites, or takes it off, like the star in Lathe's Plug-in Browser. "
                     "Favourites come first in the device panel's add menu and have their own Favourites view in the browser. "
                     "They belong to this computer, not the project, so this isn't an undo step. Lathe's own devices can be "
                     "favourites too.",
                     schema ({ { "plugin", prop ("string", "The plug-in's name (list_plugins)") },
                               { "favourite", prop ("boolean", "false takes it off the favourites. Default true") } },
                             { "plugin" }),
                     false));

    {
        auto change = schema ({
            { "action", object ({ { "type", "string" },
                                  { "enum", Array<var> { "add_track", "duplicate_track", "remove_track", "rename_track", "move_track",
                                                         "add_plugin", "remove_plugin", "move_plugin", "set_plugin_on",
                                                         "set_input", "set_output", "set_send", "set_mixer", "set_eq", "set_track",
                                                         "set_tempo", "set_tempo_changes", "clear_tempo_changes", "set_time_signature", "set_keys",
                                                         "set_automation", "clear_automation", "set_lfo" } },
                                  { "description", "What to change" } }) },
            { "track", prop ("string", "The track it applies to: name or id. Tracks added earlier in the same call can be named. "
                                       "set_keys: that track's own keys instead of the song's") },
            { "kind", prop ("string", "add_track: \"audio\", \"midi\" or \"return\"") },
            { "name", prop ("string", "add_track, rename_track: the track's name (must differ from every other track's). "
                                      "duplicate_track: the copy's name (default \"<name> Copy\")") },
            { "plugins", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) },
                                   { "description", "add_track: plug-ins to put on it, in order (names from list_plugins)" } }) },
            { "plugin", prop ("string", "add_plugin: the plug-in's name. remove_plugin, move_plugin, set_plugin_on, and set_automation with lane \"plugin\": its name or 1-based position on the track. Removing a plug-in removes its automation") },
            { "position", prop ("integer", "add_track, move_track: place in the track list (1 = top). add_plugin, move_plugin: place in the chain (1 = first)") },
            { "on", prop ("boolean", "set_plugin_on: false bypasses it, true switches it back on. add_plugin: false adds it bypassed. "
                                     "set_eq with band: false switches that band off; without band: the whole channel EQ off or on") },
            { "from_track", prop ("string", "set_input: take this track's notes (MIDI tracks, from a MIDI track) or sound (audio tracks)") },
            { "interface_input", prop ("integer", "set_input (audio tracks): the interface input to record, 1-based") },
            { "midi_input", prop ("string", "set_input (MIDI tracks): \"all\", \"none\" or a MIDI device's name") },
            { "midi_input_channel", prop ("string", "set_input (MIDI tracks): which channel of the MIDI input the track hears, \"all\" (the default) or 1-16; "
                                                    "notes, CC, pitch bend and aftertouch on other channels are ignored. Give it alone or with midi_input") },
            { "none", prop ("boolean", "set_input: true for no input") },
            { "stereo", prop ("boolean", "with interface_input (default false) or interface_output (default true): use a pair of channels") },
            { "to", prop ("string", "set_output: \"master\" or a return's name") },
            { "interface_output", prop ("integer", "set_output: play out of this interface output instead, 1-based") },
            { "return", prop ("string", "set_send: the return to send to. set_automation, clear_automation with lane \"send\": the send's return") },
            { "level_db", prop ("number", "set_send: send level in dB (0 = unity, -12 is typical; \"off\" for none)") },
            { "pre_fader", prop ("boolean", "set_send: send before the track's fader") },
            { "volume_db", prop ("number", "set_mixer: fader in dB (-70 to +6)") },
            { "pan", prop ("number", "set_mixer: -1 (left) to 1 (right)") },
            { "mute", prop ("boolean", "set_mixer") },
            { "solo", prop ("boolean", "set_mixer") },
            { "band", prop ("string", "set_eq: \"low cut\", \"low shelf\", \"bell 1\", \"bell 2\", \"high shelf\" or \"high cut\" (or 1-6, in that order)") },
            { "freq_hz", prop ("number", "set_eq: the band's frequency, 20 to 20000 Hz") },
            { "gain_db", prop ("number", "set_eq: boost or cut in dB, -18 to +18 (shelves and bells; cuts have no gain)") },
            { "q", prop ("number", "set_eq (bells): width, 0.1 (wide) to 10 (narrow); 1 is about an octave and a third") },
            { "flat", prop ("boolean", "set_eq: true puts every band back to flat first") },
            { "before", prop ("string", "set_eq: move the EQ to just before this plug-in (name or 1-based position), or \"end\" for after them all") },
            { "monitor", prop ("string", "set_track (also set_input): \"auto\", \"in\" or \"off\"") },
            { "arm", prop ("boolean", "set_track: arm for recording") },
            { "midi_channel", prop ("integer", "set_track (MIDI tracks): 1-16, the channel its clips play on and its MIDI out sends on (for the input's channel, see midi_input_channel)") },
            { "bpm", prop ("number", "set_tempo: 20 to 400. In a song with tempo changes it sets the part of the song the playhead is in, as typing in Lathe's tempo box does (the reply says which bars)") },
            { "numerator", prop ("integer", "set_time_signature") },
            { "denominator", prop ("integer", "set_time_signature: 2, 4, 8 or 16") },
            { "keys", object ({ { "type", "array" },
                                { "items", schema ({ { "bar", prop ("number", "Where this key starts (1-based; 17.5 is halfway through bar 17)") },
                                                     { "key", prop ("string", "Root and scale: \"A minor pentatonic\", \"C major\", \"F# blues\", "
                                                                              "\"D dorian\", \"G mixolydian\", \"E harmonic minor\", \"Bb major pentatonic\". "
                                                                              "\"Am\" is A minor, \"A\" alone A major") } },
                                                   { "bar", "key" }) },
                                { "description", "set_keys: the key changes, each lasting until the next" } }) },
            { "from_bar", prop ("number", "set_keys, set_automation, clear_automation, set_tempo_changes, clear_tempo_changes: only replace (or clear) from this bar on "
                                          "(default: the whole lane). A ramp: where it starts. set_lfo add: where the LFO starts; "
                                          "set_lfo edit: moves its start here") },
            { "to_bar", prop ("number", "set_keys, set_automation, clear_automation, set_tempo_changes, clear_tempo_changes: ...up to this bar; what was playing there "
                                        "carries on from it. A ramp: where it ends. set_lfo add or edit: where the LFO ends") },
            { "lane", prop ("string", "set_automation, clear_automation, set_lfo: what the lane drives: \"volume\", \"pan\", \"mute\", "
                                      "\"send\" (with \"return\") or \"plugin\" (with \"plugin\" and \"param\"; or \"plugin:Poly Synth/Cutoff\"), "
                                      "a plug-in's knob: a filter opening over a build, more reverb mix in the last chorus. "
                                      "clear_automation without it: every lane on the track") },
            { "lfo", prop ("string", "set_lfo: \"add\" (default; with from_bar and to_bar), \"edit\" (change its settings, or move it "
                                     "with from_bar/to_bar), \"remove\", \"flatten\" (turn it into ordinary points that play the same) "
                                     "or \"reroll\" (new random values for the random waves)") },
            { "lfo_index", prop ("number", "set_lfo edit, remove, flatten, reroll: which LFO on the lane, 1-based as describe_track lists them "
                                           "(or give at_bar; a lane with one LFO needs neither)") },
            { "at_bar", prop ("number", "set_lfo edit, remove, flatten, reroll: a bar inside the LFO") },
            { "wave", prop ("string", "set_lfo: \"sine\" (default), \"triangle\", \"saw_up\", \"saw_down\", \"square\", "
                                      "\"random\" (random steps, sample and hold) or \"smooth_random\"") },
            { "rate", prop ("string", "set_lfo: one cycle's length, tied to the tempo: \"1/32\" to \"1/2\", \"1 bar\", \"2 bars\", \"4 bars\", "
                                      "\"8 bars\", each also \"dotted\" or \"triplet\" (\"1/8 dotted\", \"1/16t\"); or free, \"2.5 Hz\" "
                                      "(0.01 to 40). Default \"1/8\"") },
            { "depth", prop ("number", "set_lfo: how far it moves, as a percentage of the control's whole range (peak to peak), 0-100. "
                                       "Default 30 (100 on mute and switches)") },
            { "phase", prop ("number", "set_lfo: where in its cycle it starts, degrees 0-360 (default 0)") },
            { "width", prop ("number", "set_lfo with wave square: how much of each cycle it spends up, 5-95 (%; default 50)") },
            { "direction", prop ("string", "set_lfo: \"around\" the line (default), \"above\" it only or \"below\" it only") },
            { "seed", prop ("number", "set_lfo: the random waves' seed (the same seed plays the same values)") },
            { "param", prop ("string", "set_automation, clear_automation, set_lfo with lane \"plugin\": the parameter's name, id or number, as get_plugin_params lists it") },
            { "points", object ({ { "type", "array" },
                                  { "items", schema ({ { "bar", prop ("number", "Where (1-based; 17.5 is halfway through bar 17)") },
                                                       { "value", prop ("string", "volume and send: dB (-6, \"-inf\"); pan: -1 to 1 or \"30% L\", \"C\"; "
                                                                                  "mute: \"muted\" or \"on\"; a plug-in's parameter: in its own units as "
                                                                                  "get_plugin_params shows them (800, \"2.5 kHz\", \"Saw\", on/off) or \"25%\" of the knob's travel. Numbers work too. set_tempo_changes: the BPM, 20 to 400") },
                                                       { "shape", prop ("string", "How it travels to the next point: \"straight\" (default; \"step\" for set_tempo_changes), "
                                                                                  "\"curve\" or \"step\" (holds, then jumps)") },
                                                       { "bend", prop ("number", "curve: -1 (starts slow) to 1 (starts fast); 0.5 by default") } },
                                                     { "bar", "value" }) },
                                  { "description", "set_automation, set_tempo_changes: the lane's points, in any order" } }) },
            { "start", prop ("string", "set_automation, set_tempo_changes: a ramp's first value (with end, from_bar and to_bar, instead of points)") },
            { "end", prop ("string", "set_automation, set_tempo_changes: a ramp's last value; the lane holds it after to_bar, until its next point") },
            { "shape", prop ("string", "set_automation ramp: \"straight\" (default), \"curve\" (with bend) or \"step\"") },
            { "bend", prop ("number", "set_automation ramp with shape curve: -1 (starts slow, a fade that lingers) to 1 (starts fast)") },
            { "lane_on", prop ("boolean", "set_automation, set_tempo_changes: false writes the lane but leaves it off (it doesn't play)") } },
            { "action" });

        tools.add (tool ("edit_session", "Change the session",
                         "Builds or changes the project: adds, duplicates, removes, renames and moves tracks and returns, and sets plug-ins, "
                         "routing, sends, mixer, channel EQ, automation, tempo and keys. Give every "
                         "change for one request in a single call, in order: they all land as ONE undo step in Lathe, or, if one "
                         "can't be made, none of them do (the reply says which and why). Plug-in placement is automatic unless "
                         "position is given: a note generator goes before the instrument it drives, an instrument before the "
                         "effects. A MIDI track plays one instrument. A track whose input is another track gets monitoring In so "
                         "it plays without being armed.\n"
                         "Routing a note generator into an instrument, two ways: on one track, "
                         "{\"action\":\"add_track\",\"kind\":\"midi\",\"name\":\"Arp\",\"plugins\":[\"<generator>\",\"<instrument>\"]} "
                         "(simplest), or on two, so the generator's notes can be recorded or drive several instruments: "
                         "a MIDI track with the generator, a MIDI track with the instrument, then "
                         "{\"action\":\"set_input\",\"track\":\"<instrument track>\",\"from_track\":\"<generator track>\"}. "
                         "A reverb return: {\"action\":\"add_track\",\"kind\":\"return\",\"name\":\"Verb\",\"plugins\":[\"Reverb\"]}, "
                         "then set_send from each track. Lathe's own effects start 100% wet on a return.\n"
                         "duplicate_track copies an audio or MIDI track just below it (plug-ins with their settings, clips, sends, "
                         "EQ, automation; not armed), as \"<name> Copy\" unless name is given.\n"
                         "Every track, return and the master has a six-band channel EQ (low cut, low shelf, bell 1, bell 2, high "
                         "shelf, high cut), after its plug-ins unless it was moved in among them (describe_track shows what's "
                         "active and where it sits). set_eq changes one band: "
                         "{\"action\":\"set_eq\",\"track\":\"Guitar\",\"band\":\"bell 1\",\"freq_hz\":300,\"gain_db\":-3,\"q\":1.4} "
                         "or {\"action\":\"set_eq\",\"track\":\"Vocal\",\"band\":\"low cut\",\"freq_hz\":100}. Changing a band "
                         "switches it on. Prefer this to adding an EQ plug-in for corrective cuts. \"before\" moves the EQ in the chain: "
                         "{\"action\":\"set_eq\",\"track\":\"Master\",\"before\":\"Mastering\"}. On the master, put the EQ "
                         "before Mastering (or any limiter) for tonal moves on the whole mix: after it, a boost can push the "
                         "output past the limiter's ceiling. On a MIDI track it can't go before the instrument.\n"
                         "The key lane says what key the song is in, bar by bar; Lathe's Play Along window shows the person "
                         "where those notes are on guitar, bass, ukulele and keyboard so they can jam along. set_keys replaces "
                         "the lane (or a range of it): {\"action\":\"set_keys\",\"keys\":[{\"bar\":1,\"key\":\"A minor pentatonic\"},"
                         "{\"bar\":17,\"key\":\"C major\"}]}. An empty list clears it. With \"track\", a track gets keys of its "
                         "own, for a part that plays in a different key or mode from the band (a solo in D dorian over a D "
                         "minor song); it follows the song's key until its first one, and an empty list puts it back on the "
                         "song's. Play Along can follow that track. Most parts don't need one: a bass playing roots is still "
                         "in the song's key. Work the keys out from the notes "
                         "(get_notes; convert_to_midi for audio) and pick the scale a player would improvise with: minor "
                         "pentatonic or blues over a minor blues-rock riff, the full major or minor scale when the melody "
                         "uses all seven notes.\n"
                         "Automation moves a control over the song: a fade-out, a vocal ride, a guitar louder only in the "
                         "solo, a pan sweep, a part muted for a verse, more reverb send on the last chorus. Every track, "
                         "return and the master can have lanes for volume, pan and mute (not the master's mute), and tracks for "
                         "each send. set_automation writes one: "
                         "{\"action\":\"set_automation\",\"track\":\"Master\",\"lane\":\"volume\",\"from_bar\":65,\"to_bar\":69,"
                         "\"start\":0,\"end\":\"-inf\",\"shape\":\"curve\",\"bend\":-0.4} (a fade-out), or with points: "
                         "{\"action\":\"set_automation\",\"track\":\"Lead\",\"lane\":\"volume\",\"from_bar\":33,\"to_bar\":41,"
                         "\"points\":[{\"bar\":33,\"value\":-2},{\"bar\":40.75,\"value\":-2},{\"bar\":41,\"value\":-6}]}. "
                         "Values are in the control's own units (dB, pan -1 to 1). With from_bar and to_bar only that stretch "
                         "changes and the rest of the lane plays as before; without them the points replace the whole lane. "
                         "Before its first point a lane holds that value, so start a ride with a point where it should begin. "
                         "While a lane plays, it sets its control and the fader follows it: reach for a lane when a level should "
                         "change during the song, and set_mixer when it shouldn't. clear_automation takes lanes away (the "
                         "control's own setting plays again). describe_track lists a track's lanes and points; a lane the "
                         "person overrode by moving its control (or turned off) is marked, and renders play what they hear.\n"
                         "An LFO region makes part of a lane move by itself: a waveform riding on the lane's line, the drawn "
                         "value its centre, clamped to the control's range. A tremolo, an auto-pan, a filter wobble over a "
                         "rising sweep (draw the rise with set_automation, then put an LFO over it), a mute stutter (a square "
                         "on mute; switches and mute snap to their steps). set_lfo adds one: "
                         "{\"action\":\"set_lfo\",\"track\":\"Pad\",\"lane\":\"plugin:Poly Synth/Cutoff\",\"from_bar\":17,\"to_bar\":25,"
                         "\"wave\":\"triangle\",\"rate\":\"1/8\",\"depth\":40}; with \"lfo\" \"edit\", \"remove\", \"flatten\" or "
                         "\"reroll\" it changes one (describe_track lists them under each lane's \"lfos\"). It plays the same "
                         "every time: loops restart it in phase and renders match playback.\n"
                         "The song's tempo can change over time, in steps or gradually, on one Tempo lane for the whole song (no "
                         "track has its own). set_tempo_changes writes it, a new tempo from each point on: "
                         "{\"action\":\"set_tempo_changes\",\"points\":[{\"bar\":1,\"value\":120},{\"bar\":33,\"value\":128}]}, or a gradual "
                         "change: {\"action\":\"set_tempo_changes\",\"from_bar\":57,\"to_bar\":61,\"start\":128,\"end\":90}. Without "
                         "from_bar and to_bar, points replace the whole lane; what the song played before the first one is kept. "
                         "clear_tempo_changes takes them away, all or from_bar to to_bar. MIDI, the metronome, automation and audio "
                         "that follows the song's tempo all follow; other audio plays at its own speed and covers more or fewer "
                         "bars. describe_session lists them (tempo_changes).\n"
                         "Volume, pan, send levels, the EQ and automation are part of the undo step; mute, solo, monitoring "
                         "and arm change live and aren't.",
                         schema ({ { "changes", object ({ { "type", "array" }, { "items", change },
                                                          { "description", "The changes, applied in order" } }) } },
                                 { "changes" }),
                         false, true));
    }

    {
        auto unsaved = prop ("string", "If the open project has unsaved changes: \"save\" them first (it must have been saved "
                                       "before), or \"discard\" them. Without it, unsaved changes stop the call. Ask the person "
                                       "before discarding anything");
        tools.add (tool ("new_project", "New project",
                         "Starts a new project, like File > New: empty (an audio track and a MIDI track) or from one of the "
                         "person's templates by name. It replaces the open project, so unsaved changes stop it unless "
                         "\"unsaved\" says what to do. The new project is Untitled until save_project gives it a name.",
                         schema ({ { "template", prop ("string", "A template's name (File > New from Template lists them)") },
                                   { "unsaved", unsaved } }),
                         false, true));
        tools.add (tool ("open_project", "Open a project",
                         "Opens a project, like File > Open: by name from the projects folder (exact, or a unique part of it), "
                         "or by path. Without either it lists the projects, newest first. It replaces the open project, so "
                         "unsaved changes stop it unless \"unsaved\" says what to do.",
                         schema ({ { "name", prop ("string", "A project in the projects folder") },
                                   { "path", prop ("string", "Or the .lathe file (or its folder) anywhere") },
                                   { "unsaved", unsaved } }),
                         false, true));
    }
    tools.add (tool ("save_project", "Save the project",
                     "Saves the open project. Without a name it saves where it is (Cmd/Ctrl+S); a project that's never been "
                     "saved needs one. With a name it's saved as a new project, Name/Name.lathe in the projects folder, with "
                     "its own Audio folder (audio it uses is copied in), like File > Save As. It never saves over another project.",
                     schema ({ { "name", prop ("string", "Save as a new project with this name") } }),
                     false));
    tools.add (tool ("export_audio", "Export audio",
                     "Renders the song to audio files (WAV unless another format is asked for), like File > Export: the mix, and stems (a file per track and return) if "
                     "asked. From the start to the end of the last clip unless bars are given. Lathe stops playing first. "
                     "Files go in the project's Exports folder; the reply lists them with each one's length and, for the mix, "
                     "its peak, true peak and integrated loudness (LUFS), so you can check the level.",
                     schema ({ { "from_bar", prop ("number", "First bar (1-based)") },
                               { "to_bar", prop ("number", "Where it ends (the bar it stops at)") },
                               { "mix", prop ("boolean", "The stereo mix (default true)") },
                               { "stems", prop ("boolean", "A file per track and return (default false)") },
                               { "format", prop ("string", "wav (default), aiff, flac (lossless, about half the size), mp3 or ogg "
                                                           "(both lossy: for sharing, not for mastering or further editing)") },
                               { "bit_depth", prop ("integer", "wav, aiff, flac: 16, 24 (default) or 32 (float, wav only)") },
                               { "kbps", prop ("integer", "mp3: 320 (default), 256, 192 or 128. ogg: 128 to 320, on average") },
                               { "folder", prop ("string", "Optional: a full path to export into (e.g. ~/Desktop/Mixes), only when the "
                                                           "person asks for a place. Default: a new folder in the song's Exports folder. "
                                                           "Files already there are never replaced.") },
                               { "tail_seconds", prop ("number", "Time after the end for reverb and delay tails, 0 to 30 (default 2)") } }),
                     false));
    tools.add (tool ("analyze_mix", "Listen to the mix",
                     "Renders bars of the song offline (nothing plays; nothing is written) and measures what you'd check by "
                     "ear when mixing. The mix: peak, true peak, integrated loudness (LUFS), crest factor, balance across "
                     "seven frequency bands, stereo width and correlation (also below 250 Hz). Each section: its loudness and "
                     "the loudest tracks. Each track and return: its loudness (LUFS) and level while it plays, its share of the "
                     "tracks' loudness (K-weighted, as ears and meters hear it, not raw energy, which the bass always wins), the "
                     "bars it plays in, where most of its energy is, and its stereo width. Masking: pairs of tracks loud in the "
                     "same band at the same time, within 6 dB of each other, and for how much of the time. Plus notes on "
                     "anything measurably off (clipping, true peak above -1 dBTP, a wide or out-of-phase low end). The loop if "
                     "it's on, else the whole song, unless bars are given. Use it after changing a mix to check the change. "
                     "To act on masking, cut one of the pair where they collide with edit_session's set_eq. "
                     "To compare the mix with an earlier version of itself or a reference track, use compare_mix.",
                     schema ({ { "from_bar", prop ("number", "First bar (1-based)") },
                               { "to_bar", prop ("number", "Where it ends (the bar it stops at)") },
                               { "section_bars", prop ("integer", "Bars per entry in sections (default 4)") } }),
                     true));
    tools.add (tool ("compare_mix", "Compare the mix with before and a reference",
                     "Lathe's Compare window keeps up to three versions to switch between while they play in step: Before "
                     "(the mix as it was when someone marked it), Now (the mix as it is) and a Reference (a finished track the "
                     "person chose). Each is measured like analyze_mix's mix: integrated loudness, true peak, crest, width, "
                     "correlation and balance across seven bands. With mark_before, Lathe renders the mix now as Before: do it "
                     "before changing a mix, so the person can hear what you did by switching between them. Without it, Lathe "
                     "renders Now (over Before's bars, if there's a Before) and replies with every version's numbers and a summary "
                     "of what changed and how both stand against the reference. The person picks the reference in the window; "
                     "the reply says if there's none. Renders over the loop if it's on, else the whole song.",
                     schema ({ { "mark_before", prop ("boolean", "true: render the mix as it is now as Before (default false: render Now and compare)") } }),
                     false));
    tools.add (tool ("get_plugin_params", "Get a plug-in's settings",
                     "Every setting a plug-in on a track publishes (Lathe's own devices and VST3s): number, name, id, the "
                     "current value as the plug-in shows it, and either its choices (a menu or a switch) or its range "
                     "(min, max and unit). Use search to find one in a plug-in with hundreds.",
                     schema ({ { "track", prop ("string", "Track, return or \"Master\": name or id") },
                               { "plugin", prop ("string", "The plug-in on it: name or 1-based position in the chain") },
                               { "search", prop ("string", "Only settings whose name or id contains this") } },
                             { "track", "plugin" }),
                     true));
    {
        auto param = schema ({
            { "param", object ({ { "type", var (Array<var> { "string", "integer" }) },
                                 { "description", "The setting: its name, id or number from get_plugin_params" } }) },
            { "value", object ({ { "type", var (Array<var> { "number", "string", "boolean" }) },
                                 { "description", "A number in the setting's own units (Hz, dB, %, seconds; min to max), "
                                                  "one of its choices by name (\"Simple 808\"), or true/false for a switch" } }) },
            { "normalized", prop ("number", "Instead of value: 0 to 1 across the setting's whole range") } },
            { "param" });
        tools.add (tool ("set_plugin_params", "Change a plug-in's settings",
                         "Turns a plug-in's knobs, flips its switches and picks from its menus: Lathe's own devices (a Drums kit, "
                         "a synth's wave) and VST3s. Give every change for one plug-in in one call; if one can't be made, none are. "
                         "Each change happens at once, as if turned by hand, and like a knob in Lathe it isn't an undo step: the "
                         "reply gives each old value, so it can be put back. Check names and ranges with get_plugin_params first.",
                         schema ({ { "track", prop ("string", "Track, return or \"Master\": name or id") },
                                   { "plugin", prop ("string", "The plug-in on it: name or 1-based position in the chain") },
                                   { "params", object ({ { "type", "array" }, { "items", param },
                                                         { "description", "The settings to change, in order" } }) } },
                                 { "track", "plugin", "params" }),
                         false));
    }

    {
        auto any = [] (const char* description)
        {
            return object ({ { "type", var (Array<var> { "string", "integer" }) }, { "description", description } });
        };
        tools.add (tool ("drum_sampler", "Load samples and kits on a Drum Sampler",
                         "Lathe's Drum Sampler (a built-in instrument; add it with edit_session add_plugin \"Drum Sampler\" on a MIDI "
                         "track) has 16 pads, one sample each, on Lathe's drum notes: Kick C1 (36), Snare D1 (38), Rim 37, Clap 39, "
                         "Closed hat 42, Pedal hat 44, Open hat 46, Tambourine 54, Low/Mid/High tom 41/45/48, Cowbell 56, Crash 49, "
                         "Ride 51, Kick 2 35 and Snare 2 40, so write_notes' drum grids (kick, snare, hat...) play it as they play Drums. "
                         "Actions: load_sample (pad, path: a WAV, AIFF, FLAC, MP3 or Ogg file up to 30 seconds or 25 MB; Lathe copies it "
                         "into the project so it saves and shares with the song), clear_pad (pad), set_pad (pad, controls), copy_pad "
                         "(pad, to: its sample and controls), load_kit (name: replaces every pad), save_kit (name: every pad's sample "
                         "and controls, into Lathe's Kits folder) and list_kits (the starter kits Simple 909 and Simple 808, rendered "
                         "from Lathe's own Drums, and saved ones). Each change is one undo step. describe_track shows every pad: its "
                         "note, sample, length and controls.",
                         schema ({ { "track", prop ("string", "The MIDI track with the Drum Sampler: name or id") },
                                   { "action", prop ("string", "load_sample, clear_pad, set_pad, copy_pad, load_kit, save_kit or list_kits") },
                                   { "plugin", any ("Which Drum Sampler, if the track has more than one: its name or 1-based position. Default: the first") },
                                   { "pad", any ("The pad: 1 to 16, a drum name (kick, snare, rim, clap, hat, phat, ohat, tamb, ltom, mtom, "
                                                 "htom, cowbell, crash, ride, \"Kick 2\", \"Snare 2\") or its note (36, \"C1\")") },
                                   { "to", any ("copy_pad: the pad to copy onto") },
                                   { "path", prop ("string", "load_sample: the sample's full path") },
                                   { "name", prop ("string", "load_kit, save_kit: the kit's name") },
                                   { "controls", object ({ { "type", "object" }, { "description",
                                       "set_pad: control -> value. tune (semitones, -24 to 24), cents (-100 to 100), start and end (where "
                                       "in the sample, 0 to 1 or \"25%\"), attack (ms), decay (ms or \"full\": the whole sample), mode "
                                       "(\"one-shot\" or \"gate\": stops when the note ends), cutoff (Hz, \"2 kHz\" or \"open\"), "
                                       "resonance and velfilter (0 to 1 or \"40%\": softer notes darker), level (dB, -36 to +12), pan "
                                       "(-1 left to 1 right), reverse (true/false), choke (a group 1 to 8 whose pads cut each other "
                                       "off, or 0 for none: the hats are in group 1)" } }) } },
                                 { "track", "action" }),
                         false));
        tools.add (tool ("keys_sampler", "Load a sample on a Keys Sampler and set it up",
                         "Lathe's Keys Sampler (a built-in instrument; add it with edit_session add_plugin \"Keys Sampler\" on a MIDI "
                         "track) plays one sample across the keyboard: each note is the sample repitched from its root note (the note "
                         "it plays as recorded), between the lowest and highest keys. It has start and end points, a loop (so held "
                         "notes sustain) with a crossfade, an amp envelope, a low-pass filter with its own envelope, tune and fine, how "
                         "much velocity changes the level, glide and Poly or Mono, and an output level. Actions: load_sample (path: a "
                         "WAV, AIFF, FLAC, MP3 or Ogg file up to 60 seconds or 50 MB; Lathe copies it into the project so it saves and "
                         "shares with the song, and guesses its root note from its pitch), clear, set (controls, and/or preset: Init, "
                         "Keys, Pad, Pluck, Swell, Mono Lead or Mono Bass, which set the sound but not the sample, root, keys or loop) "
                         "and get (the sample, root, keys and every control). Each change is one undo step; every control is also a "
                         "plug-in parameter, so set_automation works on it. describe_track shows it too.",
                         schema ({ { "track", prop ("string", "The MIDI track with the Keys Sampler: name or id") },
                                   { "action", prop ("string", "load_sample, clear, set or get") },
                                   { "plugin", any ("Which Keys Sampler, if the track has more than one: its name or 1-based position. Default: the first") },
                                   { "path", prop ("string", "load_sample: the sample's full path") },
                                   { "preset", prop ("string", "set: a preset to start from (Init, Keys, Pad, Pluck, Swell, Mono Lead, Mono Bass)") },
                                   { "controls", object ({ { "type", "object" }, { "description",
                                       "set: control -> value, in its own units. root, low, high: notes by name, C3 = middle C (\"A2\", "
                                       "\"F#4\") or number 0-127; root \"guess\" guesses it again from the sample's pitch. start, end, "
                                       "loop_start, loop_end: where in the sample, 0 to 1 or \"25%\". loop: true/false. crossfade: 0 to 0.5 "
                                       "of the loop. attack, decay, release: ms or \"1.5 s\". sustain: 0 to 1. cutoff: Hz, \"2 kHz\" or "
                                       "\"open\". resonance: 0 to 1. filter_env: -1 to 1 (how far the filter envelope moves the cutoff, up "
                                       "to six octaves down or up). filter_attack, filter_decay, filter_release: ms. filter_sustain: 0 to 1. "
                                       "tune: semitones, -48 to 48. fine: cents, -100 to 100. velocity: 0 to 1 (0: every note at the same "
                                       "level). glide: ms or \"off\" (Mono only). voices: \"poly\" or \"mono\". level: dB, -24 to +6." } }) } },
                                 { "track", "action" }),
                         false));
        tools.add (tool ("drum_pattern", "Read and write a drum part as steps",
                         "A MIDI clip's drum part as a step grid, as Lathe's Drum Sequencer shows it: one lane per drum, one character "
                         "per step (. rest, x hit at velocity 100, X accent 120, o ghost 45, 1-9 velocity 14 to 127). On a track whose "
                         "instrument is a Drum Sampler the lanes are its 16 pads, named after their samples; otherwise Lathe's drum notes "
                         "(kick, snare, rim, clap, hat, phat, ohat, tamb, ltom, mtom, htom, cowbell, crash, ride), plus any other note the clip "
                         "uses. It edits the clip's notes in place (the same notes the piano roll and get_notes show), lane by lane. "
                         "Actions: get (every lane's steps, its chances where any hit plays by chance, plus notes off the grid); set (lanes: "
                         "lane -> steps; each named lane is replaced in the whole clip, its steps looping to fill it; other lanes stay "
                         "unless clear_others; and/or chance: lane -> how likely its hits are to play each time round; and/or lengths: "
                         "lane -> its own length in steps, for polyrhythms; one undo step); "
                         "randomize (lanes: a list; rolls each a new part that suits the drum, like the Drum Sequencer's dice; "
                         "density sparse, medium or busy; one undo step); "
                         "mute (mute and solo: lists of lanes to silence while the person listens: not saved, ends when the clip editor "
                         "closes; empty lists unmute); set_view (view: drum_sequencer, piano_roll or auto: which editor the track's clips "
                         "open in, saved with the song). To write a new part over bars, use write_notes' drum grids.",
                         schema ({ { "track", prop ("string", "The MIDI track: name or id") },
                                   { "action", prop ("string", "get (default), set, randomize, mute or set_view") },
                                   { "clip", prop ("integer", "The clip's id (describe_track lists them). Default: the track's only MIDI clip") },
                                   { "bar", prop ("number", "Or a bar the clip is in") },
                                   { "resolution", prop ("string", "How long a step is: 1/16 (default), 1/8, 1/32, 1/4, 1/8T or 1/16T") },
                                   { "lanes", object ({ { "type", var (Array<var> { "object", "array" }) }, { "description",
                                       "set: lane -> steps, e.g. {\"kick\": \"x... x... x... x...\", \"snare\": \".... x... .... x...\"}. "
                                       "A lane is a pad number (1-16, Drum Sampler), a drum name, a pad label or sample name, or a note "
                                       "(\"C1\", 36). Spaces and | are ignored; \"....\" clears a lane. randomize: a list of lanes" } }) },
                                   { "chance", object ({ { "type", "object" }, { "description",
                                       "set: lane -> chance. A percentage (50 or \"50%\") for every hit in the lane, or steps like the "
                                       "lanes' (x always, 1-9 10% to 90%, . leave as it is), e.g. {\"hat\": \"x5x5 x5x5\"}. "
                                       "Each time round, a hit plays with that chance" } }) },
                                   { "lengths", object ({ { "type", "object" }, { "description",
                                       "set: lane -> its own length in steps (\"clip\": the whole clip again). Its first steps then repeat "
                                       "through the clip, for polyrhythms: {\"hat\": 3, \"rim\": 5} against a 16-step kick. Later writes "
                                       "to that lane keep repeating its first pass" } }) },
                                   { "clear_others", prop ("boolean", "set: also clear every lane not given (default false)") },
                                   { "density", prop ("string", "randomize: sparse, medium (default) or busy") },
                                   { "seed", prop ("integer", "randomize: the same seed rolls the same parts") },
                                   { "mute", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) },
                                                       { "description", "mute: the lanes to mute. randomize: use lanes instead" } }) },
                                   { "solo", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) },
                                                       { "description", "mute: the lanes to solo (only they play)" } }) },
                                   { "view", prop ("string", "set_view: drum_sequencer, piano_roll or auto") } },
                                 { "track" }),
                         false));
        tools.add (tool ("looper", "Loops with layers: settings, layers, play and stop",
                         "Lathe's looper: an audio track with its looper on is a ring, which records what comes into the track (set_input gives it an "
                         "Input track or an interface input) and plays it round and round. A loop is a launch clip with layers, each its own "
                         "recording. Every loop has its own length, so loops of different lengths drift against each other and meet again. "
                         "Only the person records: you can set a ring up, and work on what's been recorded, but not start a recording or a "
                         "layer. The person plays it in the Loop view (the Looper button; keys 1 to 8 are the rings). Actions: setup (makes the Input track and "
                         "the rings, or takes an existing track as the Input; rings already there stay); get (every ring: what it's doing, its settings for the next recording, and its loops with their "
                         "layers); set (track: turn its looper on or off, and what its next recording is: bars, beats_in_bar, free, once, "
                         "start_on_sound, sensitivity_db; and the knobs under it, its Loop Effects: filter, echo, space and fade. Fade makes what's already in the loop quieter each "
                         "time round while the person adds a layer, never while it just plays; without a track, the song's own settings: loops_start_on and then_add); set_loop (a "
                         "loop's half_speed, reverse and once); set_layer (layer: its gain_db, muted, or remove); undo and redo (takes off the "
                         "newest layer, or brings it back); clear (removes the loop); play and stop (play starts the song if it's stopped; "
                         "these aren't undo steps). Every other change is one undo step, except the four knobs: as with any device, only adding Loop Effects to the ring is, so the reply says what they were before. In a song with tempo changes only Free loops can be recorded. "
                         "From loops to a song: keep_scene (copies what's playing into a new scene, name optional, or over an existing one with scene; the person carries on and it stays as it was); "
                         "split_layers (each layer of a loop onto a ring of its own); fold (records track and the playing rings in with, or all of them, into one loop on "
                         "track, which frees the others; it happens in real time, once round until they all meet again, so it needs the song playing); load_clip (puts a "
                         "copy of an audio clip from the arrangement or the Launch view on the ring: from_track, and clip or from_scene); to_arrangement (a copy of a ring's loop on its track's arrangement, at bar or the start marker). Printing the rings onto "
                         "tracks is a recording, so the person does it: R or Print in the Looper.",
                         schema ({ { "action", prop ("string", "get (default), setup, set, set_loop, set_layer, undo, redo, clear, play, stop, keep_scene, split_layers, fold, load_clip or to_arrangement") },
                                   { "bar", prop ("number", "to_arrangement: where (1-based; default the start marker)") },
                                   { "name", prop ("string", "keep_scene: the scene's name (Verse, say)") },
                                   { "with", object ({ { "type", "array" }, { "items", object ({ { "type", "string" } }) }, { "description", "fold: the rings that go into track (default: every other one that's playing)" } }) },
                                   { "from_track", prop ("string", "load_clip: the track the clip is on") },
                                   { "clip", prop ("integer", "load_clip: an arrangement clip's id") },
                                   { "from_scene", prop ("integer", "load_clip: a launch clip, by its scene's row") },
                                   { "track", prop ("string", "The ring's track: name or id. setup: an existing track (an instrument, say) to be the Input") },
                                   { "scene", prop ("integer", "Which of the track's loops, by its scene's row (1 is the top). Default: the one playing, or its first") },
                                   { "on", prop ("boolean", "set: the track's looper on or off (off keeps its loops)") },
                                   { "bars", any ("set: \"auto\" (closed by a tap, on a bar) or 1, 2, 3, 4, 8, 16 or 32, which close by themselves") },
                                   { "beats_in_bar", prop ("integer", "set: 1 to 32, for this ring (default 4)") },
                                   { "free", prop ("boolean", "set: off the grid: starts at once and ends exactly where it's tapped, down to 20 ms") },
                                   { "rings", prop ("integer", "setup: how many rings, 1 to 8 (default 5)") },
                                   { "input", prop ("integer", "setup: the interface input the new Input track listens to, 1 is the first (default 1)") },
                                   { "stereo", prop ("boolean", "setup: that input and the next as a pair") },
                                   { "once", prop ("boolean", "set, set_loop: plays once a tap instead of round and round") },
                                   { "start_on_sound", prop ("boolean", "set: recording starts when it hears something, after the person taps") },
                                   { "sensitivity_db", prop ("number", "set: how loud that has to be, -60 to 0 dB (default -30)") },
                                   { "filter", prop ("number", "set: -100 (dark) to 100 (thin), 0 is off") },
                                   { "echo", prop ("number", "set: 0 to 100, echoes in time with the song") },
                                   { "space", prop ("number", "set: 0 to 100, a big room") },
                                   { "fade", prop ("number", "set: 0 to 50, the percent older layers lose each time round while a layer is added") },
                                   { "loops_start_on", prop ("string", "set without a track: where loops start: none, 1/4 (a beat), 1 bar (default), 2 bars or 4 bars") },
                                   { "then_add", prop ("boolean", "set without a track: after a loop is recorded, go straight on adding a layer") },
                                   { "half_speed", prop ("boolean", "set_loop: half as fast and an octave down") },
                                   { "reverse", prop ("boolean", "set_loop: backwards") },
                                   { "layer", prop ("integer", "set_layer: which, 1 is the first recorded") },
                                   { "gain_db", prop ("number", "set_layer: -60 to 12 dB") },
                                   { "muted", prop ("boolean", "set_layer: silent, but kept") },
                                   { "remove", prop ("boolean", "set_layer: take it out of the loop (the last one left can't be: use clear)") } }, {}),
                         false));
        tools.add (tool ("launch_view", "Launch clips: slots, scenes and launching",
                         "Lathe's Launch view is a grid of clip slots: a column per audio or MIDI track, a row per scene. Launch clips "
                         "are separate from the arrangement: launching one plays it on its track (looping, or once) in time with the "
                         "song, and silences that track's arrangement until back_to_arrangement. A launch lands on the next quantize "
                         "point (the song's launch quantize, 1 bar by default, or the clip's own); launching a scene launches its whole "
                         "row and stops tracks whose slot in that row is empty. A clip can have follow actions: after a time (its length "
                         "by default) do \"then\" (stop, again, next, previous, first, last, or clip N: row N on the same track), or with "
                         "a chance do \"or\" instead (e.g. then next, or again, chance 75: 3 times in 4 it moves on). Actions: get (the "
                         "grid: scenes, every track's slots and what each plays now, and its input, MIDI input channel and monitoring, as the "
                         "view's input row shows them: set_input changes them, e.g. tracks on one MIDI device with channels 1, 2, 3 and 4 "
                         "split a 4-track sequencer); set_clip (scene and track: pattern + length_bars "
                         "writes notes in write_notes' notation into a MIDI slot; from_clip copies an arrangement clip in; from_scene "
                         "(and from_track) copies another slot's clip, or moves it with move; to_bar copies the slot onto the "
                         "arrangement; clear empties it; length_bars or name alone changes just that. get_notes, drum_pattern, "
                         "clip_tempo_pitch and export_midi work on a launch clip too, by its clip id); set_launch (a slot's quantize, loop, then, or, chance, after, "
                         "then_clip, or_clip, colour; with no track, quantize sets the song's launch quantize); scenes (op add, remove, "
                         "rename, move or duplicate); launch (launch: slot, scene, stop, stop_all or back_to_arrangement; starts the "
                         "transport if it's stopped). Changes are one undo step each; launching isn't a change to the song. Only the "
                         "person records into slots, and only the person presses Record: while they record, what's launched (by "
                         "them or by you) goes onto the arrangement as clips when the recording stops, on the armed tracks (or every "
                         "track when none is armed; get says recording_launches). surfaces: the control surfaces plugged in (APC mini mk2, APC Key "
                         "25 mk2, Launchpad Pro MK3): op get lists them with their session box (the tracks and scenes their pads show), on / off switches one "
                         "(as Settings > Control surfaces), move_box moves its box (track: its first track, scene: its first row).",
                         schema ({ { "action", prop ("string", "get (default), set_clip, set_launch, scenes, launch or surfaces") },
                                   { "surface", prop ("string", "surfaces: which surface (its name or id) when more than one is connected") },
                                   { "track", prop ("string", "The track: name or id") },
                                   { "scene", any ("The scene: its row (1 is the top) or its name") },
                                   { "pattern", prop ("string", "set_clip: notes in write_notes' notation (MIDI tracks), from the start of the clip") },
                                   { "length_bars", prop ("number", "set_clip with pattern: the clip's length in bars (default 1). Without one: how long the slot's clip is, so how long its loop is") },
                                   { "name", prop ("string", "set_clip: the clip's name. scenes add/rename: the scene's name") },
                                   { "from_clip", prop ("integer", "set_clip: an arrangement clip to copy into the slot, on this track or from_track (describe_track lists them)") },
                                   { "from_scene", any ("set_clip: copy the clip from this scene's slot (its row or name)") },
                                   { "from_track", prop ("string", "set_clip with from_scene or from_clip: the track to copy it from (default: the same track)") },
                                   { "move", prop ("boolean", "set_clip with from_scene: move the clip instead of copying it") },
                                   { "to_bar", prop ("number", "set_clip: copy the slot's clip onto the track's arrangement at this bar") },
                                   { "clear", prop ("boolean", "set_clip: empty the slot") },
                                   { "quantize", prop ("string", "set_launch: song (the clip follows the song), none, 1/16, 1/8, 1/4, 1/2, 1 bar, 2 bars, 4 bars or 8 bars") },
                                   { "loop", prop ("boolean", "set_launch: loop (default) or play once") },
                                   { "then", prop ("string", "set_launch: the follow action: none, stop, again, next, previous, first, last or clip (with then_clip)") },
                                   { "or", prop ("string", "set_launch: the other follow action, taken when \"then\" doesn't win the chance") },
                                   { "chance", prop ("number", "set_launch: how likely \"then\" is, 0 to 100 (%). Default 100, or 50 when \"or\" is given") },
                                   { "after", any ("set_launch: when the follow action happens: beats (8) or \"2 bars\"; 0 = the clip's length") },
                                   { "then_clip", prop ("integer", "set_launch: the row \"then clip\" launches") },
                                   { "or_clip", prop ("integer", "set_launch: the row \"or clip\" launches") },
                                   { "colour", prop ("string", "set_launch: the slot's colour, \"#e0a040\", or \"track\" for the track's") },
                                   { "op", prop ("string", "scenes: add, remove, rename, move or duplicate. surfaces: get (default), on, off or move_box") },
                                   { "at", prop ("integer", "scenes add: the row to put it at (default: the bottom)") },
                                   { "to", prop ("integer", "scenes move: the row to move it to") },
                                   { "launch", prop ("string", "launch: slot (track and scene; the default with a track), scene (the default without), stop (a track), stop_all or back_to_arrangement") } },
                                 {}),
                         false));
        tools.add (tool ("controller_map", "Controller maps and song mappings",
                         "MIDI controllers in Lathe (docs/controllers.md), as Settings > Control surfaces does them. Each MIDI input port is a "
                         "controller that can use a map: a built-in one (APC mini mk2, APC Key 25 mk2, Launchpad Pro MK3), one of the "
                         "person's own (files in Documents/Lathe/Controllers, kept on this computer, not in songs) or none. A map lists "
                         "controls: the MIDI message each sends (note or CC, channel, number; a grid of pads is one control with columns, "
                         "rows, column_step and row_step), its kind (button, fader, knob, or endless for a knob that sends steps) and the "
                         "action it runs (list gives every action; tracks and rows go by position in the session box, e.g. {\"do\": "
                         "\"volume\", \"track\": 3} is whatever track is third in the box, so one map works in every song), with optional "
                         "lights ({\"off\": 0, \"clip\": 1, \"playing\": 2, \"queued\": 3, \"recording\": 4}: the value sent back "
                         "for each state). While a map of their own is on, only its controls are kept from tracks. Actions: list "
                         "(controllers plugged in and their maps, every map, files that couldn't be read, the actions), get (a map's "
                         "controls in words and as its file), set_control (map + control as in a map file; index replaces that control; "
                         "a control already on those messages is refused unless replace is true: ask the person first), clear_control "
                         "(index, or midi/channel/number), looper_layout (on or off, for the controllers with one: their pads become the Looper's rings, "
                         "their faders the rings' volumes; it also follows the Looper on and off screen; a map's control can have \"looper\": an action, or one for each row "
                         "of a grid), new_map (for a port, empty or copy_of another map, e.g. a built-in one, which "
                         "can't be changed itself), delete_map, assign (port + map, or \"none\"). song_mappings: a control tied to one "
                         "exact setting in the open song (a track's volume, pan, mute, solo, arm, send, or a plug-in parameter; on a looper "
                         "ring's track, loop_ring (its button: tap, hold, double-tap), loop_undo, loop_redo, loop_stop, loop_half_speed or loop_reverse, and for a knob or fader loop_filter, loop_echo, loop_space or loop_fade), saved in "
                         "the song and winning over the map's action for that control while the song is open: op get, set (controller, "
                         "midi, channel, number, kind, track, target, return for a send, plugin and param for a parameter) or clear (that "
                         "control, or all). Song mappings are undo steps; maps aren't (they're not in the song). Learning (move a control "
                         "to map it) needs hands on the controller, so only the person does it: Settings > Control surfaces > Map.",
                         schema ({ { "action", prop ("string", "list (default), get, set_control, clear_control, looper_layout, new_map, delete_map, assign or song_mappings") },
                                   { "on", prop ("boolean", "looper_layout: on (default) or off") },
                                   { "map", prop ("string", "The map: its id or name, or a port that uses it. Default: the one controller with a map") },
                                   { "port", prop ("string", "new_map, assign: the controller's MIDI input port (list shows them)") },
                                   { "name", prop ("string", "new_map: the map's name") },
                                   { "copy_of", prop ("string", "new_map: a map to copy (a built-in one, say)") },
                                   { "control", object ({ { "type", "object" }, { "description",
                                       "set_control: a control as in a map file, e.g. {\"label\": \"Knob 1\", \"midi\": \"cc\", \"channel\": 1, "
                                       "\"number\": 21, \"kind\": \"knob\", \"action\": {\"do\": \"pan\", \"track\": 1}} or a grid of pads "
                                       "{\"midi\": \"note\", \"number\": 36, \"columns\": 4, \"rows\": 4, \"column_step\": 1, \"row_step\": -4, "
                                       "\"action\": \"launch_slot\", \"lights\": {\"off\": 0, \"clip\": 1, \"playing\": 2, \"queued\": 3, \"recording\": 4}}" } }) },
                                   { "index", prop ("integer", "set_control: replace this control (1-based, as get numbers them). clear_control: the control to clear") },
                                   { "replace", prop ("boolean", "set_control: replace controls already on those messages (ask the person first)") },
                                   { "op", prop ("string", "song_mappings: get (default), set or clear") },
                                   { "controller", prop ("string", "song_mappings: the controller (its map's id or name, or its port). Default: the only one with a map") },
                                   { "midi", prop ("string", "song_mappings, clear_control: cc (default) or note") },
                                   { "channel", prop ("integer", "song_mappings, clear_control: 1-16 (default 1)") },
                                   { "number", prop ("integer", "song_mappings, clear_control: the note or CC number, 0-127") },
                                   { "kind", prop ("string", "song_mappings set: button, fader, knob (default for a CC) or endless") },
                                   { "track", prop ("string", "song_mappings set: the track (name or id; master for the master)") },
                                   { "target", prop ("string", "song_mappings set: volume, pan, mute, solo, arm, send or param; on a ring's track also loop_ring, loop_undo, loop_redo, loop_stop, loop_half_speed, loop_reverse, loop_filter, loop_echo, loop_space, loop_fade") },
                                   { "return", prop ("string", "song_mappings set with target send: the return track") },
                                   { "plugin", prop ("string", "song_mappings set with target param: the plug-in on the track (default: its only one)") },
                                   { "param", prop ("string", "song_mappings set with target param: the parameter's name (get_plugin_params lists them)") },
                                   { "all", prop ("boolean", "song_mappings clear: every song mapping") } },
                                 {}),
                         false));
    }

    {
        auto any = [] (const char* description)
        {
            return object ({ { "type", var (Array<var> { "string", "integer" }) }, { "description", description } });
        };
        tools.add (tool ("range", "Select, cut, copy, paste, delete or bounce a range of bars",
                         "Range selection in Lathe's arrangement (docs/arranging.md, \"Selecting a range\"), as the person does it by "
                         "dragging across bars on one or more tracks: a stretch of bars on some audio and MIDI tracks, holding the clips "
                         "in it (clips across its edges count in part) and the tracks' automation over it (points and LFO regions). "
                         "Actions: get (the range selected in Lathe now, what's in it, and what's on the range clipboard), select (shows "
                         "a range in Lathe: tracks, from_bar, to_bar; not an undo step), clear (deselects), copy (to the range "
                         "clipboard, which the person's Cmd/Ctrl+V pastes too), cut (copy, then delete), delete (takes everything in "
                         "the range out: clips there go, clips across an edge are split there, lane points there go with each lane "
                         "keeping its values at both edges, LFO regions are cut at the edges; nothing moves up to fill the gap), paste "
                         "(the range clipboard at at_bar, default the selected range's start, else the start marker; its first track "
                         "onto `track`, default the selected range's first track, and the rest below it, each on a track of the same "
                         "kind; what was in those bars on those tracks is replaced, clips and the lanes the clipboard carries; a lane "
                         "for a control the track doesn't have is left out; afterwards the start marker sits at the pasted span's end, so the "
                         "next paste lines up after it, and nothing is selected) and bounce (renders what the range's tracks play over it, "
                         "as heard with just those tracks soloed, into a WAV in the project's Audio folder, exactly the range's length, "
                         "and loads it on a Drum Sampler pad or into a Keys Sampler: to_track with the sampler, or \"new\" for a new "
                         "MIDI track with one; sampler drum or keys; pad, default the first empty one. Drum Sampler pads take up to 30 "
                         "seconds or 25 MB, the Keys Sampler up to 60 seconds or 50 MB). Every action but get and select works on the "
                         "range given (tracks, from_bar, to_bar), or on the one selected in Lathe. Cut, delete, paste and bounce are "
                         "one undo step each.",
                         schema ({ { "action", prop ("string", "get (default), select, clear, copy, cut, delete, paste or bounce") },
                                   { "tracks", object ({ { "type", "array" }, { "items", any ("A track: name or id") },
                                                         { "description", "The range's tracks (audio or MIDI; names or ids), or [\"all\"]. "
                                                                          "Default: the range selected in Lathe" } }) },
                                   { "from_bar", prop ("number", "Where the range starts (1-based; 5.5 is half way through bar 5)") },
                                   { "to_bar", prop ("number", "Where it ends: from_bar 5, to_bar 7 is two bars") },
                                   { "at_bar", prop ("number", "paste: where the clipboard's start goes") },
                                   { "track", any ("paste: the track the clipboard's first track goes on") },
                                   { "to_track", any ("bounce: the track with the sampler, or \"new\" for a new MIDI track with one") },
                                   { "sampler", prop ("string", "bounce: drum or keys (default: whichever is on to_track; drum for \"new\")") },
                                   { "pad", any ("bounce onto a Drum Sampler: 1 to 16 or a drum name like \"kick\" (default: the first empty pad)") } },
                                 {}),
                         false));
    }

    tools.add (tool ("missing_files", "Find missing audio files and plug-ins",
                     "What the open song uses that isn't on this computer (File > Missing Files and Plug-ins in Lathe): audio files that "
                     "were moved or deleted, which are silent, and plug-ins that aren't installed, whose settings are kept. "
                     "Actions: get (what's missing and which tracks use it), search (looks for every missing audio file by name in a "
                     "folder and the folders in it, and puts the ones it's sure of back in the song; different files with the same name are left for "
                     "the person to pick), locate (one missing file is this one: file and found_at) and scan_plugins (looks for newly "
                     "installed plug-ins, and loads missing ones that turn up). A file from outside the song's folder is copied into "
                     "its Audio folder. Not undo steps; save the song to keep what was found. Only search folders the person named.",
                     schema ({ { "action", prop ("string", "get (default), search, locate or scan_plugins") },
                               { "folder", prop ("string", "search: the folder to look in, as a full path") },
                               { "file", prop ("string", "locate: the missing file's name, as get gives it") },
                               { "found_at", prop ("string", "locate: the full path of the audio file to use for it") } },
                             {}),
                     false));

    tools.add (tool ("measure_performance", "Measure CPU use",
                     "Plays part of the project for real and times every audio block, the way a CPU meter does: mean, "
                     "99th-percentile and peak load (share of each block's deadline; over 100% is a dropout), blocks that "
                     "missed the deadline, dropouts the interface reported, each track's own cost per block (heaviest "
                     "first, with its plug-ins), and the conditions (computer, CPU and cores, interface, buffer size). Bars default to the loop if it's on, else the first four. Takes about "
                     "`seconds` plus a short warm-up; Lathe is stopped first and the playhead goes back afterwards.",
                     schema ({ { "from_bar", prop ("number", "First bar to play (1-based)") },
                               { "to_bar", prop ("number", "Bar to stop at") },
                               { "seconds", prop ("number", "How long to measure, 2 to 20 (default 8). Short bars are played again until it's reached") } }),
                     false));
    tools.add (tool ("compare_processing_cores", "Compare 1 core with all cores",
                     "Measures the same bars with Lathe rendering on 1 core and on all cores (Auto), alternating "
                     "(1, all, 1, all) so a warming or throttling computer doesn't favour either, and returns both side by "
                     "side with the speed-up, every run, each track's cost, and the conditions. The Processing cores "
                     "setting is put back afterwards. Takes about 2 x rounds x seconds, plus warm-ups.",
                     schema ({ { "from_bar", prop ("number", "First bar to play (1-based)") },
                               { "to_bar", prop ("number", "Bar to stop at") },
                               { "seconds", prop ("number", "Seconds per run, 2 to 20 (default 6)") },
                               { "rounds", prop ("integer", "Rounds of 1 core + all cores, 1 to 3 (default 2)") } }),
                     false));

    tools.add (tool ("getting_started", "Getting Started checklist",
                     "Help > Getting Started: the checklist Lathe shows someone new, in the corner of its window. Its steps "
                     "tick themselves off when the person does them: played (play the welcome song), interface (Lathe hears "
                     "an audio interface's inputs), recorded (a first take), exported (a mix), and shared (pushed a song to "
                     "Lathe Cloud; optional). status says which are done and which is next, so you can walk someone through "
                     "Lathe; show and hide put the card on screen or close it; show_me does what the card's Show Me button "
                     "does for a step (points at the play, record or audio interface button, or opens Export or Share). "
                     "Only the person can do the steps themselves: recording needs them.",
                     schema ({ { "action", prop ("string", "status (the default), show, hide or show_me") },
                               { "step", prop ("string", "For show_me: played, interface, recorded, exported or shared") } }),
                     false));
    tools.add (tool ("stop", "Stop",
                     "Stops playback, like pressing Stop. If the person is recording, this finishes the recording and "
                     "keeps the take, exactly as the Stop button does. Only the person can start a recording; no tool does.",
                     schema ({}), false));
    return tools;
}

StringArray protocolVersions()
{
    return { "2025-06-18", "2025-03-26", "2024-11-05" };
}

String instructions()
{
    return "Lathe is a small DAW (digital audio workstation). These tools read the project that is open in Lathe, "
           "control its transport, and change it (edit_session: each call is one undo step the person can take back). "
           "They can also start, open and save projects and export audio; new_project and open_project replace the open "
           "project, so they won't throw away unsaved changes unless told to. Positions are in bars (1-based) and beats. A MIDI track's notes go through its "
           "plug-ins in order: a generator plug-in (one that makes its own notes, like an arpeggiator or a sequencer) "
           "comes before the instrument it drives. A MIDI track can take its notes from another MIDI track, and an "
           "audio track can take another track's sound; tracks that take their input from somewhere only hear it "
           "while armed or with monitoring set to In.";
}

var rpcResult (const var& id, const var& result)
{
    return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } });
}

var rpcError (const var& id, int code, const String& message)
{
    return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "error", object ({ { "code", code }, { "message", message } }) } });
}

var toolText (const String& text, bool isError)
{
    Array<var> content;
    content.add (object ({ { "type", "text" }, { "text", text } }));
    return object ({ { "content", content }, { "isError", isError } });
}

var withNote (const var& result, const String& note)
{
    auto copy = JSON::parse (JSON::toString (result, true));
    if (auto* content = copy["content"].getArray())
        content->add (object ({ { "type", "text" }, { "text", note } }));
    return copy;
}
} // namespace lathe::assistant
