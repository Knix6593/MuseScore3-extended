//=============================================================================
//  MuseScore
//  Music Composition & Notation
//
//  Parametric equalizer
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 2
//  as published by the Free Software Foundation and appearing in
//  the file LICENSE.GPL
//=============================================================================

#ifndef __EQUALIZER_H__
#define __EQUALIZER_H__

#include <atomic>
#include <vector>

#include "effects/effect.h"

namespace Ms {

//---------------------------------------------------------
//   EqBand
//    one second order filter
//---------------------------------------------------------

struct EqBand {
      enum Type { BELL, LOW_SHELF, HIGH_SHELF, LOW_CUT, HIGH_CUT, NOTCH, TYPES };

      bool on     { false };
      int type    { BELL };
      double freq { 1000.0 };       // Hz
      double gain { 0.0 };          // dB, bell and shelves only
      double q    { 1.0 };

      static bool hasGain(int type) { return type == BELL || type == LOW_SHELF || type == HIGH_SHELF; }
      bool flat() const             { return !on || (hasGain(type) && gain == 0.0); }
      };

struct EqCoefficients {
      double b0 { 1.0 }, b1 { 0.0 }, b2 { 0.0 }, a1 { 0.0 }, a2 { 0.0 };

      static EqCoefficients design(int type, double freq, double gain, double q, double sampleRate);
      double responseDb(double freq, double sampleRate) const;
      };

//---------------------------------------------------------
//   Equalizer
//---------------------------------------------------------

class Equalizer : public Effect
      {
      Q_OBJECT

   public:
      static const int BANDS         = 12;
      static const int SPECTRUM_SIZE = 4096;      // power of two

      // parameter 0 is the output level, followed by five for each band
      enum BandParameter { ON, TYPE, FREQ, GAIN, Q, BAND_PARAMETERS };
      static const int OUTPUT     = 0;
      static const int PARAMETERS = 1 + BANDS * BAND_PARAMETERS;
      static int id(int band, int parameter) { return 1 + band * BAND_PARAMETERS + parameter; }

   private:
      // audio thread
      struct Voice {
            EqCoefficients c;
            double z1[2] { 0.0, 0.0 };
            double z2[2] { 0.0, 0.0 };
            int type     { EqBand::BELL };
            double freq  { 1000.0 };              // smoothed values
            double gain  { 0.0 };
            double q     { 1.0 };
            double mix   { 0.0 };                 // 0 - bypassed, 1 - active
            bool dirty   { true };
            };
      Voice _voice[BANDS];
      double _curOutput { 1.0 };
      float _sampleRate { 0.0f };

      std::atomic<float> _value[PARAMETERS];      // written by the gui, read by the audio thread

      std::atomic<float> _ring[SPECTRUM_SIZE];    // latest output for the spectrum display
      std::atomic<unsigned> _ringPos { 0 };

      void processBlock(int frames, float* data);

   public:
      Equalizer();

      void init(float sampleRate) override;
      void process(int frames, float* in, float* out) override;
      const char* name() const override { return "Equalizer"; }
      const std::vector<ParDescr>& parDescr() const override;

      using Effect::setValue;
      void setNValue(int idx, double value) override;
      double nvalue(int idx) const override;

      SynthesizerGroup state() const override;
      void setState(const SynthesizerGroup&) override;

      EffectGui* gui() override;

      EqBand band(int) const;
      double sampleRate() const { return _sampleRate > 0.0f ? _sampleRate : 44100.0; }
      double responseDb(double freq) const;       // of all bands and the output level
      void latestOutput(std::vector<float>&) const;
      };

}
#endif
