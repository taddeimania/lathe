#pragma once

#include "ControlMap.h"

namespace lathe::control
{
/** The controller maps you made (docs/controllers.md): JSON files in Documents/Lathe/Controllers/,
    one per map, kept per computer (not in songs). They're only ever read as data: a bad file, or
    one from a newer Lathe, is left out with the reason (`problems`), and never run. */
class UserMaps
{
public:
    /** `dir`: where the maps are (the app: getControllersDir(); tests: a temporary folder). */
    explicit UserMaps (File dir);

    const File& getDirectory() const noexcept   { return dir; }
    /** Reads every .json file in the folder again. */
    void reload();

    const std::vector<std::shared_ptr<const Map>>& maps() const noexcept   { return list; }
    std::shared_ptr<const Map> find (const String& id) const;
    /** Files that weren't read, and why. */
    struct Problem { File file; String why; };
    const std::vector<Problem>& problems() const noexcept   { return trouble; }

    /** Writes a map (as <id>.json), replacing the one with its id. */
    Result save (const Map&);
    /** Deletes a map's file (to the bin, where there is one). */
    Result remove (const String& id);
    /** Reads a map file from anywhere and saves it here. Refused (with the reason) if it isn't a map,
        is from a newer Lathe, or holds something Lathe can't read. An id that's taken (by a map of
        yours or a built-in one) gets a new one, so nothing is overwritten. Gives the id it got. */
    Result importFile (const File&, String& idOut);
    /** Writes a map (one of yours or a built-in one) to a file. */
    static Result exportTo (const Map&, const File&);
    /** An id no map here or built in has, made from `base` ("my-controller", "my-controller-2"). */
    String uniqueId (const String& base) const;

private:
    File dir;
    std::vector<std::shared_ptr<const Map>> list;
    std::vector<Problem> trouble;
    File fileFor (const String& id) const   { return dir.getChildFile (id + ".json"); }
};

/** Where Lathe keeps your controller maps: Documents/Lathe/Controllers. */
File getControllersDir();
} // namespace lathe::control
