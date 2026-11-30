#include "GettingStartedCard.h"
#include "Theme.h"
#include "../Model/Edit.h"

namespace lathe
{
namespace
{
constexpr int headerHeight = 36, rowSmall = 34, rowNext = 62, footerHeight = 40, pad = 12;
constexpr uint32 spotlightMs = 4500;

Colour stepColour (int index)
{
    const auto& palette = getTrackPalette();
    // Spread over the palette so neighbouring steps don't look alike.
    return palette.isEmpty() ? theme::accent : palette[(index * 3) % palette.size()].brighter (0.15f);
}
} // namespace

GettingStartedCard::GettingStartedCard (PropertiesFile& s) : settings (s)
{
    setInterceptsMouseClicks (true, true);
    for (auto* b : { &fold, &close })
    {
        b->setColour (TextButton::buttonColourId, Colours::transparentBlack);
        b->setColour (TextButton::textColourOffId, theme::textDim);
        b->setConnectedEdges (Button::ConnectedOnLeft | Button::ConnectedOnRight);
        addAndMakeVisible (b);
    }
    close.setButtonText (String::fromUTF8 ("\xc3\x97"));   // x
    close.setTooltip ("Close the checklist (Help > Getting Started brings it back)");
    close.onClick = [this] { gettingstarted::hide (settings); };
    fold.onClick = [this] { gettingstarted::setCollapsed (settings, ! gettingstarted::isCollapsed (settings)); };

    doneButton.setColour (TextButton::buttonColourId, theme::accent);
    doneButton.setColour (TextButton::textColourOffId, theme::textDark);
    doneButton.onClick = [this] { gettingstarted::hide (settings); };
    addChildComponent (doneButton);

    for (auto& st : gettingstarted::steps())
    {
        auto* b = showMe.add (new TextButton ("Show Me"));
        const String id (st.id);
        b->setTooltip (st.detail);
        b->onClick = [this, id] { if (onShowMe) onShowMe (id); };
        addChildComponent (b);
    }

    gettingstarted::changes().addChangeListener (this);
    refresh();
}

GettingStartedCard::~GettingStartedCard()
{
    gettingstarted::changes().removeChangeListener (this);
}

void GettingStartedCard::changeListenerCallback (ChangeBroadcaster*)
{
    refresh();
    if (onLayoutChanged)
        onLayoutChanged();
}

bool GettingStartedCard::isNext (int index) const
{
    const auto* n = gettingstarted::next (settings);
    return n != nullptr && n == &gettingstarted::steps()[(size_t) index];
}

int GettingStartedCard::rowHeight (int index) const
{
    return isNext (index) ? rowNext : rowSmall;
}

Point<int> GettingStartedCard::preferredSize() const
{
    if (gettingstarted::isCollapsed (settings))
        return { 230, headerHeight };
    int h = headerHeight + 4;
    for (int i = 0; i < (int) gettingstarted::steps().size(); ++i)
        h += rowHeight (i);
    if (gettingstarted::isFinished (settings))
        h += footerHeight;
    return { width, h + 8 };
}

Rectangle<int> GettingStartedCard::rowBounds (int index) const
{
    int y = headerHeight + 4;
    for (int i = 0; i < index; ++i)
        y += rowHeight (i);
    return { 0, y, getWidth(), rowHeight (index) };
}

void GettingStartedCard::refresh()
{
    const bool folded = gettingstarted::isCollapsed (settings);
    fold.setButtonText (folded ? String::fromUTF8 ("\xe2\x96\xb4") : String::fromUTF8 ("\xe2\x96\xbe"));   // up / down
    fold.setTooltip (folded ? "Show the checklist" : "Fold the checklist to one line");
    for (int i = 0; i < showMe.size(); ++i)
    {
        auto* b = showMe[i];
        const bool next = isNext (i);
        b->setVisible (! folded && ! gettingstarted::isDone (settings, gettingstarted::steps()[(size_t) i].id));
        // The next step's Show Me is the one to press: filled, like Lathe's other main buttons.
        b->setColour (TextButton::buttonColourId, next ? theme::accent : theme::control);
        b->setColour (TextButton::textColourOffId, next ? theme::textDark : theme::text);
    }
    doneButton.setVisible (! folded && gettingstarted::isFinished (settings));
    resized();
    repaint();
}

void GettingStartedCard::resized()
{
    auto header = getLocalBounds().removeFromTop (headerHeight).reduced (6, 5);
    close.setBounds (header.removeFromRight (26));
    fold.setBounds (header.removeFromRight (26));

    for (int i = 0; i < showMe.size(); ++i)
    {
        auto row = rowBounds (i).reduced (pad, 0);
        auto button = row.removeFromRight (isNext (i) ? 84 : 72);
        showMe[i]->setBounds (button.withSizeKeepingCentre (button.getWidth(), isNext (i) ? 28 : 24)
                                    .withY (row.getY() + (isNext (i) ? 8 : 5)));
    }
    if (doneButton.isVisible())
        doneButton.setBounds (getLocalBounds().removeFromBottom (footerHeight).reduced (pad, 6).removeFromRight (90));
}

void GettingStartedCard::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (Colours::black.withAlpha (0.35f));
    g.fillRoundedRectangle (r.translated (0, 2), 9.0f);
    g.setColour (theme::panelRaised);
    g.fillRoundedRectangle (r.reduced (0.5f), 8.0f);
    g.setColour (theme::accent.withAlpha (0.55f));
    g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.2f);

    const auto& steps = gettingstarted::steps();
    const int done = gettingstarted::doneCount (settings), of = (int) steps.size();

    // Header: the name, how far along, and a thin progress bar in the steps' colours.
    auto header = getLocalBounds().removeFromTop (headerHeight).reduced (pad, 0);
    header.removeFromRight (56);
    g.setColour (theme::text);
    g.setFont (theme::font (14.0f, true));
    const String name ("Getting Started");
    g.drawText (name, header, Justification::centredLeft);
    g.setColour (theme::textDim);
    g.setFont (theme::font (12.5f));
    g.drawText (String (done) + " of " + String (of), header, Justification::centredRight);

    {
        auto bar = Rectangle<float> ((float) pad, (float) headerHeight - 3.0f, (float) getWidth() - 2.0f * pad, 3.0f);
        const float w = bar.getWidth() / (float) of;
        for (int i = 0; i < of; ++i)
        {
            auto seg = bar.withX (bar.getX() + w * (float) i).withWidth (w - 2.0f);
            g.setColour (gettingstarted::isDone (settings, steps[(size_t) i].id) ? stepColour (i) : theme::control);
            g.fillRoundedRectangle (seg, 1.5f);
        }
    }

    if (gettingstarted::isCollapsed (settings))
        return;

    for (int i = 0; i < of; ++i)
    {
        const auto& st = steps[(size_t) i];
        const bool isDone = gettingstarted::isDone (settings, st.id), next = isNext (i);
        auto row = rowBounds (i);
        if (next)
        {
            g.setColour (stepColour (i).withAlpha (0.12f));
            g.fillRect (row.reduced (4, 2));
            g.setColour (stepColour (i));
            g.fillRect (row.reduced (4, 2).removeFromLeft (3));
        }
        auto line = row.reduced (pad, 0);
        line.removeFromRight (next ? 90 : 78);
        auto top = line.removeFromTop (rowSmall);

        // The dot: filled with a tick once it's done, an outline before.
        auto dot = top.removeFromLeft (20).withSizeKeepingCentre (16, 16).toFloat();
        g.setColour (stepColour (i));
        if (isDone)
        {
            g.fillEllipse (dot);
            Path tick;
            tick.startNewSubPath (dot.getX() + 4.0f, dot.getCentreY());
            tick.lineTo (dot.getX() + 7.0f, dot.getBottom() - 4.5f);
            tick.lineTo (dot.getRight() - 3.5f, dot.getY() + 4.5f);
            g.setColour (theme::textDark);
            g.strokePath (tick, PathStrokeType (1.8f, PathStrokeType::curved, PathStrokeType::rounded));
        }
        else
        {
            g.drawEllipse (dot.reduced (1.0f), 1.6f);
        }
        top.removeFromLeft (8);

        g.setColour (isDone ? theme::textDim : theme::text);
        g.setFont (theme::font (13.0f, next));
        g.drawText (st.title, top, Justification::centredLeft, true);

        if (next)
        {
            g.setColour (theme::textDim);
            g.setFont (theme::font (12.0f));
            g.drawFittedText (st.detail, line.withTrimmedLeft (28).withTrimmedBottom (4), Justification::topLeft, 2, 0.9f);
        }
    }

    if (gettingstarted::isFinished (settings))
    {
        auto foot = getLocalBounds().removeFromBottom (footerHeight).reduced (pad, 0);
        g.setColour (theme::text);
        g.setFont (theme::font (13.0f, true));
        g.drawText ("You're set. Have fun!", foot.withTrimmedRight (96), Justification::centredLeft);
    }
}

