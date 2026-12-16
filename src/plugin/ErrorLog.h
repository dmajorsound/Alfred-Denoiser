// Alfred's error log: what went wrong, for the user to see and to send to support.
//
// One log for all Alfred windows and instances in the host process. Each entry has a time, a level and one line of
// text, and goes at once to a small file, so it is still there after a crash:
//   macOS    ~/Library/Logs/dmajorsound/Alfred/Alfred-log.txt
//   Windows  %APPDATA%\dmajorsound\Alfred\Alfred-log.txt
//   Linux    ~/.config/dmajorsound/Alfred/Alfred-log.txt
//
// Only errors (serious problems: a crash, the neural engine missing, broken output) make the footer show a blinking
// note, until the log is opened. Warnings (an overload, a failed download) and info lines (Alfred loaded, the
// session's rate) are written quietly: they give support the context and never distract from the work.
//
// A crash can not be written down as it happens (Alfred lives in the host's process and must not take over its
// crash handling). Instead each process leaves a marker file while it runs and removes it when it closes normally;
// a marker whose process is gone means that session ended without closing Alfred, and the next session says so.
//
// Nothing is ever sent by itself. The log leaves the computer only when the user saves it or clicks "Send to
// support", which writes the file and opens their mail program to support@dmajorsound.com. Paths are written with
// the home folder as "~" and the user's login name replaced, so the log carries no personal names.
//
// Thread safety: add() and everything else may be called from any thread except the audio thread (it takes a lock
// and writes a file). The audio thread raises flags in AlfredProcessor, which logs them from the message thread.

// Why (2026-12-14, 0.56, Bernd's request): an error log that blinks in the footer next to the logo, can be saved and
// sent to support@dmajorsound.com. Bernd then asked that only real errors blink and warnings go quietly into the log
// (commit 32ea82b): nothing should distract while working. Only tested on Linux and in the CI build, not yet in
// REAPER/Nuendo (open: no false crash reports after a normal quit?).

#pragma once

#include <juce_core/juce_core.h>

#include <algorithm>
#include <deque>

// this process's id, and whether a process is still running (ErrorLogProcess.cpp: the system headers they need stay
// out of the plug-in's other files)
int errorLogPid();
bool errorLogAlive(int pid);

class ErrorLog
{
public:
    enum Level
    {
        kInfo = 0,
        kWarning = 1,
        kError = 2
    };

    struct Entry
    {
        juce::int64 time = 0; // milliseconds since 1970
        int level = kInfo;
        juce::String text;
    };

    // the one log of this process
    static ErrorLog& get()
    {
        static ErrorLog log;
        return log;
    }

    // Adds an entry and appends it to the file. The same text within 10 seconds is written once (a fault that repeats
    // every block must not fill the log).
    void add(int level, const juce::String& text)
    {
        const juce::String clean = anonymize(text.replace("\n", " ").replace("\r", " ").trim());
        const juce::int64 now = juce::Time::currentTimeMillis();

        const juce::ScopedLock sl(lock);
        for (auto it = entries.rbegin(); it != entries.rend() && now - it->time < 10000; ++it)
            if (it->text == clean && it->level == level)
                return;

        // each entry a millisecond later than the one before, so "seen up to" never covers a newer entry
        Entry e{ entries.empty() ? now : std::max(now, entries.back().time + 1), level, clean };
        entries.push_back(e);
        while ((int)entries.size() > kKeep)
            entries.pop_front();
        file().appendText(lineOf(e) + "\n", false, false, "\n");
        ++changes;
    }

    // Errors newer than the last time the log was opened. Only errors count (and make the footer note blink):
    // warnings and info go into the log quietly, so they never distract from the work.
    int unseen() const
    {
        const juce::ScopedLock sl(lock);
        int n = 0;
        for (const auto& e : entries)
            if (e.level == kError && e.time > seenUntil)
                ++n;
        return n;
    }

    // The log was opened: everything in it counts as seen (also for the next session).
    void markSeen()
    {
        const juce::ScopedLock sl(lock);
        seenUntil = entries.empty() ? juce::Time::currentTimeMillis() : entries.back().time;
        seenFile().replaceWithText(juce::String(seenUntil));
        ++changes;
    }

    // Empties the log (memory and file).
    void clear()
    {
        const juce::ScopedLock sl(lock);
        entries.clear();
        file().replaceWithText({});
        seenUntil = juce::Time::currentTimeMillis();
        seenFile().replaceWithText(juce::String(seenUntil));
        ++changes;
    }

    // a copy of the entries, oldest first
    std::vector<Entry> list() const
    {
        const juce::ScopedLock sl(lock);
        return std::vector<Entry>(entries.begin(), entries.end());
    }

    // a number that changes with every change of the log (the interface redraws when it does)
    int version() const { return changes.load(); }

    // One entry as a line of text: "2026-12-14 09:12:05.123  ERROR    The neural engine ...". The milliseconds
    // keep the order exact, also for what counts as seen when the file is read back.
    static juce::String lineOf(const Entry& e)
    {
        static const char* names[3] = { "info   ", "WARNING", "ERROR  " };
        const juce::Time t(e.time);
        return t.formatted("%Y-%m-%d %H:%M:%S") + "." + juce::String(t.getMilliseconds()).paddedLeft('0', 3) + "  " +
               names[juce::jlimit(0, 2, e.level)] + "  " + e.text;
    }

