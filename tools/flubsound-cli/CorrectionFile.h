// Flubsound Pro CLI - `--correction <ParametricEQ.txt>` (process / batch /
// demo; docs/13 S07, docs/11 E15).
//
// The file is read as the app's Settings > Correction > Import reads it: at
// most 256 KB, UTF-8 (with or without a byte-order mark) or UTF-16 with a
// byte-order mark, parsed by eqtext::parse (AutoEQ / Equalizer APO / Peace
// ParametricEQ syntax; refusals and warnings as in the app) and kept in the
// app's stored form, eqtext::format, which parses back to the same curve.
//
// A render applies it through flub::DeviceCorrection with the settings the
// app gives an imported, enabled curve (correctionSettings: on, no Compare,
// no headroom allowance): the file's Preamp lines, its filters and the
// stage's own automatic preamp (docs/11 E11, so no sine leaves it louder
// than it entered), after the chain - where the app's MixEngine runs it
// (between the strip sum and the master limiter). Zero latency.
#pragma once

#include "flub/dsp/DeviceCorrection.h"

#include <string>
#include <vector>

namespace flub::cli
{
struct CorrectionFile
{
    std::string path;                  // as given
    std::string name;                  // the file name ("My Headset ParametricEQ.txt")
    CorrectionCurve curve;
    std::string text;                  // eqtext::format (curve): the form the app stores
    std::vector<std::string> warnings; // eqtext::parse's notes ("line 7: ...")
};

/** Reads and parses `path` (see the header comment). Returns false with a
    message ("<file>: line 3: ...") on failure. Non-RT. */
bool loadCorrectionFile (const std::string& path, CorrectionFile& out, std::string& error);

/** The settings the app hands its DeviceCorrection for an imported curve
    that is on (EngineController::applyDeviceCorrection). */
DeviceCorrectionSettings correctionSettings (const CorrectionCurve& curve);

/** What Settings > Correction's status line shows: the automatic preamp of
    the stage at `sampleRate` and the predicted maximum boost it came from. */
struct CorrectionSummary
{
    int filters = 0;
    float preampDb = 0.0f;     // <= 0
    double maxBoostDb = 0.0;   // the curve's maximum over 20 Hz - 20 kHz, its Preamp lines included
    double maxBoostHz = 1000.0;
};

CorrectionSummary summariseCorrection (const CorrectionCurve& curve, double sampleRate);

/** "name  -  6 filters  -  preamp 0.0 dB (max boost -0.6 dB at 395 Hz)", as
    Settings > Correction's status line reads it (SettingsDialog::
    describeDeviceCorrection). */
std::string describeCorrection (const std::string& name, const CorrectionSummary& summary);
} // namespace flub::cli
