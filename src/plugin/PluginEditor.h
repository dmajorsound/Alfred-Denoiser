// Alfred's editor window: the bridge between JUCE and the interface (AlfredView).
//
// It collects mouse and keys into AlfredView::Input, runs a frame of the view on a timer into an off-screen image,
// and shows that image. It also answers the view's requests (AlfredView::Host): parameters, the noise print, the
// manual, the update note and the error log.

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "PluginProcessor.h"
#include "../ui/AlfredView.h"
#include "../ui/Canvas.h"
#include "UpdateCheck.h"
#include "UpdateDownload.h"
#include "ErrorLog.h"

class AlfredEditor : public juce::AudioProcessorEditor, private juce::Timer, private AlfredView::Host
{
public:
    explicit AlfredEditor(AlfredProcessor&);
    ~AlfredEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override {}

    // ---- input: every event goes into the view's Input and asks for a frame
    void mouseMove(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed(const juce::KeyPress&) override;
    void modifierKeysChanged(const juce::ModifierKeys&) override;

private:
    void timerCallback() override { drawFrame(false); }
    // Why (2026-11-26, 0.47 "lighter interface"): until then the interface drew a frame for every mouse event.
    // one frame of the interface. Not forced: skipped when the last frame was too recent - 60 frames a second while
    // the mouse is busy, 30 otherwise, and never more than a quarter of the message thread's time, so the host's own
    // window (play cursor, meters) always keeps running.
    void drawFrame(bool forced);
    bool tooEarly(double now) const;                       // whether the last frame was too recent for another one
    AlfredView::Info collectInfo();                        // what the view shows about the plug-in
    bool prepareImages(int width, int height);             // true when they are new (then everything is repainted)
    bool followLayout(double now);                         // true when the window took a new height
    juce::Rectangle<int> takeOverChanges(bool everything); // new frame -> shown; the area that changed (pixels)
    static juce::String versionText();                     // "0.51 beta"
    double lastFrameAt = 0.0, lastFrameMs = 0.0, lastInputAt = 0.0; // when, how long the last frame took, last input

    // a height asked of the host that it has not given yet (hosts resize plug-in windows when they get to it)
    int pendingH = 0;
    double pendingSince = 0.0;
    bool inPaint = false;

    int pixels(int points) const { return juce::jmax(1, juce::roundToInt(points * lastScale)); }

    void updateMouse(const juce::MouseEvent& e);
    void noteInput() { lastInputAt = juce::Time::getMillisecondCounterHiRes(); } // frames come faster for a moment
    int capFromMods(const juce::ModifierKeys& m) const; // buttons and modifier keys as AlfredView::Input::cap

    // ---- AlfredView::Host
    double param(int index) const override { return proc.param(index); }
    void setParam(int index, double value) override { proc.setParam(index, value); }
    void touch(uint64_t mask, bool endGesture) override { proc.touch(mask, endGesture); }
    const AlfredDsp& dsp() const override { return proc.dsp; }
    void learn() override { proc.dsp.requestLearn = true; }
    void clearPrint() override { proc.dsp.requestClear = true; }
    void openManual() override
    {
        juce::URL("https://dmajorsound.com/software/alfred/manual.html").launchInDefaultBrowser();
    }
    void updateClick() override;      // the note in the footer: download and install, install, or the page
    void updateMenu() override;       // its right-click menu
    std::string updateTip() override; // the text under the mouse for the note

    // the error log (ErrorLog.h): see AlfredView::Host
    void logSeen() override { ErrorLog::get().markSeen(); }
    void logSave() override;
    void logSend() override;
    void logClear() override { ErrorLog::get().clear(); }
    juce::File writeLog(const juce::File& file); // writes the log's report; returns the file, or {} when it failed
    static juce::String logFileName();           // "Alfred-log-2026-12-14-0912.txt"
    int lastUpdDl = 0;                           // the update download's state in the last frame

    // ---- state
    AlfredProcessor& proc;
    AlfredView view;
    AlfredView::Input input;
    Canvas canvas;
    juce::Image frame;                                    // the frame being drawn
    juce::Image shown;                                    // the frame that is on screen
    int lastWantKey = 0;                                  // the layout's height changes with the tab and the spectrum
    juce::SharedResourcePointer<UpdateCheck> updateCheck; // one for all open Alfred windows
    bool updFound = false;                                // a newer version is out
    int updA = 0, updB = 0;                               // its version number, as A.B
    juce::String updPage;                                 // its release page
    std::unique_ptr<juce::FileChooser> folderChooser;     // choosing the download folder (kept alive while open)
    std::unique_ptr<juce::FileChooser> logChooser;        // choosing where the log is saved
    int buttons = 0;                                      // mouse buttons held: 1 left, 2 right
    float lastScale = 1.0f;                               // the screen's pixel density (physical pixels per point)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlfredEditor)
};
