//=============================================================================
//  MuseScore
//  Music Composition & Notation
//
//  Convolution reverb
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 2
//  as published by the Free Software Foundation and appearing in
//  the file LICENSE.GPL
//=============================================================================

#ifndef __CONVOLUTION_H__
#define __CONVOLUTION_H__

#include <memory>
#include <mutex>
#include <vector>

#include "effects/effect.h"

namespace Ms {

//---------------------------------------------------------
//   ImpulseResponse
//    1, 2 or 4 (LL LR RL RR) channels, not interleaved
//---------------------------------------------------------

struct ImpulseResponse {
      std::vector<std::vector<float>> channel;
      double sampleRate { 0.0 };

      bool valid() const { return !channel.empty() && !channel[0].empty(); }
      };

//---------------------------------------------------------
//   CutFilter
//    second order Butterworth high or low pass, stereo
//---------------------------------------------------------

class CutFilter {
      double b0 { 1.0 }, b1 { 0.0 }, b2 { 0.0 }, a1 { 0.0 }, a2 { 0.0 };
      double z1[2] { 0.0, 0.0 };
      double z2[2] { 0.0, 0.0 };

   public:
      void set(bool highPass, double freq, double sampleRate);
      void process(int ch, float* p, int n);
      };

//---------------------------------------------------------
//   ConvolutionReverb
//---------------------------------------------------------

class ConvolutionReverb : public Effect
      {
      Q_OBJECT

   public:
      enum Parameter { SOURCE, WET, DRY, PREDELAY, LENGTH, LOWCUT, HIGHCUT, PARAMETERS };

   private:
      class Engine;

      float _value[PARAMETERS];
      QString _source;              // name of a built-in space or path of an audio file
      bool _missing { false };      // _source can't be read, playing the default instead
      ImpulseResponse _ir;
      float _sampleRate { 0.0f };

      // The gui thread prepares a new engine and leaves it in _next; the audio
      // thread picks it up, crossfades to it and leaves the old one in _old to
      // be deleted by the gui thread. The audio thread never waits or allocates
      // (_old has reserved space).
      std::mutex _mutex;
      std::unique_ptr<Engine> _next;
      std::vector<std::unique_ptr<Engine>> _old;
      std::unique_ptr<Engine> _engine;    // audio thread
      std::unique_ptr<Engine> _fading;    // audio thread
      int _fadePos { 0 };                 // audio thread

      // audio thread
      std::vector<float> _delay[2];
      int _delayPos { 0 };
      CutFilter _low;
      CutFilter _high;
      float _curLow  { -1.0f };
      float _curHigh { -1.0f };
      float _curWet  { 0.0f };
      float _curDry  { 1.0f };

      void processBlock(int frames, const float* in, float* out);
      void loadSource();
      void rebuild();

   public:
      ConvolutionReverb();
      ~ConvolutionReverb();

      void init(float sampleRate) override;
      void process(int frames, float* in, float* out) override;
      const char* name() const override { return "Convolution"; }
      const std::vector<ParDescr>& parDescr() const override;

      using Effect::setValue;
      void setNValue(int idx, double value) override;
      double nvalue(int idx) const override;

      SynthesizerGroup state() const override;
      void setState(const SynthesizerGroup&) override;

      EffectGui* gui() override;

      static const std::vector<const char*>& builtIn();
      const QString& source() const { return _source;  }
      bool sourceMissing() const    { return _missing; }
      bool setSource(const QString&);
      };

}
#endif
