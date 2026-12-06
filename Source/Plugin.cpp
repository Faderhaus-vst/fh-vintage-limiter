#include "PbPlugin.h"
#include "PbLayout.h"
#include "VintageLimiterDsp.h"
#include "DynDemo.h"

using namespace juce;

/** Anzeige (7b, §6.11): links VU-Meter (Absenkung, 250 px), rechts der Verlauf wie beim Limiter, 10 px Abstand.
    Durchsichtig auf der Platte; Hell/Dunkel und pc bekommt der Verlauf (pb::Display) vom Editor, das VU-Meter
    zeichnet mit dem LookAndFeel des Fensters. */
class VintageDisplay : public Component, private pb::i18n::Listener
{
public:
    VintageDisplay (std::unique_ptr<pb::HistoryDisplay> h, std::shared_ptr<std::atomic<float>> gr)
        : history (std::move (h)), reduction (std::move (gr)),
          // Kit-VU (pb::VuPanel): Absenkung als negativer VU-Wert, Nadel von 0 VU nach links
          vu ("label.gainReduction", pb::VuPanel::Source::vu, [r = reduction] { return -r->load(); })
    {
        pb::setTooltipKey (vu.getMeter(), "tip.vu");
        vu.setValue (-reduction->load());
        addAndMakeVisible (vu);
        addAndMakeVisible (*history);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        vu.setBounds (r.removeFromLeft (250));
        r.removeFromLeft (10);
        history->setBounds (r);
    }

    void languageChanged() override { vu.updateTexts(); }

private:
    std::unique_ptr<pb::HistoryDisplay> history;
    std::shared_ptr<std::atomic<float>> reduction;
    pb::VuPanel vu;
};

/**
    FH Vintage Limiter: analog wirkender Mastering-Limiter (Reihe Mastering Essentials).
    Modi Soft, Warm, Punchy, Hard; Threshold (hineinfahren), Ceiling, Character, True Peak.
    Latenz konstant 32 Samples + 1 ms Vorausschau - 1 (48 kHz: 79 Samples), gemeldet.
*/
class VintageLimiterProcessor : public pb::Processor
{
public:
    VintageLimiterProcessor() : pb::Processor (createLayout()) {}

    static pb::Layout createLayout()
    {
        pb::Layout layout;
        layout.add (pb::choiceParam ("mode", "param.mode",
                                     { "choice.mode.soft", "choice.mode.warm", "choice.mode.punchy", "choice.mode.hard" },
                                     VintageLimiterDsp::warm));
        layout.add (pb::dbParam ("threshold", "param.threshold", -24.0f, 0.0f, 0.0f));
        layout.add (pb::dbParam ("ceiling", "param.ceiling", -12.0f, 0.0f, -0.3f));
        layout.add (pb::percentParam ("character", "param.character", 0.5f));
        layout.add (pb::boolParam ("truePeak", "param.truePeak", true));
        return layout;
    }

    StringArray getEditorParameters() const override { return { "mode", "threshold", "ceiling", "character", "truePeak" }; }
    Point<int> getEditorSize() const override { return { 860, 480 }; }
    Colour getPluginColour() const override { return Colour (0xfff0643c); }   // Schema 7b: Vintage Limiter

    // Werks-Presets für den Master. Nur Abweichungen vom Standard (Warm, Threshold 0, Ceiling -0,3, Character 50 %,
    // True Peak an). Modus: 0 Soft, 1 Warm, 2 Punchy, 3 Hard.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        return {
            { "Dezent",  "preset.transparentCatch", { { "mode", 3 }, { "threshold", -2 }, { "character", 30 } } },
            { "Dezent",  "preset.gentleSoft",       { { "mode", 0 }, { "threshold", -3 }, { "character", 30 } } },
            { "Master",  "preset.warmMaster",       { { "threshold", -6 } } },
            { "Master",  "preset.denseSoft",        { { "mode", 0 }, { "threshold", -8 }, { "character", 60 } } },
            { "Master",  "preset.punchyLoud",       { { "mode", 2 }, { "threshold", -8 } } },
            { "Master",  "preset.clubLoud",         { { "mode", 2 }, { "threshold", -12 }, { "ceiling", -0.5f }, { "character", 80 } } },
            { "Master",  "preset.streamingSafe",    { { "mode", 3 }, { "threshold", -4 }, { "ceiling", -1 }, { "character", 40 } } },
            { "Master",  "preset.broadcastSafe",    { { "mode", 3 }, { "threshold", -6 }, { "ceiling", -2 }, { "character", 20 } } },
            { "Kreativ", "preset.tubeCrunch",       { { "threshold", -16 }, { "character", 100 } } },
            { "Kreativ", "preset.drumSmash",        { { "mode", 2 }, { "threshold", -18 }, { "character", 100 }, { "truePeak", 0 } } },
        };
    }

    std::unique_ptr<Component> createDisplay() override
    {
        // Absenkung für das VU-Meter: der Verlauf holt die Messwerte ab und reicht die letzte Absenkung weiter
        auto reduction = std::make_shared<std::atomic<float>> (0.0f);
        auto d = std::make_unique<pb::HistoryDisplay> ([this, reduction]
        {
            const auto f = dyn::takeFrame (dsp.meter);
            reduction->store (f.gainDb);
            return f;
        });
        d->gainRangeDb = 60.0f;   // GR-Meter auf der Pegelskala (Alu v2, wie FH Compressor): 12 dB je Rasterlinie
        d->lineLabels = pb::HistoryDisplay::LineLabels::merged;   // Threshold und Ceiling dicht beieinander: eine Zeile "A · B"
        d->lines.push_back ({ "param.threshold", [this] { return param ("threshold"); },
                              [this] (float db) { dyn::setParameter (params, "threshold", jmax (-24.0f, db)); }, true });
        d->lines.push_back ({ "param.ceiling", [this] { return param ("ceiling"); },
                              [this] (float db) { dyn::setParameter (params, "ceiling", jmax (-12.0f, db)); } });
        pb::setTooltipKey (*d, "tip.history");

        if (dyn::demoRequested())
        {
            auto demo = std::make_unique<VintageLimiterDsp>();
            demo->prepare (48000.0, 1600, 2);
            const auto s = settings();
            const auto frames = dyn::demoFrames ([&] (AudioBuffer<float>& b) { demo->process (b, s); },
                                                 [&] { return dyn::takeFrame (demo->meter); });
            d->fill (frames);
            if (! frames.empty())
                reduction->store (frames.back().gainDb);
        }
        return std::make_unique<VintageDisplay> (std::move (d), reduction);
    }

    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
        setDspLatency (dsp.getLatencySamples());
    }

    void resetDsp() override { dsp.reset(); }

    void processDsp (AudioBuffer<float>& buffer) override { dsp.process (buffer, settings()); }

private:
    VintageLimiterDsp::Settings settings() const
    {
        VintageLimiterDsp::Settings s;
        s.mode = roundToInt (param ("mode"));
        s.thresholdDb = param ("threshold");
        s.ceilingDb = param ("ceiling");
        s.character = param ("character");
        s.truePeak = param ("truePeak") > 0.5f;
        return s;
    }

    VintageLimiterDsp dsp;
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VintageLimiterProcessor(); }
