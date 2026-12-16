// Asks GitHub once per session, in the background, whether a newer Alfred has been released, and gives up
// quietly when there is no connection or no answer within a few seconds. Started when the plug-in window is
// first opened (not while a host only scans its plug-ins).
//
// The result is shared by all Alfred windows of the session (the editor holds the checker as a shared resource),
// so the question is asked only once however many instances are open.

// Why (2026-11-25, 0.36): the first update check; since 0.40/0.41 its answer shows as the note in the footer.

#pragma once

#include <juce_core/juce_core.h>

#include "UpdateLogic.h"

#include <atomic>

class UpdateCheck : private juce::Thread
{
public:
    UpdateCheck()
        : juce::Thread("Alfred update check")
    {
    }
    ~UpdateCheck() override { stopThread(9000); }

    // starts the check (only the first call does anything)
    void start()
    {
        if (!started().exchange(true))
            startThread();
    }

    // 0 still asking (or not started), 1 a newer release (numbers and page filled in), 2 nothing newer or no answer
    static int state(int& major, int& minor, juce::String& page)
    {
        const int s = result().load();
        if (s == 1)
        {
            const juce::ScopedLock l(lock());
            major = data().major;
            minor = data().minor;
            page = data().url;
        }
        return s;
    }

    // the newer release's installer for this system, straight from GitHub ("" when there is none)
    static juce::String asset()
    {
        const juce::ScopedLock l(lock());
        return data().asset;
    }

    // for tests: pretend the release has this installer
    static void setAssetForTest(const juce::String& u)
    {
        const juce::ScopedLock l(lock());
        data().asset = u;
    }

    // opens the release page in the browser (only github.com addresses)
    static void openPage(const juce::String& page)
    {
        if (page.startsWith("https://github.com/") && !page.containsAnyOf(" \"'`<>"))
            juce::URL(page).launchInDefaultBrowser();
    }

private:
    // what the check found: the version, the release page and the installer's address
    struct Data
    {
        int major = 0, minor = 0;
        juce::String url, asset;
    };

    // The shared state, as function-local statics: made on first use, the same for every window.
    static std::atomic<bool>& started()
    {
        static std::atomic<bool> v{ false };
        return v;
    }

    static std::atomic<int>& result()
    {
        static std::atomic<int> v{ 0 };
        return v;
    }

    static juce::CriticalSection& lock()
    {
        static juce::CriticalSection c;
        return c;
    }

    static Data& data()
    {
        static Data d;
        return d;
    }

    // The background thread: one request for the newest release, read (up to 2 MB), parsed, stored.
    // Why this order: commit c31caac, 2026-12-10 (until then GitHub's API was asked first).
    // Where it comes from, in this order. All three answer in the shape of GitHub's API ("tag_name", "html_url",
    // "assets"). GitHub's API allows only 60 requests an hour per internet connection (a whole school shares one), so
    // it is the last resort: the first two are plain files that have no such limit.
    void run() override
    {
        static const char* const sources[] = {
            "https://dmajorsound.com/software/dl.php?t=alfred&info=release",
            "https://raw.githubusercontent.com/dmajorsound/Collector/versions/releases/Alfred-Denoiser.json",
            "https://api.github.com/repos/dmajorsound/Alfred-Denoiser/releases?per_page=1", // newest, betas included
        };

        int status = 0;
        std::string js;
        for (const char* source : sources)
        {
            if (threadShouldExit())
                break;

            status = 0;
            js.clear();
            const juce::URL api(source);
            const auto opts =
                juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                    .withConnectionTimeoutMs(4000)
                    .withExtraHeaders("Accept: application/vnd.github+json\r\nUser-Agent: Alfred/" JucePlugin_VersionString)
                    .withStatusCode(&status);

            if (auto in = api.createInputStream(opts))
            {
                char buf[4096];
                while (!threadShouldExit() && !in->isExhausted() && js.size() < 2000000)
                {
                    const int n = in->read(buf, (int)sizeof(buf));
                    if (n <= 0)
                        break;
                    js.append(buf, (size_t)n);
                }
            }

            if (status == 200 && js.find("\"tag_name\"") != std::string::npos)
                break; // a release: done
            status = 0; // this source doesn't answer: the next one
        }

        // no answer, an error, or nothing newer: done
        std::string tag, url;
        if (status != 200 || threadShouldExit() || !alfred_update::parse(js, JucePlugin_VersionString, tag, url))
        {
            result() = 2;
            return;
        }

        // the installer for this system (none on Linux: there the note opens the release page)
        const auto v = alfred_update::versionParts(tag);
#if JUCE_MAC
        const bool mac = true;
#else
        const bool mac = false;
#endif
        std::string asset;
#if JUCE_MAC || JUCE_WINDOWS
        asset = alfred_update::assetUrl(js, "https://github.com/dmajorsound/Alfred-Denoiser/releases/download/", mac);
#else
        (void)mac;
#endif

        {
            const juce::ScopedLock l(lock());
            data().major = v[0];
            data().minor = v[1];
            data().url = juce::String(url);
            data().asset = juce::String(asset);
        }
        result() = 1;
    }
};