void GettingStartedCard::mouseUp (const MouseEvent& e)
{
    // Clicking the folded card (or the header) unfolds or folds it.
    if (e.getMouseDownY() < headerHeight && e.mouseWasClicked())
        gettingstarted::setCollapsed (settings, ! gettingstarted::isCollapsed (settings));
}

//==============================================================================
Spotlight::Spotlight()
{
    setInterceptsMouseClicks (false, false);
    setVisible (false);
}

void Spotlight::point (Rectangle<int> area)
{
    target = area.expanded (6);
    started = Time::getMillisecondCounter();
    setVisible (true);
    toFront (false);
    startTimerHz (60);
    repaint();
}

void Spotlight::timerCallback()
{
    if (Time::getMillisecondCounter() - started > spotlightMs)
    {
        stopTimer();
        setVisible (false);
        return;
    }
    repaint (target.expanded (20));
}

void Spotlight::paint (Graphics& g)
{
    if (target.isEmpty())
        return;
    const auto t = (float) (Time::getMillisecondCounter() - started) / 1000.0f;
    const auto pulse = 0.5f + 0.5f * std::sin (t * MathConstants<float>::twoPi * 1.2f);
    const auto fade = jlimit (0.0f, 1.0f, ((float) spotlightMs / 1000.0f - t) / 0.6f);   // fades out at the end
    // Kept inside the window: the transport's buttons sit right at its top edge.
    auto ring = target.toFloat().expanded (pulse * 6.0f).getIntersection (getLocalBounds().toFloat().reduced (5.0f));
    g.setColour (theme::accent.withAlpha (0.25f * fade));
    g.drawRoundedRectangle (ring.expanded (4.0f), 10.0f, 6.0f);
    g.setColour (theme::accent.withAlpha ((0.65f + 0.35f * pulse) * fade));
    g.drawRoundedRectangle (ring, 8.0f, 2.5f);
}
} // namespace lathe
