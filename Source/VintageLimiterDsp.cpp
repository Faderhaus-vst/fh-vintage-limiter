#include "VintageLimiterDsp.h"

namespace
{
    constexpr float smoothSeconds = 0.05f;
    constexpr float modeFadeSeconds = 0.02f;
    constexpr double holdMs = 5.0;   // Spitzenfenster der Stufe A: ruhig ab 200 Hz, darunter glättet die Attack
}

const VintageLimiterDsp::ModeSpec& VintageLimiterDsp::spec (int mode) noexcept
{
    //                                    Attack langsam/schnell, Release langsam/schnell, Knie, Sättigung
    static const ModeSpec specs[numModes] = { { 8.0f,  2.0f,  600.0f, 200.0f, 10.0f, 0.35f },    // Soft
                                              { 4.0f,  1.0f,  400.0f, 120.0f,  6.0f, 0.60f },    // Warm
                                              { 12.0f, 4.0f,  250.0f,  60.0f,  3.0f, 0.75f },    // Punchy
                                              { 1.0f,  0.2f,  150.0f,  30.0f,  0.5f, 0.10f } };  // Hard
    return specs[juce::jlimit (0, numModes - 1, mode)];
}

float VintageLimiterDsp::shape (int mode, float u) noexcept
{
    switch (mode)
    {
        case warm:
        {
            constexpr float b = 0.25f;
            const float tb = std::tanh (b);
            return (std::tanh (u + b) - tb) / (1.0f - tb * tb);
        }
        case punchy:
        {
            const float v = juce::jlimit (-1.5f, 1.5f, u);
            return v - (4.0f / 27.0f) * v * v * v;
        }
        case soft:
        case hard:
        default:
            return std::tanh (u);
    }
}

float VintageLimiterDsp::stageACurveDb (int mode, float levelOverCeilingDb) noexcept
{
    // Kennlinie gegen unendlich: oberhalb des Knies landet der Pegel auf der Ceiling
    return dyn::compressDb (levelOverCeilingDb, 0.0f, 1000.0f, spec (mode).kneeDb);
}

//==============================================================================
void VintageLimiterDsp::prepare (double newSampleRate, int, int numChannels)
{
    sampleRate = newSampleRate;
    channels = juce::jlimit (1, 2, numChannels);
    W = lookaheadSamples (sampleRate);
    D = latencySamples (sampleRate);
    delaySize = D + interpHalfTaps + 4;
    for (auto& c : ch)
    {
        c.tp.prepare (16, interpHalfTaps, true, true);
        c.delay.assign ((size_t) delaySize, 0.0f);
    }
    peakHold.prepare ((int) std::lround (holdMs * 0.001 * sampleRate));
    minHold.prepare (W + 2 * interpHalfTaps);   // Minimum über Vorausschau + Interpolationsfenster
    avgRing.assign ((size_t) W, 1.0f);
    for (auto* v : { &preGain, &ceiling, &character, &tpAmount })
        v->reset (sampleRate, smoothSeconds);
    reset();
}

void VintageLimiterDsp::reset()
{
    for (auto& c : ch)
    {
        c.tp.reset();
        std::fill (c.delay.begin(), c.delay.end(), 0.0f);
        c.dcIn = c.dcOut = 0.0f;
    }
    writePos = 0;
    peakHold.reset();
    grA = 0.0f;
    minHold.reset();
    std::fill (avgRing.begin(), avgRing.end(), 1.0f);
    avgSum = (double) W;
    avgPos = 0;
    avgCount = 0;
    relEnv = 1.0f;
    prevInterval = 1.0f;
    grNow = 0.0f;
    modeFade = 1.0f;
    first = true;
}

