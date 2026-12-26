#include "UserMaps.h"
#include "ControlSurfaces.h"

namespace lathe::control
{
File getControllersDir()
{
    return getUserDir().getChildFile ("Controllers");
}

UserMaps::UserMaps (File d) : dir (std::move (d))
{
    reload();
}

void UserMaps::reload()
{
    list.clear();
    trouble.clear();
    if (! dir.isDirectory())
        return;
    auto files = dir.findChildFiles (File::findFiles, false, "*.json");
    files.sort();
    std::set<String> ids;
    for (auto& f : files)
    {
        if (f.getSize() > 4 * 1024 * 1024)
        {
            trouble.push_back ({ f, "It's too big to be a controller map." });
            continue;
        }
        auto m = std::make_shared<Map>();
        const auto r = parseMap (f.loadFileAsString(), *m);
        if (r.failed())
        {
            trouble.push_back ({ f, r.getErrorMessage() });
            continue;
        }
        bool builtinId = false;
        for (auto& b : builtinMaps())
            builtinId = builtinId || b.id.equalsIgnoreCase (m->id);
        if (builtinId || ! ids.insert (m->id.toLowerCase()).second)
        {
            trouble.push_back ({ f, "Another map has its id (\"" + m->id + "\")." });
            continue;
        }
        list.push_back (std::move (m));
    }
}

std::shared_ptr<const Map> UserMaps::find (const String& id) const
{
    for (auto& m : list)
        if (m->id.equalsIgnoreCase (id.trim()))
            return m;
    return nullptr;
}

String UserMaps::uniqueId (const String& base) const
{
    auto clean = base.toLowerCase().replaceCharacters (" _", "--").retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789-")
                     .substring (0, 56).trimCharactersAtEnd ("-");
    if (clean.isEmpty())
        clean = "controller";
    auto taken = [this] (const String& id)
    {
        for (auto& b : builtinMaps())
            if (b.id.equalsIgnoreCase (id))
                return true;
        return find (id) != nullptr || fileFor (id).exists();
    };
    if (! taken (clean))
        return clean;
    for (int n = 2;; ++n)
        if (! taken (clean + "-" + String (n)))
            return clean + "-" + String (n);
}

Result UserMaps::save (const Map& m)
{
    if (m.id.isEmpty())
        return Result::fail ("The map has no id.");
    for (auto& b : builtinMaps())
        if (b.id.equalsIgnoreCase (m.id))
            return Result::fail ("\"" + m.id + "\" is a built-in map's id.");
    // Check it reads back before it's written: a map that can't be read is never saved.
    Map check;
    const auto text = JSON::toString (toVar (m), false);
    if (auto r = parseMap (text, check); r.failed())
        return Result::fail ("The map can't be saved: " + r.getErrorMessage());
    if (auto r = dir.createDirectory(); r.failed())
        return Result::fail ("Couldn't make " + dir.getFullPathName() + ": " + r.getErrorMessage());
    if (! fileFor (m.id).replaceWithText (text + "\n"))
        return Result::fail ("Couldn't write " + fileFor (m.id).getFullPathName() + ".");
    reload();
    return Result::ok();
}

Result UserMaps::remove (const String& id)
{
    const auto m = find (id);
    if (m == nullptr)
        return Result::fail ("You have no map called \"" + id + "\".");
    auto f = fileFor (m->id);
    if (f.existsAsFile() && ! f.moveToTrash() && ! f.deleteFile())
        return Result::fail ("Couldn't delete " + f.getFullPathName() + ".");
    reload();
    return Result::ok();
}

Result UserMaps::importFile (const File& file, String& idOut)
{
    if (! file.existsAsFile())
        return Result::fail ("There's no file at " + file.getFullPathName() + ".");
    if (file.getSize() > 4 * 1024 * 1024)
        return Result::fail ("It's too big to be a controller map.");
    Map m;
    if (auto r = parseMap (file.loadFileAsString(), m); r.failed())
        return Result::fail (file.getFileName() + " wasn't imported. " + r.getErrorMessage());
    bool taken = find (m.id) != nullptr;
    for (auto& b : builtinMaps())
        taken = taken || b.id.equalsIgnoreCase (m.id);
    if (taken)
        m.id = uniqueId (m.id);
    if (auto r = save (m); r.failed())
        return r;
    idOut = m.id;
    return Result::ok();
}

Result UserMaps::exportTo (const Map& m, const File& file)
{
    Map copy = m;
    copy.builtin = false;
    if (! file.replaceWithText (JSON::toString (toVar (copy), false) + "\n"))
        return Result::fail ("Couldn't write " + file.getFullPathName() + ".");
    return Result::ok();
}
} // namespace lathe::control