    // The text that is saved or sent: a header about the system, then every entry. about: lines from the plug-in
    // (version, host, format, rate), one per line.
    juce::String report(const juce::String& about) const
    {
        juce::String s;
        s << "Alfred log - for support@dmajorsound.com\n";
        s << "Written " << juce::Time::getCurrentTime().formatted("%Y-%m-%d %H:%M:%S") << "\n";
        s << about;
        s << "System: " << juce::SystemStats::getOperatingSystemName() << ", "
          << (juce::SystemStats::isOperatingSystem64Bit() ? "64-bit" : "32-bit") << ", "
          << juce::SystemStats::getCpuModel().trim() << ", " << juce::SystemStats::getNumCpus() << " cores, "
          << juce::SystemStats::getMemorySizeInMegabytes() << " MB\n";
        s << "\n";
        const auto all = list();
        if (all.empty())
            s << "(the log is empty)\n";
        for (const auto& e : all)
            s << lineOf(e) << "\n";
        return anonymize(s);
    }

    // Replaces the home folder with "~" and the login name with "<user>" in a text.
    static juce::String anonymize(juce::String s)
    {
        const juce::String home = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFullPathName();
        if (home.length() > 1)
            s = s.replace(home, "~");
        const juce::String login = juce::SystemStats::getLogonName();
        if (login.length() >= 3)
            s = s.replace(login, "<user>", true);
        const juce::String full = juce::SystemStats::getFullUserName();
        if (full.length() >= 3)
            s = s.replace(full, "<user>", true);
        return s;
    }

    // the folder of the log file
    static juce::File folder()
    {
#if JUCE_MAC
        return juce::File::getSpecialLocation(juce::File::userHomeDirectory)
            .getChildFile("Library/Logs/dmajorsound/Alfred");
#else
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("dmajorsound/Alfred");
#endif
    }

private:
    static constexpr int kKeep = 300; // entries kept (older ones drop out of memory and the file)

    juce::File file() const { return folder().getChildFile("Alfred-log.txt"); }
    juce::File seenFile() const { return folder().getChildFile("Alfred-log-seen.txt"); }

    // Opens the log: reads what earlier sessions wrote, looks for sessions that did not close, and leaves this
    // process's own marker.
    ErrorLog()
    {
        folder().createDirectory();
        load();
        seenUntil = seenFile().loadFileAsString().trim().getLargeIntValue();
        checkMarkers();
        marker = folder().getChildFile("running-" + juce::String(pid()) + ".txt");
        marker.replaceWithText(juce::Time::getCurrentTime().formatted("%Y-%m-%d %H:%M:%S") + "\n" + hostName());
    }

    // The host closed Alfred normally: the marker goes.
    ~ErrorLog() { marker.deleteFile(); }

    // Reads the file of earlier sessions back in, and shortens it when it has grown past what is kept.
    void load()
    {
        juce::StringArray lines;
        lines.addLines(file().loadFileAsString());
        lines.removeEmptyStrings();
        for (const auto& l : lines)
        {
            // "YYYY-MM-DD HH:MM:SS.mmm  LEVEL    text"
            if (l.length() < 34 || l[4] != '-' || l[19] != '.')
                continue;
            Entry e;
            const juce::String t = l.substring(0, 23);
            e.time = juce::Time(t.substring(0, 4).getIntValue(), t.substring(5, 7).getIntValue() - 1,
                                t.substring(8, 10).getIntValue(), t.substring(11, 13).getIntValue(),
                                t.substring(14, 16).getIntValue(), t.substring(17, 19).getIntValue(),
                                t.substring(20, 23).getIntValue(), true)
                         .toMilliseconds();
            const juce::String lv = l.substring(25, 32).trim();
            e.level = lv == "ERROR" ? kError : lv == "WARNING" ? kWarning : kInfo;
            e.text = l.substring(34);
            entries.push_back(e);
        }
        if ((int)entries.size() > kKeep)
        {
            while ((int)entries.size() > kKeep)
                entries.pop_front();
            juce::String s;
            for (const auto& e : entries)
                s << lineOf(e) << "\n";
            file().replaceWithText(s, false, false, "\n");
        }
    }

    // Each marker of a process that is no longer running is a session that ended without closing Alfred.
    void checkMarkers()
    {
        for (const auto& f : folder().findChildFiles(juce::File::findFiles, false, "running-*.txt"))
        {
            const int other =
                f.getFileNameWithoutExtension().fromFirstOccurrenceOf("running-", false, false).getIntValue();
            if (other == pid() || alive(other))
                continue;
            juce::StringArray l;
            l.addLines(f.loadFileAsString());
            const juce::String started = l.size() > 0 ? l[0] : juce::String("?");
            const juce::String host = l.size() > 1 ? l[1] : juce::String("the host");
            f.deleteFile();
            add(kError, "The session started " + started + " in " + host +
                            " did not close normally: the host crashed, froze or was force-quit while Alfred was "
                            "loaded.");
        }
    }

    static int pid() { return errorLogPid(); }
    static bool alive(int id) { return errorLogAlive(id); }

    // the host's program name, e.g. "REAPER" (no path)
    static juce::String hostName()
    {
        return juce::File::getSpecialLocation(juce::File::hostApplicationPath).getFileNameWithoutExtension();
    }

    juce::CriticalSection lock;
    std::deque<Entry> entries;
    juce::int64 seenUntil = 0; // entries up to this time have been looked at
    juce::File marker;         // this process's "running" marker
    std::atomic<int> changes{ 0 };
};
