#pragma once

#include "Widgets.h"
#include "../Model/Missing.h"

namespace lathe
{
/** File > Missing Files and Plug-ins: what the song uses that isn't on this computer, and where.
    Audio can be looked for in a folder, or picked file by file; plug-ins can be scanned for. */
class MissingWindow : public DocumentWindow
{
public:
    /** Opens the window, or brings it to the front. `changed` runs after files have been found. */
    static void show (AppContext&, const missing::List&, std::function<void()> changed);
    /** What's missing now, if the window is open. */
    static void update (const missing::List&);
    /** Closes it (when Lathe quits). */
    static void closeIfOpen();

    void closeButtonPressed() override;

    /** The window's content, for the tests. */
    static std::unique_ptr<Component> makeContent (AppContext&, const missing::List&, std::function<void()> changed);

private:
    MissingWindow (AppContext&, const missing::List&, std::function<void()> changed);
    class Content;
    static Component::SafePointer<MissingWindow> current;
};
} // namespace lathe
