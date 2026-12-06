// FH Vintage Limiter: Wörterbuch Englisch/Deutsch (Schlüssel, Englisch, Deutsch). Anleitung: FH Kit\I18N.md.
#include "PbI18n.h"

const pb::i18n::Table& pb::i18n::pluginStrings()
{
    static const Table table {
        // Parameter (Host und Editor)
        { "param.mode",      "Mode",       "Modus" },
        { "param.threshold", "Threshold",  "Threshold" },
        { "param.ceiling",   "Ceiling",    "Ceiling" },
        { "param.character", "Character",  "Charakter" },
        { "param.truePeak",  "True Peak",  "True Peak" },

        // Auswahl (Reihenfolge = gespeicherter Index)
        { "choice.mode.soft",   "Soft",    "Weich" },
        { "choice.mode.warm",   "Warm",    "Warm" },
        { "choice.mode.punchy", "Punchy",  "Knackig" },
        { "choice.mode.hard",   "Hard",    "Hart" },

        // Anzeige
        { "tip.history", "History: input (area), output (line), gain reduction (from the top, line = peak of the last 1.5 s). "
                         "Drag the threshold line (input above it gets limited) and the ceiling line.",
                         "Verlauf: Eingang (Fläche), Ausgang (Linie), Absenkung (von oben, Strich = Spitze der letzten 1,5 s). "
                         "Threshold-Linie (darüber wird begrenzt) und Ceiling-Linie zum Ziehen." },
        { "label.gainReduction", "Gain Reduction", "Gain Reduction" },
        { "tip.vu",              "VU meter: gain reduction with analog ballistics (300 ms)",
                                 "VU-Meter: Absenkung mit analoger Ballistik (300 ms)" },

        // Werks-Presets (Kategorien Dezent und Kreativ stehen im Kit)
        { "Master",                  "Master",              "Master" },
        { "preset.transparentCatch", "Transparent Catch",   "Unauffällig abfangen" },
        { "preset.gentleSoft",       "Gentle and Soft",     "Sanft und weich" },
        { "preset.warmMaster",       "Warm Master",         "Warmer Master" },
        { "preset.denseSoft",        "Dense and Round",     "Dicht und rund" },
        { "preset.punchyLoud",       "Loud with Punch",     "Laut mit Punch" },
        { "preset.clubLoud",         "Club Loud",           "Laut für den Club" },
        { "preset.streamingSafe",    "Streaming Safe",      "Sicher fürs Streaming" },
        { "preset.broadcastSafe",    "Broadcast Safe",      "Sicher für Rundfunk" },
        { "preset.tubeCrunch",       "Tube Crunch",         "Röhre am Anschlag" },
        { "preset.drumSmash",        "Drum Smash",          "Drums zerquetschen" },
    };
    return table;
}