void VintageLimiterDsp::process (juce::AudioBuffer<float>& buffer, const Settings& s)
{
    const int n = buffer.getNumSamples();
    const int numCh = juce::jmin (channels, buffer.getNumChannels());
    if (n == 0 || numCh == 0)
        return;

    const int mode = juce::jlimit (0, numModes - 1, s.mode);
    const float targets[] = { dyn::fromDb (-juce::jlimit (-48.0f, 0.0f, s.thresholdDb)),
                              dyn::fromDb (juce::jlimit (-24.0f, 0.0f, s.ceilingDb)),
                              juce::jlimit (0.0f, 1.0f, s.character), s.truePeak ? 1.0f : 0.0f };
    juce::SmoothedValue<float>* values[] = { &preGain, &ceiling, &character, &tpAmount };
    for (int k = 0; k < (int) std::size (values); ++k)
    {
        if (first)
            values[k]->setCurrentAndTargetValue (targets[k]);
        values[k]->setTargetValue (targets[k]);
    }
    if (first)
        currentMode = previousMode = mode;
    else if (mode != currentMode)
    {
        previousMode = currentMode;
        currentMode = mode;
        modeFade = 0.0f;
    }
    first = false;

    // Zeiten je Block aus Modus und Character
    const auto& sp = spec (mode);
    const float c = character.getTargetValue();
    const float attackMs = sp.attackSlowMs + c * (sp.attackFastMs - sp.attackSlowMs);
    const float releaseMs = sp.releaseSlowMs + c * (sp.releaseFastMs - sp.releaseSlowMs);
    const float aCoef = dyn::coefficient (attackMs, sampleRate);
    const float rCoef = dyn::coefficient (releaseMs, sampleRate);
    const float cRel = 1.0f - dyn::coefficient (releaseMs * 0.25, sampleRate);   // Sicherung: Rückweg schneller als A
    const float dcCoef = 1.0f - (float) (juce::MathConstants<double>::twoPi * 10.0 / sampleRate);
    const float fadeStep = 1.0f / (modeFadeSeconds * (float) sampleRate);
    const float tpMargin = dyn::fromDb (-truePeakMarginDb);

    float inMax = 0.0f, outMax = 0.0f, grMax = 0.0f;
    float* data[2] = { buffer.getWritePointer (0), buffer.getWritePointer (numCh > 1 ? 1 : 0) };

    for (int i = 0; i < n; ++i)
    {
        const float pg = preGain.getNextValue();
        const float ce = ceiling.getNextValue();
        const float cc = character.getNextValue();
        const float tpa = tpAmount.getNextValue();
        if (modeFade < 1.0f)
            modeFade = juce::jmin (1.0f, modeFade + fadeStep);

        // --- A: analoge Regelstufe (ohne Vorausschau) ---
        float pk = 0.0f;
        for (int k = 0; k < numCh; ++k)
        {
            inMax = juce::jmax (inMax, std::abs (data[k][i]));
            pk = juce::jmax (pk, std::abs (data[k][i] * pg));
        }
        const float level = dyn::toDb (peakHold.push (pk)) - dyn::toDb (ce);
        const float target = stageACurveDb (mode, level);
        grA = target + (target > grA ? aCoef : rCoef) * (grA - target);
        const float gA = dyn::fromDb (-grA);

        // --- B: Sättigung relativ zur Ceiling, dann in die Vorausschau ---
        const float amount = juce::jmin (1.0f, sp.saturation * (0.25f + 0.75f * cc));
        const float ampPrev = juce::jmin (1.0f, spec (previousMode).saturation * (0.25f + 0.75f * cc));
        float pInt = 0.0f;
        const int rd0 = (writePos - interpHalfTaps + delaySize) % delaySize;       // Intervall [m-H, m-H+1]
        const int rd1 = (rd0 + 1) % delaySize;

        for (int k = 0; k < numCh; ++k)
        {
            auto& cs = ch[(size_t) k];
            const float v = data[k][i] * pg * gA;
            const float u = v / ce;
            float sat = v + amount * (ce * shape (currentMode, u) - v);
            if (modeFade < 1.0f)
            {
                const float before = v + ampPrev * (ce * shape (previousMode, u) - v);
                sat = before + modeFade * (sat - before);
            }
            const float diff = sat - v;
            cs.dcOut = diff - cs.dcIn + dcCoef * cs.dcOut;
            cs.dcIn = diff;
            const float y = v + cs.dcOut;

            cs.delay[(size_t) writePos] = y;
            const float tp = cs.tp.push (y);
            const float sp0 = juce::jmax (std::abs (cs.delay[(size_t) rd0]), std::abs (cs.delay[(size_t) rd1]));
            pInt = juce::jmax (pInt, sp0 + tpa * (juce::jmax (tp, sp0) - sp0));
        }

        // --- C: Sicherung (Minimum über W + 2H, gleitender Mittelwert über W) ---
        const float limitTo = ce * (1.0f + tpa * (tpMargin - 1.0f));
        const float rInt = pInt > limitTo ? limitTo / pInt : 1.0f;
        const float rSample = juce::jmin (rInt, prevInterval);   // Sample s gehört zu [s-1, s] und [s, s+1]
        prevInterval = rInt;
        relEnv = juce::jmin (rSample, relEnv + (1.0f - relEnv) * cRel);
        const float h = -minHold.push (-relEnv);
        avgSum += (double) h - (double) avgRing[(size_t) avgPos];
        avgRing[(size_t) avgPos] = h;
        avgPos = (avgPos + 1) % W;
        if (++avgCount >= 8192)   // Rundungsfehler der laufenden Summe tilgen
        {
            avgCount = 0;
            avgSum = 0.0;
            for (auto v : avgRing)
                avgSum += v;
        }
        const float gC = juce::jmin (1.0f, (float) (avgSum / (double) W));

        // Ausgang: Sample m - D
        const int out = (writePos - D + delaySize) % delaySize;
        for (int k = 0; k < numCh; ++k)
        {
            const float y = juce::jlimit (-ce, ce, ch[(size_t) k].delay[(size_t) out] * gC);
            data[k][i] = y;
            outMax = juce::jmax (outMax, std::abs (y));
        }
        writePos = (writePos + 1) % delaySize;

        grNow = grA - dyn::toDb (gC);
        grMax = juce::jmax (grMax, grNow);
    }

    dyn::Meter::raise (meter.input, inMax);
    dyn::Meter::raise (meter.output, outMax);
    dyn::Meter::raise (meter.reduction, grMax);
}
