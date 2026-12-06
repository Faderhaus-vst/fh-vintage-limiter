#pragma once

// Editor-Bild (EditorSnapshot) ohne Host: Ist PB_DEMO gesetzt, läuft die echte DSP-Klasse einmal über ein
// Testsignal (Schläge + Ton mit wechselnder Lautstärke) und füllt damit den Verlauf. Sonst bleibt er leer.

#include <juce_audio_processors/juce_audio_processors.h>
#include "PbDisplays.h"
#include "DynCore.h"

namespace dyn
{
    inline bool demoRequested() { return juce::SystemStats::getEnvironmentVariable ("PB_DEMO", {}).isNotEmpty(); }

    inline juce::AudioBuffer<float> demoSignal (double sr, double seconds)
    {
        juce::AudioBuffer<float> b (2, (int) (sr * seconds));
        juce::Random rng (7);
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double t = i / sr;
            const double beat = std::fmod (t, 0.5);
            const double phrase = 0.06 + 0.22 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * t / 3.0));
            double x = phrase * std::sin (juce::MathConstants<double>::twoPi * 220.0 * t);
            x += 0.75 * std::exp (-beat / 0.08) * std::sin (juce::MathConstants<double>::twoPi * 55.0 * beat);
            x += 0.25 * std::exp (-beat / 0.01) * (rng.nextFloat() * 2.0f - 1.0f);
            if (t > 4.6 && t < 5.2)
                x *= 0.02;   // kurze Pause
            b.setSample (0, i, (float) x);
            b.setSample (1, i, (float) x);
        }
        return b;
    }

    /** process: verarbeitet einen Block; frame: holt danach den Anzeigewert ab. 30 Bilder pro Sekunde. */
    inline std::vector<pb::HistoryDisplay::Frame> demoFrames (std::function<void (juce::AudioBuffer<float>&)> process,
                                                          std::function<pb::HistoryDisplay::Frame()> frame)
    {
        constexpr double sr = 48000.0;
        auto signal = demoSignal (sr, 6.0);
        const int hop = (int) (sr / 30.0);
        std::vector<pb::HistoryDisplay::Frame> frames;
        juce::AudioBuffer<float> block (2, hop);
        for (int start = 0; start + hop <= signal.getNumSamples(); start += hop)
        {
            for (int ch = 0; ch < 2; ++ch)
                block.copyFrom (ch, 0, signal, ch, start, hop);
            process (block);
            frames.push_back (frame());
        }
        return frames;
    }

    /** Standard-Abholung aus einem Meter: Eingang/Ausgang in dBFS, Absenkung in dB. */
    inline pb::HistoryDisplay::Frame takeFrame (Meter& m)
    {
        pb::HistoryDisplay::Frame f;
        f.inDb = toDb (m.input.exchange (0.0f));
        f.outDb = toDb (m.output.exchange (0.0f));
        f.gainDb = m.reduction.exchange (0.0f);
        return f;
    }

    /** Parameter aus der Anzeige setzen (Ziehen einer Linie), mit Geste für die Automation. */
    inline void setParameter (juce::AudioProcessorValueTreeState& params, const juce::String& id, float value)
    {
        if (auto* p = params.getParameter (id))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (value));
            p->endChangeGesture();
        }
    }
}
