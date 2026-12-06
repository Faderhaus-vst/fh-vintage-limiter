// Messprogramm für FH Vintage Limiter - prüft Ceiling (Sample und True Peak), Regelkurve, Unterschiede der Modi
// und des Character-Reglers, gemeldete Latenz, Knackser beim Umschalten und dass nie NaN/Inf entsteht.
#include "VintageLimiterDsp.h"
#include "PbTest.h"
#include <memory>

using namespace pbtest;
using Dsp = VintageLimiterDsp;

namespace
{
    const char* modeName (int m) { static const char* n[] = { "Soft", "Warm", "Punchy", "Hard" }; return n[m]; }

    std::unique_ptr<Dsp> make (double sr, int channels = 2)
    {
        auto d = std::make_unique<Dsp>();
        d->prepare (sr, 512, channels);
        return d;
    }

    void run (Dsp& d, Buffer& x, const Dsp::Settings& s, int block = 256)
    {
        for (int start = 0; start < x.getNumSamples(); start += block)
        {
            const int len = juce::jmin (block, x.getNumSamples() - start);
            Buffer view (x.getArrayOfWritePointers(), x.getNumChannels(), start, len);
            d.process (view, s);
        }
    }

    /** Schlagzeugartiges Signal: Kick, Snare-Rauschen, Becken, Bass - Spitzen bis 0 dBFS, Stereo leicht verschieden. */
    Buffer drums (double sr, double seconds, int seed = 3)
    {
        juce::Random rng (seed);
        Buffer b (2, (int) (sr * seconds));
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double t = i / sr;
            const double beat = std::fmod (t, 0.5), off = std::fmod (t + 0.25, 0.5);
            const double kick = 0.8 * std::exp (-beat / 0.09) * std::sin (juce::MathConstants<double>::twoPi * (50.0 + 120.0 * std::exp (-beat / 0.02)) * beat);
            const double bass = 0.25 * std::sin (juce::MathConstants<double>::twoPi * 55.0 * t);
            for (int ch = 0; ch < 2; ++ch)
            {
                const double snare = 0.45 * std::exp (-off / 0.05) * (rng.nextDouble() * 2.0 - 1.0);
                const double hat = 0.12 * std::exp (-std::fmod (t, 0.125) / 0.01) * (rng.nextDouble() * 2.0 - 1.0);
                b.setSample (ch, i, (float) (kick + bass + snare + hat));
            }
        }
        return b;
    }

    /** True Peak nach BS.1770-4 (4 Teilpunkte, Messfilter) und fein (16 Teilpunkte, 2x32 Stützstellen). */
    float truePeakNorm (const Buffer& b)
    {
        float m = 0.0f;
        std::vector<float> w (12);
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            for (int i = 11; i < b.getNumSamples(); ++i)
            {
                for (int k = 0; k < 12; ++k)
                    w[(size_t) k] = b.getSample (ch, i - 11 + k);
                m = juce::jmax (m, PeakInterpolator::normPeak (w.data()), std::abs (b.getSample (ch, i)));
            }
        return m;
    }

    float truePeakFine (const Buffer& b)
    {
        float m = 0.0f;
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
        {
            PeakInterpolator p;
            p.prepare (16, 32, true);
            for (int i = 0; i < b.getNumSamples(); ++i)
                m = juce::jmax (m, p.push (b.getSample (ch, i)));
        }
        return m;
    }

    /** Absenkung nach jedem Block von 16 Samples. */
    std::vector<float> trace (Dsp& d, Buffer& x, const Dsp::Settings& s, int hop = 16)
    {
        std::vector<float> out;
        for (int start = 0; start + hop <= x.getNumSamples(); start += hop)
        {
            Buffer view (x.getArrayOfWritePointers(), x.getNumChannels(), start, hop);
            d.process (view, s);
            out.push_back (d.getReductionDb());
        }
        return out;
    }

    struct Harmonics { float h2 = -200.0f, h3 = -200.0f; };
    Harmonics harmonics (const Buffer& b, double hz, double sr, int start, int len)
    {
        const float f1 = magnitudeAt (b, hz, sr, 0, start, len);
        return { toDb (magnitudeAt (b, 2.0 * hz, sr, 0, start, len) / f1), toDb (magnitudeAt (b, 3.0 * hz, sr, 0, start, len) / f1) };
    }
}

