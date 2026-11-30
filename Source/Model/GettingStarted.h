#pragma once

#include "../Common.h"

namespace lathe::gettingstarted
{
//==============================================================================
// Help > Getting Started: a short checklist in the corner of the window for someone new to
// Lathe, from pressing play on the welcome song to a first recording and a first mix. Each step
// ticks itself off when the person does it (the same moments as the milestones, but kept only
// in this computer's settings, whether or not they share milestones). Only a new install shows it
// by itself; anyone can bring it back from the Help menu, and closing it is for good.
//==============================================================================

struct Step
{
    const char* id;       // "played", "interface", "recorded", "exported", "shared"
    const char* title;    // "Play the welcome song"
    const char* detail;   // what Show Me does, or how it's done
    bool optional;
};

/** In the order a new person does them. */
const std::vector<Step>& steps();
const Step* find (const String& id);

bool isDone (PropertiesFile&, const String& id);
/** Ticks a step (once; a step that isn't on the list is ignored). Any thread. */
void tick (PropertiesFile&, const String& id);
/** How many of the steps are ticked, and how many aren't optional. */
int doneCount (PropertiesFile&);
int requiredCount();
/** Every step that isn't optional is ticked. */
bool isFinished (PropertiesFile&);
/** The first step not yet ticked (nullptr when they all are). */
const Step* next (PropertiesFile&);

/** Whether the card shows. Off unless markNewInstall() or show() turned it on. */
bool isShown (PropertiesFile&);
void show (PropertiesFile&);
void hide (PropertiesFile&);
/** Folded into one line ("Getting Started 2 of 4"). */
bool isCollapsed (PropertiesFile&);
void setCollapsed (PropertiesFile&, bool);

/** Main.cpp: Lathe has never run on this computer, so the checklist shows. */
void markNewInstall (PropertiesFile&);

/** Says when anything above changed (a step ticked, shown or hidden). Message thread. */
ChangeBroadcaster& changes();

/** For the assistant (getting_started): {shown, done, of, steps: [{id, title, done, optional}], next}. */
var status (PropertiesFile&);
} // namespace lathe::gettingstarted
