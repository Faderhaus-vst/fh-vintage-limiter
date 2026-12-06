#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "DynCore.h"
#include "TruePeak.h"
#include <array>
#include <vector>

/**
    DSP von FH Vintage Limiter: analog wirkender Mastering-Limiter. Ohne JUCE-Processor, damit der Test ihn direkt
    messen kann. Stereo gekoppelt, Mono geht auch.

    Signalweg:
        Threshold (= Eingangsverstärkung um -Threshold) ->
        A  „analoge“ Regelstufe ohne Vorausschau: Spitzen-Erkennung, weiches Knie zur Ceiling, Attack/Release
           je Modus und Character - lässt Transienten je nach Modus durch und färbt die Regelung ->
        B  Sättigung des Modus relativ zur Ceiling (rundet, was A durchlässt) ->
        C  Sicherung mit 1 ms Vorausschau: hält die Ceiling auf das Sample genau ein, mit True Peak auch zwischen
           den Samples (Teilpunkte des BS.1770-Messfilters + feine Interpolation, Rand 0,1 dB).

    Latenz: konstant 2 x 16 + 1 ms (Vorausschau) - 1 Samples (48 kHz: 79), unabhängig von Modus und True Peak (kein
    Sprung beim Umschalten). Das Minimum der Sicherung gilt über das ganze Interpolationsfenster (+-16 Samples), sonst
    erzeugt die wechselnde Verstärkung selbst neue Zwischen-Spitzen.

    Modi (Index = gespeicherter Wert, Reihenfolge nie ändern), von weich bis hart:
        0 Soft    langsam, Knie 10 dB, Band-Sättigung - dicht und rund
        1 Warm    mittel, Knie 6 dB, Röhren-Sättigung (gerade Obertöne)
        2 Punchy  späte Attack (Transienten kommen durch), Knie 3 dB, kubischer Clipper rundet sie
        3 Hard    sehr schnell, fast hartes Knie, kaum Färbung - der sauberste Modus
    Character 0..100 %: von langsam/sanft (0) bis schnell/aggressiv mit mehr Färbung (100).
*/
class VintageLimiterDsp
{
public:
    enum Mode { soft = 0, warm, punchy, hard, numModes };

    struct Settings
    {
        int mode = warm;
        float thresholdDb = 0.0f;    // -24..0: um so viel wird hineingefahren
        float ceilingDb = -0.3f;     // -12..0
        float character = 0.5f;      // 0..1
        bool truePeak = true;
    };

    struct ModeSpec
    {
        float attackSlowMs, attackFastMs, releaseSlowMs, releaseFastMs, kneeDb, saturation;
    };
    static const ModeSpec& spec (int mode) noexcept;

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();

    /** Verarbeitet den Block an Ort und Stelle. Einstellungen werden pro Block übernommen und geglättet. */
    void process (juce::AudioBuffer<float>&, const Settings&);

    /** Latenz in Samples für eine Abtastrate (konstant). */
    static int latencySamples (double sampleRate) noexcept { return 2 * interpHalfTaps + lookaheadSamples (sampleRate) - 1; }
    static int lookaheadSamples (double sampleRate) noexcept { return juce::jmax (8, (int) std::lround (sampleRate * 0.001)); }
    int getLatencySamples() const noexcept { return latencySamples (sampleRate); }

    /** Sättigung des Modus, u relativ zur Ceiling (1 = Ceiling), Steigung 1 um 0. */
    static float shape (int mode, float u) noexcept;

    /** Absenkung (dB) der Regelstufe A für einen Pegel relativ zur Ceiling (statisch). */
    static float stageACurveDb (int mode, float levelOverCeilingDb) noexcept;

    float getReductionDb() const noexcept { return grNow; }
    dyn::Meter meter;

    static constexpr int interpHalfTaps = 16;
    static constexpr float truePeakMarginDb = 0.1f;

private:
    struct Channel
    {
        PeakInterpolator tp;
        std::vector<float> delay;
        float dcIn = 0.0f, dcOut = 0.0f;
    };

    double sampleRate = 44100.0;
    int channels = 2, W = 48, D = 79, delaySize = 1, writePos = 0;
    std::array<Channel, 2> ch;

    // Stufe A
    dyn::SlidingMax peakHold;
    float grA = 0.0f;
    // Stufe C
    dyn::SlidingMax minHold;              // gleitendes Minimum über -e
    std::vector<float> avgRing;
    double avgSum = 0.0;
    int avgPos = 0, avgCount = 0;
    float relEnv = 1.0f, prevInterval = 1.0f;
    float grNow = 0.0f;

    int currentMode = warm, previousMode = warm;
    float modeFade = 1.0f;
    bool first = true;

    juce::SmoothedValue<float> preGain, ceiling, character, tpAmount;
};
