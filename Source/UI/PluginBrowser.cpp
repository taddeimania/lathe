#include "PluginBrowser.h"
#include "../Devices/Device.h"

namespace lathe
{
namespace
{
constexpr int kRowHeight = 50;
constexpr int kHeadingHeight = 28;

Colour kindColour (bool instrument)
{
    auto& p = getTrackPalette();
    return instrument ? p[1] : p[4];
}

/** A five-pointed star filling `r`. */
Path starPath (Rectangle<float> r)
{
    Path p;
    const auto c = r.getCentre();
    const float outer = jmin (r.getWidth(), r.getHeight()) * 0.5f, inner = outer * 0.45f;
    for (int i = 0; i < 10; ++i)
    {
        const float a = MathConstants<float>::pi * (float) i / 5.0f;
        const float rad = (i % 2 == 0) ? outer : inner;
        const Point<float> pt (c.x + rad * std::sin (a), c.y - rad * std::cos (a) + outer * 0.08f);
        if (i == 0) p.startNewSubPath (pt); else p.lineTo (pt);
    }
    p.closeSubPath();
    return p;
}

/** The star on a row: filled for a favourite. */
class StarButton : public Button
{
public:
    StarButton() : Button ("Favourite")   { setWantsKeyboardFocus (false); }

    void paintButton (Graphics& g, bool over, bool down) override
    {
        auto star = starPath (getLocalBounds().toFloat().withSizeKeepingCentre (18.0f, 18.0f));
        if (getToggleState())
        {
            g.setColour (theme::accent.withMultipliedBrightness (down ? 0.8f : 1.0f));
            g.fillPath (star);
        }
        else
        {
            g.setColour (over ? theme::text : theme::textDim);
            g.strokePath (star, PathStrokeType (1.4f, PathStrokeType::curved));
        }
    }
};
} // namespace

//==============================================================================
class PluginBrowser::Row : public Component
{
public:
    Row (PluginBrowser& o, const PluginDescription& d)
        : desc (d), key (d.createIdentifierString()), builtIn (devices::isBuiltIn (d)), owner (o)
    {
        addButton.setWantsKeyboardFocus (false);
        addButton.onClick = [this] { owner.select (key); owner.add (desc); };
        addAndMakeVisible (addButton);
        star.onClick = [this] { owner.select (key); owner.toggleFavourite (desc); };
        addAndMakeVisible (star);
        update();
    }

    void update()
    {
        addButton.setTooltip (describeAddTarget (owner.ctx, desc.isInstrument, devices::isNoteGenerator (desc)));
        const bool fav = owner.ctx.host.isFavourite (desc);
        star.setToggleState (fav, dontSendNotification);
        star.setTooltip (fav ? "Remove from Favourites" : "Add to Favourites");
        repaint();
    }

    void paint (Graphics& g) override
    {
        const bool selected = owner.selectedKey == key;
        g.fillAll (selected ? theme::headerSel : (isMouseOver (true) ? theme::panelRaised : theme::panel));
        g.setColour (theme::border);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

        g.setColour (kindColour (desc.isInstrument));
        g.fillRect (0, 6, 3, getHeight() - 12);

        auto text = getLocalBounds().withTrimmedLeft (14).withRight (getWidth() - 172).reduced (0, 7);
        g.setColour (theme::text);
        g.setFont (theme::font (14.0f, true));
        auto top = text.removeFromTop (18);
        g.drawText (desc.name, top, Justification::centredLeft, true);

        const int nameWidth = GlyphArrangement::getStringWidthInt (theme::font (14.0f, true), desc.name);
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.0f));
        g.drawText (devices::kindName (desc), top.withTrimmedLeft (nameWidth + 10), Justification::centredLeft, true);

        g.setFont (theme::font (12.5f));
        const auto line = builtIn ? desc.descriptiveName
                                  : desc.manufacturerName + (desc.version.isNotEmpty() ? "  /  " + desc.version : String());
        g.drawText (line, text, Justification::centredLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        addButton.setBounds (r.removeFromRight (124).reduced (12, 12));
        star.setBounds (r.removeFromRight (32).reduced (0, 9));
    }

    void mouseEnter (const MouseEvent&) override   { repaint(); }
    void mouseExit (const MouseEvent&) override    { repaint(); }
    void mouseDown (const MouseEvent& e) override
    {
        owner.select (key);
        if (e.mods.isPopupMenu())
        {
            PopupMenu m;
            m.addItem (2, owner.ctx.host.isFavourite (desc) ? "Remove from Favourites" : "Add to Favourites");
            const File bundle (builtIn ? File() : File (desc.fileOrIdentifier));
            if (! builtIn)
                m.addItem (1, "Show installed plug-in", File::isAbsolutePath (desc.fileOrIdentifier) && bundle.exists());
            m.showMenuAsync (PopupMenu::Options(), [bundle, d = desc, safe = Component::SafePointer<PluginBrowser> (&owner)] (int r)
            {
                if (r == 1)
                    bundle.revealToUser();
                else if (r == 2 && safe != nullptr)
                    safe->toggleFavourite (d);
            });
        }
    }
    void mouseDoubleClick (const MouseEvent&) override   { addButton.triggerClick(); }

