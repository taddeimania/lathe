#include "Contact.h"
#include "../Patcher/Updater.h"

#ifndef JUCE_APPLICATION_VERSION_STRING
 #define JUCE_APPLICATION_VERSION_STRING ""   // the tests build this file without the app's version
#endif

namespace lathe::contact
{
String appVersion()
{
    return JUCE_APPLICATION_VERSION_STRING;
}

String systemLine()
{
    auto os = SystemStats::getOperatingSystemName().trim();
    auto cpu = SystemStats::getCpuModel().trim();
    return cpu.isEmpty() ? os : os + ", " + cpu;
}

String encode (const String& text)
{
    String out;
    const auto utf8 = text.toRawUTF8();
    for (auto p = utf8; *p != 0; ++p)
    {
        const auto c = (unsigned char) *p;
        if (CharacterFunctions::isLetterOrDigit ((char) c) && c < 128)
            out << (char) c;
        else if (c == '-' || c == '_' || c == '.' || c == '~')
            out << (char) c;
        else
            out << "%" << String::toHexString ((int) c).paddedLeft ('0', 2).toUpperCase();
    }
    return out;
}

String mailtoUrl (const String& version, const String& system, const String& subjectIn)
{
    // Mail clients want CRLF line breaks in a mailto body. Room to write first, the facts at the foot.
    const auto subject = subjectIn.isNotEmpty() ? subjectIn : "Lathe " + version + " feedback";
    const String body = "\r\n\r\n\r\n-- \r\nLathe " + version + "\r\n" + system + "\r\n";
    return String ("mailto:") + kAddress + "?subject=" + encode (subject) + "&body=" + encode (body);
}

String issueUrl (const String& version, const String& system)
{
    const String body =
        "**What happened**\n\n\n"
        "**What you expected**\n\n\n"
        "**How to make it happen**\n1. \n\n"
        "---\nLathe " + version + "\n" + system + "\n";
    return String ("https://github.com/") + updater::kRepository + "/issues/new?body=" + encode (body);
}

// Opened as is: juce::URL would parse and re-encode the subject and body.
void writeEmail (const String& subject)
{
    Process::openDocument (mailtoUrl (appVersion(), systemLine(), subject), {});
}

void reportProblem()
{
    Process::openDocument (issueUrl (appVersion(), systemLine()), {});
}
}
