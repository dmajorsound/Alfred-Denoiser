// Draws Alfred's interface without a host, into PNG files, and drives it with mouse and keys.
// usage: gfxtest WIDTH HEIGHT [N=value ...]      (N = parameter number, e.g. 9=1 for the Expert tab)
// then commands on stdin, one per line:
//   p N value       set parameter N           m x y      move the mouse (pixels)
//   d / u           left button down / up     r / R      right button down / up
//   s / S           shift down / up           a / A      alt down / up
//   k code          type a key                f n        draw n frames
//   w file.png      write the last frame      g N        print parameter N
//   i name value    plug-in info: neural, update, upda, updb, updl, updprog
//   t text          the update note's tooltip
//   learn           a noise print is learned from the test signal (pmode 2)
//   i logunseen n / i logerror 0|1     the error log note in the footer
//   log level when|text                adds an entry to the error log panel (newest first, as the editor fills it)

#include "../src/ui/AlfredView.h"
#include "../src/dsp/AlfredDsp.h"
#include <juce_graphics/juce_graphics.h>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

// Stands in for the plug-in: keeps the parameter values and a sound engine, and prints the requests it gets.
struct TestHost : AlfredView::Host
{
    double v[26] = { 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 50, 0, 0, 0, 0 };
    AlfredDsp engine;
    double param(int i) const override { return i >= 1 && i <= 25 ? v[i] : 0; }
    void setParam(int i, double x) override
    {
        if (i >= 1 && i <= 25)
            v[i] = x;
    }
    void touch(uint64_t, bool) override {}
    const AlfredDsp& dsp() const override { return engine; }
    void learn() override { engine.requestLearn = true; }
    void clearPrint() override { engine.requestClear = true; }
    void openManual() override { std::printf("open manual\n"); }
    void updateClick() override { std::printf("update click\n"); }
    void updateMenu() override { std::printf("update menu\n"); }
    void logSeen() override { std::printf("log seen\n"); }
    void logSave() override { std::printf("log save\n"); }
    void logSend() override { std::printf("log send\n"); }
    void logClear() override { std::printf("log clear\n"); }

    // the parameter values as the sound engine wants them (as AlfredProcessor::engineParams)
    AlfredDsp::Params params() const
    {
        AlfredDsp::Params p;
        p.signalDb = v[1];
        p.noiseDb = v[2];
        p.reverbDb = v[3];
        p.power = v[4] >= 0.5;
        p.solo = (int)v[5];
        p.muteSignal = v[6] >= 0.5;
        p.muteNoise = v[7] >= 0.5;
        p.muteReverb = v[8] >= 0.5;
        p.noiseThrDb = v[10];
        p.tonalThrDb = v[11];
        for (int b = 0; b < 5; ++b)
            p.bandThrDb[b] = v[12 + b];
        p.enhance = v[17];
        p.delta = (int)v[19];
        p.sfx = v[20] >= 0.5;
        p.preserve = v[21];
        p.analyzer = true;
        return p;
    }
    // some audio, so the spectrum and the meters have something to show
    void feed(int blocks)
    {
        juce::Random rnd(1);
        for (int b = 0; b < blocks; ++b)
        {
            engine.block(params(), true, false, false);
            for (int i = 0; i < 512; ++i)
            {
                const double t = (pos++) / 48000.0;
                double s = 0.05 * (rnd.nextDouble() * 2 - 1) +
                           0.2 * std::sin(2 * 3.14159265 * 220 * t) * (std::fmod(t, 0.6) < 0.35);
                double r = s;
                engine.processSample(s, r);
            }
        }
    }
    long pos = 0;
};

int main(int argc, char** argv)
{
    const int w = argc > 1 ? std::atoi(argv[1]) : 664, h = argc > 2 ? std::atoi(argv[2]) : 652;
    TestHost host;
    for (int i = 3; i < argc; ++i)
    {
        int idx = 0;
        double v = 0;
        if (std::sscanf(argv[i], "%d=%lf", &idx, &v) == 2)
            host.setParam(idx, v);
    }
    host.engine.prepare(48000);
    host.feed(200);
    AlfredView view;
    AlfredView::Input in;
    AlfredView::Info info;
    info.version = "0.51 beta";
    Canvas canvas;
    juce::Image img(juce::Image::ARGB, w, h, true, juce::SoftwareImageType());
    auto frame = [&]()
    {
        img.clear(img.getBounds(), juce::Colours::black);
        canvas.begin(img);
        view.frame(canvas, w, h, in, host, info);
        canvas.end();
    };
    std::string line;
    while (std::getline(std::cin, line))
    {
        std::istringstream s(line);
        std::string c;
        s >> c;
        if (c == "m")
            s >> in.mouseX >> in.mouseY;
        else if (c == "d")
            in.cap |= 1;
        else if (c == "u")
            in.cap &= ~1;
        else if (c == "r")
            in.cap |= 2;
        else if (c == "R")
            in.cap &= ~2;
        else if (c == "s")
            in.cap |= 8;
        else if (c == "S")
            in.cap &= ~8;
        else if (c == "a")
            in.cap |= 16;
        else if (c == "A")
            in.cap &= ~16;
        else if (c == "k")
        {
            int k;
            s >> k;
            in.keys.push_back(k);
        }
        else if (c == "p")
        {
            int i;
            double v;
            s >> i >> v;
            host.setParam(i, v);
        }
        else if (c == "g")
        {
            int i;
            s >> i;
            std::printf("%d = %g\n", i, host.param(i));
        }
        else if (c == "f")
        {
            int n;
            s >> n;
            for (int i = 0; i < n; ++i)
                frame();
        }
        else if (c == "log")
        {
            AlfredView::Info::LogLine l;
            s >> l.level;
            std::string rest;
            std::getline(s, rest);
            if (!rest.empty() && rest[0] == ' ')
                rest.erase(0, 1);
            const size_t bar = rest.find('|');
            l.when = rest.substr(0, bar);
            l.text = bar == std::string::npos ? std::string() : rest.substr(bar + 1);
            info.log.push_back(l);
        }
        else if (c == "learn")
        {
            host.engine.requestLearn = true;
            host.feed(40);
            host.engine.requestLearn = true;
            host.feed(4);
        }
        else if (c == "t")
        {
            std::string t;
            std::getline(s, t);
            if (!t.empty() && t[0] == ' ')
                t.erase(0, 1);
            info.updTip = t;
        }
        else if (c == "i")
        {
            std::string nm;
            double v;
            s >> nm >> v;
            if (nm == "neural")
                info.neural = (int)v;
            else if (nm == "update")
                info.update = v >= 0.5;
            else if (nm == "upda")
                info.updA = (int)v;
            else if (nm == "updb")
                info.updB = (int)v;
            else if (nm == "updl")
                info.updDl = (int)v;
            else if (nm == "updprog")
                info.updProg = v;
            else if (nm == "logunseen")
                info.logUnseen = (int)v;
            else if (nm == "logerror")
                info.logError = v >= 0.5;
        }
        else if (c == "w")
        {
            std::string fn;
            s >> fn;
            juce::File f(fn);
            f.deleteFile();
            juce::FileOutputStream os(f);
            juce::PNGImageFormat png;
            png.writeImageToStream(img, os);
        }
    }
    return 0;
}