    const PluginDescription desc;
    const String key;
    const bool builtIn;

private:
    PluginBrowser& owner;
    TextButton addButton { "Add" };
    StarButton star;
};

//==============================================================================
PluginBrowser::PluginBrowser (AppContext& c) : ctx (c)
{
    for (auto* b : { &filterAll, &filterEffects, &filterInstruments, &filterFavourites })
    {
        b->setClickingTogglesState (false);
        b->setWantsKeyboardFocus (false);
        b->onClick = [this, b] { filter = b->getButtonText(); refresh(); };
        addAndMakeVisible (b);
    }

    search.setTextToShowWhenEmpty ("Search", theme::textDim);
    search.onTextChange = [this] { refresh(); };
    search.onEscapeKey = [this] { search.clear(); refresh(); };
    addAndMakeVisible (search);

    list.painter = [this] (Graphics& g)
    {
        g.fillAll (theme::panel);
        g.setFont (theme::font (12.5f, true));
        for (auto& [text, y] : headings)
        {
            g.setColour (theme::window);
            g.fillRect (0, y, list.getWidth(), kHeadingHeight);
            g.setColour (theme::textDim);
            g.drawText (text, 14, y, list.getWidth() - 20, kHeadingHeight, Justification::centredLeft);
        }
    };
    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (10);
    addAndMakeVisible (viewport);

    detailsTitle.setFont (theme::font (13.0f, true));
    addAndMakeVisible (detailsTitle);

    details.setMultiLine (true);
    details.setReadOnly (true);
    details.setScrollbarsShown (true);
    details.setCaretVisible (false);
    details.setFont (theme::font (12.5f));
    details.setColour (TextEditor::backgroundColourId, theme::lane);
    details.setColour (TextEditor::textColourId, theme::text);
    addAndMakeVisible (details);

    footer.setFont (theme::font (12.0f));
    footer.setColour (Label::textColourId, theme::textDim);
    addAndMakeVisible (footer);

    refresh();
}

PluginBrowser::~PluginBrowser() = default;

bool PluginBrowser::matches (bool instrument, const String& text) const
{
    if (filter == "Effects" && instrument)
        return false;
    if (filter == "Instruments" && ! instrument)
        return false;
    const auto q = search.getText().trim();
    return q.isEmpty() || text.containsIgnoreCase (q);
}

void PluginBrowser::refresh()
{
    filterAll.setToggleState (filter == "All", dontSendNotification);
    filterEffects.setToggleState (filter == "Effects", dontSendNotification);
    filterInstruments.setToggleState (filter == "Instruments", dontSendNotification);
    filterFavourites.setToggleState (filter == "Favourites", dontSendNotification);

    rows.clear();
    sections.clear();

    auto startSection = [this] (const String& heading, const String& empty)
    {
        sections.push_back ({ heading, empty, rows.size(), 0 });
    };
    auto addRow = [this] (const PluginDescription& d)
    {
        list.addAndMakeVisible (rows.add (new Row (*this, d)));
        ++sections.back().count;
    };
    auto searchText = [] (const PluginDescription& d)
    {
        return devices::isBuiltIn (d) ? d.name + " " + d.descriptiveName + " Lathe"
                                      : d.name + " " + d.manufacturerName + " " + d.category;
    };

    if (filter == "Favourites")
    {
        // Only the favourites that are installed, Lathe's own among them, by name.
        startSection ("Favourites", ctx.host.getFavouriteKeys().isEmpty() ? "No favourites yet: click the star on a plug-in to add it"
                                                                          : "No matches");
        for (auto& d : ctx.host.favourites())
            if (matches (d.isInstrument, searchText (d)))
                addRow (d);
    }
    else
    {
        // Lathe's own, in catalogue order: instruments first.
        startSection ("Built into Lathe", "No matches");
        for (const bool instruments : { true, false })
            for (auto& info : devices::all())
                if ((info.kind != devices::Kind::effect) == instruments)   // generators go with the instruments
                {
                    const auto d = devices::describe (info);
                    if (matches (instruments, searchText (d)))
                        addRow (d);
                }

        // Everything else that's installed.
        startSection ("Installed plug-ins", ctx.host.known.getNumTypes() == 0 ? "Installed plug-ins: none found yet (Options > Scan for New Plug-ins)"
                                                                              : "Installed plug-ins: no matches");
        auto types = ctx.host.known.getTypes();
        std::sort (types.begin(), types.end(), [] (auto& a, auto& b) { return a.name.compareIgnoreCase (b.name) < 0; });
        for (auto& d : types)
            if (matches (d.isInstrument, searchText (d)))
                addRow (d);
    }

    layoutList();
    showDetails();

    const auto target = ctx.edit.findTrack (ctx.selection.trackId);
    footer.setText ("Effects go on the selected track" + (target != nullptr ? " (" + target->name + ")" : String())
                    + "; instruments on a MIDI track (a new one if needed). Scan for newly installed plug-ins in Options.",
                    dontSendNotification);
}

