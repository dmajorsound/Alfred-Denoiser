// Tests the error log (src/plugin/ErrorLog.h) on its own: the file, the crash markers, seen / unseen, repeats and
// the report without names. Run it with HOME pointing at an empty folder:
//   HOME=$(mktemp -d) AlfredLogTest first      a stale marker is planted first, so the log reports a crash
//   HOME=<same> AlfredLogTest second           a second process reads the first one's entries back
// It prints what it checks and exits with 1 on the first failure.

#include "ErrorLog.h"

#include <cstdio>

static int fails = 0;

// prints a check and counts it when it fails
static void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++fails;
}

int main(int argc, char** argv)
{
    const juce::String step = argc > 1 ? argv[1] : "first";

    if (step == "first")
    {
        // a marker of a process that is long gone: the session did not close
        ErrorLog::folder().createDirectory();
        ErrorLog::folder().getChildFile("running-999999.txt").replaceWithText("2026-12-14 08:40:11\nREAPER");

        auto& log = ErrorLog::get();
        check(!ErrorLog::folder().getChildFile("running-999999.txt").exists(), "stale marker removed");
        check(log.unseen() == 1 && log.unseenError(), "the crash counts as one unseen error");
        check(log.list().size() == 1 && log.list()[0].text.contains("REAPER"), "crash entry names the host");

        log.add(ErrorLog::kInfo, "Alfred loaded");
        check(log.unseen() == 1, "info does not count as unseen");
        log.add(ErrorLog::kWarning, "slow");
        log.add(ErrorLog::kWarning, "slow");
        check(log.list().size() == 3, "a repeat within 10 s is written once");
        check(log.unseen() == 2, "two unseen");

        log.markSeen();
        check(log.unseen() == 0, "seen after opening");

        const juce::String home = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFullPathName();
        log.add(ErrorLog::kError, "could not read " + home + "/Music/model.bin");
        check(!log.list().back().text.contains(home) && log.list().back().text.contains("~/Music"),
              "home folder written as ~");
        const juce::String rep = log.report("Alfred test\n");
        check(rep.contains("Alfred test") && rep.contains("System:") && !rep.contains(home), "report has no paths");
        std::printf("---- report\n%s----\n", rep.toRawUTF8());
    }
    else
    {
        auto& log = ErrorLog::get();
        check(log.list().size() == 4, "the entries of the first process are read back");
        check(log.unseen() == 1 && log.unseenError(), "only the entry after markSeen is unseen");
        check(log.list().size() == 4, "the first process closed normally: no crash reported");
        log.clear();
        check(log.list().empty() && log.unseen() == 0, "clear empties the log");
    }
    return fails > 0 ? 1 : 0;
}
