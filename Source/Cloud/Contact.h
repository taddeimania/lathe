#pragma once

#include "../Common.h"

namespace lathe::contact
{
//==============================================================================
// Reaching Joel, from the Help menu.
//
// Contact Lathe... opens the person's mail client with an email to hello@getlathe.app (it forwards
// to Joel), with Lathe's version in the subject and the version and system at the foot of the body.
// Report a Problem... opens a new GitHub issue on taddeimania/lathe with the same two filled in.
// Nothing else goes in either: no name, account, paths or song. The same address is on
// getlathe.app/contact.html and in the Cloud sign-in window; keep them the same.
//==============================================================================

/** The address on the site, in the app and in the docs. */
inline constexpr const char* kAddress = "hello@getlathe.app";

/** The guide, for Help > Lathe Guide. */
inline constexpr const char* kGuideUrl = "https://getlathe.app/docs";

/** "macOS 14.6, Apple M2": the system and processor, as crash reports give them. */
String systemLine();

/** Lathe's version ("0.18.0"; empty in the tests, which aren't the app). */
String appVersion();

/** "mailto:hello@getlathe.app?subject=Lathe%200.18.0%20feedback&body=...". An empty subject
    means "Lathe <version> feedback". */
String mailtoUrl (const String& version, const String& system, const String& subject = {});

/** "https://github.com/taddeimania/lathe/issues/new?body=..." */
String issueUrl (const String& version, const String& system);

/** Opens the mail client with mailtoUrl (this Lathe, this system). */
void writeEmail (const String& subject = {});

/** Opens a new GitHub issue at issueUrl (this Lathe, this system). */
void reportProblem();

/** Percent-encodes everything but letters, digits and - _ . ~ (spaces become %20, not +, which
    some mail clients would show as a plus). */
String encode (const String&);
}