void PluginBrowser::layoutList()
{
    const int width = viewport.getMaximumVisibleWidth();
    int y = 0;
    std::vector<std::pair<String, int>> placed;

    for (size_t s = 0; s < sections.size(); ++s)
    {
        auto& section = sections[s];
        if (s > 0)
            y += 10;
        if (section.count == 0)
        {
            // An empty section says so in its heading, or under it when that would be the only line.
            if (s == 0)
            {
                placed.push_back ({ section.heading, y });
                y += kHeadingHeight;
            }
            placed.push_back ({ section.empty, y });
            y += kHeadingHeight;
            continue;
        }
        placed.push_back ({ section.heading, y });
        y += kHeadingHeight;
        for (int i = section.first; i < section.first + section.count; ++i)
        {
            rows[i]->setBounds (0, y, width, kRowHeight);
            y += kRowHeight;
        }
    }

    headings = placed;
    list.setSize (width, y + 8);
    list.repaint();
    repaint();
}

void PluginBrowser::select (const String& key)
{
    selectedKey = key;
    for (auto* r : rows)
        r->repaint();
    showDetails();
}

void PluginBrowser::showDetails()
{
    Row* row = nullptr;
    for (auto* r : rows)
        if (r->key == selectedKey)
            row = r;

    if (row == nullptr)
    {
        detailsTitle.setText ("Select a plug-in to see what it is", dontSendNotification);
        details.setText ({}, false);
        return;
    }

    auto& d = row->desc;
    detailsTitle.setText (d.name, dontSendNotification);
    if (row->builtIn)
        details.setText (d.descriptiveName + "\n\nBuilt into Lathe: nothing to install, and anyone you share the project with has it too.", false);
    else
        details.setText (d.manufacturerName + "\n" + d.pluginFormatName + "  /  " + devices::kindName (d)
                         + (d.version.isNotEmpty() ? "  /  " + d.version : String()) + "\n" + d.fileOrIdentifier, false);
}

void PluginBrowser::toggleFavourite (const PluginDescription& d)
{
    const bool now = ! ctx.host.isFavourite (d);
    ctx.host.setFavourite (d, now);   // tells MainComponent, which refreshes this soon
    for (auto* r : rows)
        r->update();
    if (ctx.showStatus)
        ctx.showStatus (d.name + (now ? " added to Favourites" : " removed from Favourites"));
}

void PluginBrowser::add (const PluginDescription& d)
{
    addPluginToSelection (ctx, d, false);
    for (auto* r : rows)
        r->update();
}

//==============================================================================
void PluginBrowser::paint (Graphics& g)
{
    g.fillAll (theme::panel);
    g.setColour (theme::border);
    g.drawHorizontalLine (44, 0.0f, (float) getWidth());
}

void PluginBrowser::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (44).reduced (10, 9);
    for (auto* b : { &filterAll, &filterEffects, &filterInstruments, &filterFavourites })
        b->setBounds (top.removeFromLeft (b == &filterAll ? 44 : 92));
    top.removeFromLeft (12);
    search.setBounds (top);

    footer.setBounds (r.removeFromBottom (26).reduced (10, 0));
    auto info = r.removeFromBottom (130).reduced (10, 6);
    detailsTitle.setBounds (info.removeFromTop (22));
    details.setBounds (info);

    viewport.setBounds (r);
    layoutList();
}

//==============================================================================
PluginBrowserWindow::PluginBrowserWindow (AppContext& ctx)
    : DocumentWindow ("Plug-ins", theme::panel, DocumentWindow::closeButton)
{
    setUsingNativeTitleBar (true);
    browser = new PluginBrowser (ctx);
    setContentOwned (browser, false);
    setResizable (true, false);
    setResizeLimits (560, 420, 4000, 4000);
    centreWithSize (760, 620);
}

void PluginBrowserWindow::show()
{
    setVisible (true);
    toFront (true);
    browser->refresh();
    browser->focusSearch();
}
} // namespace lathe