int main()
{
    Report r ("FH Vintage Limiter");

    //--- 1: Latenz: gemeldet = gemessen ---------------------------------------------------------
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        const int expected = 32 + juce::jmax (8, (int) std::lround (sr * 0.001)) - 1;
        bool ok = Dsp::latencySamples (sr) == expected;
        juce::String detail;
        for (int mode = 0; mode < Dsp::numModes; ++mode)
            for (bool tp : { false, true })
            {
                auto d = make (sr);
                Dsp::Settings s;
                s.mode = mode;
                s.truePeak = tp;
                s.ceilingDb = 0.0f;
                auto x = impulse (8192, 1000);
                x.applyGain (0.05f);
                run (*d, x, s);
                const int at = indexOfPeak (x) - 1000;
                ok = ok && at == d->getLatencySamples();
                if (at != d->getLatencySamples())
                    detail << modeName (mode) << (tp ? "/TP " : " ") << at << " ";
            }
        r.check (ok, "Latenz @ " + juce::String ((int) sr / 1000) + " kHz: gemeldet " + juce::String (Dsp::latencySamples (sr))
                         + " Samples = gemessen (alle Modi, True Peak an/aus) " + detail);
    }

    //--- 2: Ceiling wird auf das Sample genau eingehalten ----------------------------------------
    {
        bool ok = true;
        float worst = -100.0f;
        int cases = 0;
        for (double sr : { 44100.0, 48000.0, 96000.0 })
            for (int mode = 0; mode < Dsp::numModes; ++mode)
                for (float c : { 0.0f, 0.5f, 1.0f })
                    for (bool tp : { false, true })
                        for (float ceil : { -1.0f, -0.1f })
                        {
                            auto d = make (sr);
                            Dsp::Settings s { mode, -18.0f, ceil, c, tp };
                            auto x = drums (sr, 2.0);
                            run (*d, x, s);
                            const float over = peakDb (x) - ceil;
                            worst = juce::jmax (worst, over);
                            ok = ok && over <= 1.0e-4f;
                            ++cases;
                        }
        r.check (ok, "Sample-Ceiling in " + juce::String (cases) + " Fällen eingehalten (Drums +18 dB hineingefahren, größte Abw. "
                         + fmt (worst, 5) + " dB)");
    }

    //--- 3: True Peak ---------------------------------------------------------------------------
    {
        float worstNorm = -100.0f, worstFine = -100.0f, offNorm = -100.0f, drumsFine = -100.0f, bandFine = -100.0f;
        // bandbegrenzt (bis 15 kHz), in Stößen: hier ist True Peak eindeutig
        for (double sr : { 44100.0, 48000.0 })
            for (int mode = 0; mode < Dsp::numModes; ++mode)
                for (float c : { 0.0f, 1.0f })
                {
                    auto d = make (sr);
                    Dsp::Settings s { mode, -15.0f, -1.0f, c, true };
                    Buffer x (2, (int) (2.0 * sr));
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < x.getNumSamples(); ++i)
                        {
                            const double t = i / sr, env = 0.3 + 0.7 * std::exp (-std::fmod (t, 0.25) / 0.04);
                            double v = 0.0;
                            int k = 0;
                            for (double hz : { 97.0, 997.0, 5003.0, 9001.0, 13007.0, 15013.0 })
                                v += 0.2 * std::sin (juce::MathConstants<double>::twoPi * hz * t + 0.9 * ++k + ch);
                            x.setSample (ch, i, (float) (env * v));
                        }
                    run (*d, x, s);
                    bandFine = juce::jmax (bandFine, toDb (truePeakFine (x)) + 1.0f);
                }
        for (double sr : { 44100.0, 48000.0 })
            for (int mode = 0; mode < Dsp::numModes; ++mode)
                for (float c : { 0.0f, 1.0f })
                {
                    auto d = make (sr);
                    Dsp::Settings s { mode, -15.0f, -1.0f, c, true };
                    auto x = drums (sr, 2.0, 5);
                    run (*d, x, s);
                    drumsFine = juce::jmax (drumsFine, toDb (truePeakFine (x)) + 1.0f);
                }
        for (double sr : { 44100.0, 48000.0 })
            for (int mode = 0; mode < Dsp::numModes; ++mode)
                for (float c : { 0.0f, 1.0f })
                {
                    for (bool tp : { true, false })
                    {
                        auto d = make (sr);
                        Dsp::Settings s { mode, -15.0f, -1.0f, c, tp };
                        auto x = drums (sr, 2.0, 11);
                        // dazu ein Ton knapp unter Nyquist/4: erzeugt Zwischen-Spitzen
                        for (int ch = 0; ch < 2; ++ch)
                            for (int i = 0; i < x.getNumSamples(); ++i)
                                x.setSample (ch, i, x.getSample (ch, i) + 0.4f * (float) std::sin (juce::MathConstants<double>::twoPi * sr * 0.2311 * i / sr + 0.7));
                        run (*d, x, s);
                        const float norm = toDb (truePeakNorm (x)) + 1.0f;
                        if (tp)
                        {
                            worstNorm = juce::jmax (worstNorm, norm);
                            worstFine = juce::jmax (worstFine, toDb (truePeakFine (x)) + 1.0f);
                        }
                        else
                            offNorm = juce::jmax (offNorm, norm);
                    }
                }
        r.check (worstNorm <= 0.01f, "True Peak an: BS.1770-Messung nie über der Ceiling (größte Abw. " + fmt (worstNorm, 3) + " dB)");
        r.check (bandFine <= 0.05f, "True Peak an, bandbegrenzt bis 15 kHz: feine Interpolation (16 Teilpunkte, 2x32 Stützstellen) höchstens +0,05 dB ("
                                        + fmt (bandFine, 3) + " dB)");
        r.check (drumsFine <= 0.5f, "Hinweis: Drums mit Rauschen bis Nyquist, feine Interpolation " + fmt (drumsFine, 3)
                                        + " dB - dort hängt True Peak vom Rekonstruktionsfilter ab, maßgeblich ist BS.1770 (oben)");
        r.check (worstFine <= 0.15f, "True Peak an, Drums + lauter 10-11-kHz-Ton (Extremfall): feine Interpolation höchstens +0,15 dB (gemessen "
                                         + fmt (worstFine, 3) + " dB; Norm-Messung oben ist maßgeblich)");
        r.check (offNorm > 0.2f, "True Peak aus: nur Sample-Spitzen, Zwischen-Spitzen bis " + fmt (offNorm, 2) + " dB über der Ceiling (erwartet)");
    }

    //--- 4: Regelkurve --------------------------------------------------------------------------
    {
        constexpr double sr = 48000.0;
        for (int mode = 0; mode < Dsp::numModes; ++mode)
        {
            juce::String detail;
            bool ok = true;
            for (float inDb : { -40.0f, -30.0f, -24.0f, -6.0f, 0.0f })
            {
                auto d = make (sr);
                Dsp::Settings s { mode, -12.0f, -1.0f, 0.5f, true };
                auto x = sine (1000.0, 1.5, sr, juce::Decibels::decibelsToGain (inDb));
                run (*d, x, s);
                const float got = peakDb (x, (int) (1.0 * sr), (int) (0.3 * sr));
                const float linear = inDb + 12.0f;
                if (linear < -12.0f)
                    ok = ok && near (got, linear, 0.3f);            // weit unter der Ceiling: nur Verstärkung
                else if (linear > 3.0f)
                    ok = ok && got <= -1.0f + 1.0e-4f && got > -1.0f - 2.5f;   // begrenzt: an der Ceiling
                detail << fmt (inDb, 0) << "->" << fmt (got, 2) << " ";
            }
            r.check (ok, juce::String ("Regelkurve ") + modeName (mode) + " (Threshold -12, Ceiling -1): " + detail);
        }

        // unter Threshold und Ceiling 0: Hard bleibt sauber (nur verzögert)
        auto d = make (sr);
        Dsp::Settings s { Dsp::hard, 0.0f, 0.0f, 0.5f, true };
        auto x = sine (1000.0, 1.0, sr, 0.1f);
        auto ref = x;
        run (*d, x, s);
        const int lat = d->getLatencySamples();
        float err = 0.0f;
        for (int i = lat + 2000; i < x.getNumSamples(); ++i)
            err = juce::jmax (err, std::abs (x.getSample (0, i) - ref.getSample (0, i - lat)));
        r.check (toDb (err / 0.1f) < -50.0f, "Hard bei -20 dBFS ohne Begrenzung: Abweichung " + fmt (toDb (err / 0.1f), 1) + " dB (nur verzögert)");

        // Hineinfahren macht lauter
        auto loud = [&] (float thr)
        {
            auto dd = make (sr);
            Dsp::Settings ss { Dsp::warm, thr, -0.3f, 0.5f, true };
            auto xx = drums (sr, 3.0);
            run (*dd, xx, ss);
            return rmsDb (xx, (int) sr, (int) (2.0 * sr));
        };
        const float l0 = loud (0.0f), l12 = loud (-12.0f);
        r.check (l12 > l0 + 2.0f, "Threshold -12 dB: Drums " + fmt (l12 - l0, 1) + " dB lauter (RMS) bei gleicher Ceiling");
    }

    //--- 5: Modi unterscheiden sich (Färbung und Regelzeit) --------------------------------------
    {
        constexpr double sr = 48000.0;
        Harmonics h[Dsp::numModes];
        float recovery[Dsp::numModes] {};
        juce::String detail, rel;
        for (int mode = 0; mode < Dsp::numModes; ++mode)
        {
            {
                auto d = make (sr);
                Dsp::Settings s { mode, -6.0f, -1.0f, 0.5f, false };
                auto x = sine (500.0, 1.5, sr, juce::Decibels::decibelsToGain (-6.0f));   // 0 dBFS an der Ceiling -1
                run (*d, x, s);
                h[mode] = harmonics (x, 500.0, sr, (int) (0.8 * sr), 24000);
                detail << modeName (mode) << " H2 " << fmt (h[mode].h2, 0) << "/H3 " << fmt (h[mode].h3, 0) << "  ";
            }
            {
                // Erholung nach 1 s Begrenzung: Zeit bis 63 % der Absenkung abgebaut sind
                auto d = make (sr);
                Dsp::Settings s { mode, -12.0f, -1.0f, 0.5f, false };
                auto x = sine (1000.0, 3.0, sr, 0.5f);
                for (int ch = 0; ch < 2; ++ch)
                    x.applyGain (ch, (int) (1.0 * sr), x.getNumSamples() - (int) (1.0 * sr), 0.03f);
                const auto v = trace (*d, x, s);
                const int end = (int) (1.0 * sr / 16) + d->getLatencySamples() / 16;
                const float hi = v[(size_t) end - 2];
                int k = end;
                while (k < (int) v.size() && v[(size_t) k] > hi * 0.368f)
                    ++k;
                recovery[mode] = (k - end) * 16 * 1000.0f / (float) sr;
                rel << modeName (mode) << " " << fmt (recovery[mode], 0) << " ms  ";
            }
        }
        r.check (h[Dsp::warm].h2 > h[Dsp::soft].h2 + 10.0f && h[Dsp::warm].h2 > h[Dsp::hard].h2 + 10.0f,
                 "Warm: deutlich 2. Oberton (Röhre) - " + detail);
        r.check (h[Dsp::punchy].h3 > h[Dsp::hard].h3 + 6.0f && h[Dsp::soft].h3 > h[Dsp::hard].h3 + 3.0f,
                 "Punchy und Soft färben (3. Oberton), Hard am saubersten");
        r.check (recovery[Dsp::soft] > recovery[Dsp::warm] && recovery[Dsp::warm] > recovery[Dsp::punchy]
                     && recovery[Dsp::punchy] > recovery[Dsp::hard] && recovery[Dsp::soft] > 3.0f * recovery[Dsp::hard],
                 "Erholung von weich bis hart immer schneller: " + rel);

        // Character: langsam/sanft -> schnell/aggressiv
        auto measure = [&] (float c, float& recoveryMs, float& h3)
        {
            {
                auto d = make (sr);
                Dsp::Settings s { Dsp::warm, -6.0f, -1.0f, c, false };
                auto x = sine (500.0, 1.5, sr, juce::Decibels::decibelsToGain (-6.0f));
                run (*d, x, s);
                const auto hh = harmonics (x, 500.0, sr, (int) (0.8 * sr), 24000);
                h3 = juce::jmax (hh.h2, hh.h3);
            }
            auto d = make (sr);
            Dsp::Settings s { Dsp::warm, -12.0f, -1.0f, c, false };
            auto x = sine (1000.0, 3.0, sr, 0.5f);
            for (int ch = 0; ch < 2; ++ch)
                x.applyGain (ch, (int) (1.0 * sr), x.getNumSamples() - (int) (1.0 * sr), 0.03f);
            const auto v = trace (*d, x, s);
            const int end = (int) (1.0 * sr / 16) + d->getLatencySamples() / 16;
            const float hi = v[(size_t) end - 2];
            int k = end;
            while (k < (int) v.size() && v[(size_t) k] > hi * 0.368f)
                ++k;
            recoveryMs = (k - end) * 16 * 1000.0f / (float) sr;
        };
        float r0 = 0, r1 = 0, h0 = 0, h1 = 0;
        measure (0.0f, r0, h0);
        measure (1.0f, r1, h1);
        r.check (r0 > 2.5f * r1 && h1 > h0 + 3.0f, "Character 0 -> 100 %: Erholung " + fmt (r0, 0) + " -> " + fmt (r1, 0) + " ms, stärkster Oberton "
                                                     + fmt (h0, 1) + " -> " + fmt (h1, 1) + " dB");
    }

    //--- 6: Stille, Mono, Knackser ----------------------------------------------------------------
    {
        constexpr double sr = 48000.0;
        {
            auto d = make (sr);
            Dsp::Settings s { Dsp::warm, -24.0f, -0.3f, 1.0f, true };
            auto x = silence (1.0, sr);
            run (*d, x, s);
            r.check (peak (x) == 0.0f, "Stille bleibt still (Warm, Threshold -24, Character 100 %)");
        }
        {
            auto d = make (sr, 1);
            Dsp::Settings s { Dsp::punchy, -18.0f, -1.0f, 0.5f, true };
            auto x = drums (sr, 2.0);
            Buffer mono (1, x.getNumSamples());
            mono.copyFrom (0, 0, x, 0, 0, x.getNumSamples());
            run (*d, mono, s);
            r.check (peakDb (mono) <= -1.0f + 1.0e-4f && allFinite (mono), "Mono: Ceiling eingehalten");
        }
        {
            // Umschalten von Modus, Character, Threshold, Ceiling und True Peak während der Begrenzung
            const float amp = 0.5f;
            float natural = 0.0f;
            for (int m = 0; m < Dsp::numModes; ++m)
                for (float c : { 0.0f, 1.0f })
                {
                    auto d = make (sr);
                    Dsp::Settings s { m, -12.0f, -1.0f, c, true };
                    auto x = sine (200.0, 1.0, sr, amp);
                    run (*d, x, s, 480);
                    Buffer tail (x.getArrayOfWritePointers(), 2, (int) (0.5 * sr), (int) (0.5 * sr));
                    natural = juce::jmax (natural, maxStep (tail));
                }
            auto d = make (sr);
            auto x = sine (200.0, 4.0, sr, amp);
            for (int start = 0, k = 0; start < x.getNumSamples(); start += 480, ++k)
            {
                const int step = k / 20;
                Dsp::Settings s { step % Dsp::numModes, step % 2 == 0 ? -12.0f : -6.0f, step % 3 == 0 ? -1.0f : -3.0f,
                                  (step % 4) / 3.0f, step % 2 == 1 };
                Buffer view (x.getArrayOfWritePointers(), 2, start, 480);
                d->process (view, s);
            }
            Buffer tail (x.getArrayOfWritePointers(), 2, (int) (0.5 * sr), x.getNumSamples() - (int) (0.5 * sr));
            const float st = maxStep (tail);
            r.check (st < natural * 1.15f, "Umschalten ohne Knackser (größter Sprung " + fmt (st, 4) + ", ruhig " + fmt (natural, 4) + ")");
        }
    }

    //--- 7: keine NaN/Inf -------------------------------------------------------------------------
    {
        bool finite = true, ceilOk = true;
        for (double sr : { 22050.0, 44100.0, 192000.0 })
            for (int mode = 0; mode < Dsp::numModes; ++mode)
            {
                auto d = make (sr);
                Dsp::Settings s { mode, -24.0f, -12.0f, 1.0f, true };
                auto x = noise (0.5, sr, 100.0f);   // +40 dBFS
                for (int i = 0; i < 64; ++i)
                    x.setSample (0, i, 1.0e-30f);
                for (int i = 64; i < 4000; ++i)
                    x.setSample (1, i, 1.0f);
                run (*d, x, s);
                finite = finite && allFinite (x);
                ceilOk = ceilOk && peakDb (x) <= -12.0f + 1.0e-4f;
                auto quiet = silence (0.5, sr);
                run (*d, quiet, s);
                finite = finite && allFinite (quiet);
            }
        r.check (finite && ceilOk, "Keine NaN/Inf, Ceiling gehalten: +40 dBFS Rauschen, Denormale, Gleichspannung, alle Modi, 22-192 kHz");
    }

    return r.finish();
}
