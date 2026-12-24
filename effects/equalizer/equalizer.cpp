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

#include "equalizer.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace Ms {

static const int BLOCK  = 32;       // filters are updated once per block while a control moves
static const double PI_ = 3.14159265358979323846;

//---------------------------------------------------------
//   parameters
//    The first eight bands are on but flat, the others are spare
//---------------------------------------------------------

static const struct {
      int type;
      float freq;
      float q;
      } defaults[Equalizer::BANDS] = {
      { EqBand::LOW_SHELF,     60.0f, 0.7f },
      { EqBand::BELL,         120.0f, 1.0f },
      { EqBand::BELL,         250.0f, 1.0f },
      { EqBand::BELL,         500.0f, 1.0f },
      { EqBand::BELL,        1000.0f, 1.0f },
      { EqBand::BELL,        2500.0f, 1.0f },
      { EqBand::BELL,        5000.0f, 1.0f },
      { EqBand::HIGH_SHELF, 10000.0f, 0.7f },
      { EqBand::BELL,        1000.0f, 1.0f },
      { EqBand::BELL,        1000.0f, 1.0f },
      { EqBand::BELL,        1000.0f, 1.0f },
      { EqBand::BELL,        1000.0f, 1.0f },
      };

static std::vector<ParDescr> createParameters()
      {
      // ParDescr keeps a pointer to the name
      static std::vector<std::string> names;
      names.reserve(Equalizer::PARAMETERS);
      std::vector<ParDescr> pd;
      auto add = [&pd](const std::string& name, float min, float max, float init) {
            names.push_back(name);
            pd.push_back({ int(pd.size()), names.back().c_str(), false, min, max, init });
            };
      add("output", -18.0f, 18.0f, 0.0f);                                           // dB
      for (int i = 0; i < Equalizer::BANDS; ++i) {
            const std::string n = std::to_string(i + 1);
            add("on"   + n, 0.0f,   1.0f,              i < 8 ? 1.0f : 0.0f);
            add("type" + n, 0.0f,   EqBand::TYPES - 1, defaults[i].type);
            add("freq" + n, 20.0f,  20000.0f,          defaults[i].freq);           // Hz
            add("gain" + n, -18.0f, 18.0f,             0.0f);                       // dB
            add("q"    + n, 0.1f,   20.0f,             defaults[i].q);
            }
      return pd;
      }

const std::vector<ParDescr>& Equalizer::parDescr() const
      {
      static const std::vector<ParDescr> pd = createParameters();
      return pd;
      }

//---------------------------------------------------------
//   design
//---------------------------------------------------------

EqCoefficients EqCoefficients::design(int type, double freq, double gain, double q, double sampleRate)
      {
      EqCoefficients c;
      const double w  = 2.0 * PI_ * std::min(freq, sampleRate * 0.47) / sampleRate;
      const double cs = std::cos(w);
      const double sn = std::sin(w);

      if (type == EqBand::BELL) {
            // Matched to the analog curve, so that high bands don't get narrower
            // towards the Nyquist frequency.
            // M. Vicanek, "Matched Second Order Digital Filters", 2016
            if (std::fabs(gain) < 1e-6)
                  return c;
            const double G  = std::pow(10.0, std::fabs(gain) / 20.0);     // cut = inverted boost
            const double d  = 1.0 / (2.0 * std::sqrt(G) * q);
            const double e  = std::exp(-d * w);
            const double a1 = d <= 1.0 ? -2.0 * e * std::cos(std::sqrt(1.0 - d * d) * w)
                                       : -2.0 * e * std::cosh(std::sqrt(d * d - 1.0) * w);
            const double a2 = e * e;
            const double p1 = std::sin(w * 0.5) * std::sin(w * 0.5);
            const double p0 = 1.0 - p1;
            const double p2 = 4.0 * p0 * p1;
            const double A0 = (1.0 + a1 + a2) * (1.0 + a1 + a2);
            const double A1 = (1.0 - a1 + a2) * (1.0 - a1 + a2);
            const double A2 = -4.0 * a2;
            const double R1 = (A0 * p0 + A1 * p1 + A2 * p2) * G * G;
            const double R2 = (-A0 + A1 + 4.0 * (p0 - p1) * A2) * G * G;
            const double B0 = A0;
            const double B2 = (R1 - R2 * p1 - B0) / (4.0 * p1 * p1);
            const double B1 = std::max(0.0, R2 + B0 + 4.0 * (p1 - p0) * B2);
            const double W  = 0.5 * (std::sqrt(B0) + std::sqrt(B1));
            const double b0 = 0.5 * (W + std::sqrt(std::max(0.0, W * W + B2)));
            const double b1 = 0.5 * (std::sqrt(B0) - std::sqrt(B1));
            const double b2 = -B2 / (4.0 * b0);
            if (gain > 0.0) {
                  c.b0 = b0; c.b1 = b1; c.b2 = b2;
                  c.a1 = a1; c.a2 = a2;
                  }
            else {
                  c.b0 = 1.0 / b0; c.b1 = a1 / b0; c.b2 = a2 / b0;
                  c.a1 = b1 / b0;  c.a2 = b2 / b0;
                  }
            return c;
            }

      // R. Bristow-Johnson, "Audio EQ Cookbook"
      const double alpha = sn / (2.0 * q);
      const double A     = std::pow(10.0, gain / 40.0);
      double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;
      switch (type) {
            case EqBand::LOW_SHELF:
            case EqBand::HIGH_SHELF: {
                  const double s  = type == EqBand::LOW_SHELF ? 1.0 : -1.0;
                  const double sq = 2.0 * std::sqrt(A) * alpha;
                  b0 = A * ((A + 1.0) - s * (A - 1.0) * cs + sq);
                  b1 = s * 2.0 * A * ((A - 1.0) - s * (A + 1.0) * cs);
                  b2 = A * ((A + 1.0) - s * (A - 1.0) * cs - sq);
                  a0 = (A + 1.0) + s * (A - 1.0) * cs + sq;
                  a1 = -s * 2.0 * ((A - 1.0) + s * (A + 1.0) * cs);
                  a2 = (A + 1.0) + s * (A - 1.0) * cs - sq;
                  }
                  break;
            case EqBand::LOW_CUT:
                  b0 = b2 = (1.0 + cs) * 0.5;
                  b1 = -(1.0 + cs);
                  a0 = 1.0 + alpha;
                  a1 = -2.0 * cs;
                  a2 = 1.0 - alpha;
                  break;
            case EqBand::HIGH_CUT:
                  b0 = b2 = (1.0 - cs) * 0.5;
                  b1 = 1.0 - cs;
                  a0 = 1.0 + alpha;
                  a1 = -2.0 * cs;
                  a2 = 1.0 - alpha;
                  break;
            case EqBand::NOTCH:
                  b0 = b2 = 1.0;
                  b1 = a1 = -2.0 * cs;
                  a0 = 1.0 + alpha;
                  a2 = 1.0 - alpha;
                  break;
            default:
                  break;
            }
      c.b0 = b0 / a0;
      c.b1 = b1 / a0;
      c.b2 = b2 / a0;
      c.a1 = a1 / a0;
      c.a2 = a2 / a0;
      return c;
      }

//---------------------------------------------------------
//   responseDb
//---------------------------------------------------------

double EqCoefficients::responseDb(double freq, double sampleRate) const
      {
      const double w  = 2.0 * PI_ * freq / sampleRate;
      const double c1 = std::cos(w), s1 = std::sin(w);
      const double c2 = std::cos(2.0 * w), s2 = std::sin(2.0 * w);
      const double nr = b0 + b1 * c1 + b2 * c2, ni = b1 * s1 + b2 * s2;
      const double dr = 1.0 + a1 * c1 + a2 * c2, di = a1 * s1 + a2 * s2;
      return 10.0 * std::log10(std::max(1e-12, (nr * nr + ni * ni) / std::max(1e-30, dr * dr + di * di)));
      }

double Equalizer::responseDb(double freq) const
      {
      double sum = _value[OUTPUT];
      for (int i = 0; i < BANDS; ++i) {
            const EqBand b = band(i);
            if (!b.flat())
                  sum += EqCoefficients::design(b.type, b.freq, b.gain, b.q, sampleRate()).responseDb(freq, sampleRate());
            }
      return sum;
      }

//---------------------------------------------------------
//   Equalizer
//---------------------------------------------------------

Equalizer::Equalizer()
      {
      for (const ParDescr& d : parDescr())
            _value[d.id] = d.init;
      for (std::atomic<float>& v : _ring)
            v = 0.0f;
      }

void Equalizer::init(float sr)
      {
      if (sr <= 0.0f)
            return;
      _sampleRate = sr;
      _curOutput  = std::pow(10.0, _value[OUTPUT] / 20.0);
      for (int i = 0; i < BANDS; ++i) {
            const EqBand b = band(i);
            Voice v;
            v.type    = b.type;
            v.freq    = b.freq;
            v.gain    = b.gain;
            v.q       = b.q;
            v.mix     = b.flat() ? 0.0 : 1.0;
            _voice[i] = v;
            }
      }

EqBand Equalizer::band(int i) const
      {
      EqBand b;
      b.on   = _value[id(i, ON)] >= 0.5f;
      b.type = int(_value[id(i, TYPE)]);
      b.freq = _value[id(i, FREQ)];
      b.gain = _value[id(i, GAIN)];
      b.q    = _value[id(i, Q)];
      return b;
      }

//---------------------------------------------------------
//   process
//---------------------------------------------------------

void Equalizer::process(int frames, float* in, float* out)
      {
      if (out != in)
            std::copy(in, in + frames * 2, out);
      if (_sampleRate <= 0.0f)
            return;
      while (frames > 0) {
            const int n = std::min(frames, BLOCK);
            processBlock(n, out);
            out    += n * 2;
            frames -= n;
            }
      }

void Equalizer::processBlock(int n, float* data)
      {
      const double glide = 1.0 - std::exp(-n / (0.015 * _sampleRate));    // for moving controls
      const double fade  = n / (0.010 * _sampleRate);                     // for switching

      for (int i = 0; i < BANDS; ++i) {
            const EqBand b = band(i);
            Voice& v       = _voice[i];

            // A band is faded out before its type changes. Gain glides to zero first
            // when a bell or shelf becomes flat, so the filter is transparent by then.
            const bool settled = !EqBand::hasGain(v.type) || std::fabs(v.gain) < 0.005;
            const bool active  = b.type == v.type && (!b.flat() || (b.on && !settled));
            const double from  = v.mix;
            double to          = active ? std::min(1.0, v.mix + fade) : std::max(0.0, v.mix - fade);
            if (from == 0.0 && to == 0.0) {
                  // silent: take over the settings without gliding
                  v.type  = b.type;
                  v.freq  = b.freq;
                  v.gain  = b.gain;
                  v.q     = b.q;
                  v.dirty = true;
                  v.z1[0] = v.z1[1] = v.z2[0] = v.z2[1] = 0.0;
                  continue;
                  }
            v.mix = to;

            if (b.type == v.type) {
                  if (v.freq != b.freq) {
                        v.freq *= std::pow(b.freq / v.freq, glide);
                        if (std::fabs(v.freq - b.freq) < b.freq * 1e-5)
                              v.freq = b.freq;
                        v.dirty = true;
                        }
                  if (v.gain != b.gain) {
                        v.gain += (b.gain - v.gain) * glide;
                        if (std::fabs(v.gain - b.gain) < 1e-3)
                              v.gain = b.gain;
                        v.dirty = true;
                        }
                  if (v.q != b.q) {
                        v.q *= std::pow(b.q / v.q, glide);
                        if (std::fabs(v.q - b.q) < b.q * 1e-5)
                              v.q = b.q;
                        v.dirty = true;
                        }
                  }
            if (v.dirty) {
                  v.c     = EqCoefficients::design(v.type, v.freq, v.gain, v.q, _sampleRate);
                  v.dirty = false;
                  }

            const EqCoefficients c = v.c;
            const double step      = (to - from) / n;
            for (int ch = 0; ch < 2; ++ch) {
                  double z1  = v.z1[ch];
                  double z2  = v.z2[ch];
                  double mix = from;
                  float* p   = data + ch;
                  for (int k = 0; k < n; ++k, p += 2) {
                        const double x = *p;
                        const double y = c.b0 * x + z1;
                        z1   = c.b1 * x - c.a1 * y + z2;
                        z2   = c.b2 * x - c.a2 * y;
                        mix += step;
                        *p   = float(x + mix * (y - x));
                        }
                  // avoid denormals in silence
                  v.z1[ch] = std::fabs(z1) < 1e-15 ? 0.0 : z1;
                  v.z2[ch] = std::fabs(z2) < 1e-15 ? 0.0 : z2;
                  }
            }

      const double target = _value[OUTPUT] == 0.0f ? 1.0 : std::pow(10.0, _value[OUTPUT] / 20.0);
      if (_curOutput != 1.0 || target != 1.0) {
            double next = _curOutput + (target - _curOutput) * glide;
            if (std::fabs(next - target) < 1e-6)
                  next = target;
            const double step = (next - _curOutput) / n;
            for (int k = 0; k < n; ++k) {
                  _curOutput     += step;
                  data[k * 2]     = float(data[k * 2]     * _curOutput);
                  data[k * 2 + 1] = float(data[k * 2 + 1] * _curOutput);
                  }
            _curOutput = next;
            }

      unsigned pos = _ringPos.load(std::memory_order_relaxed);
      for (int k = 0; k < n; ++k, ++pos)
            _ring[pos % SPECTRUM_SIZE].store((data[k * 2] + data[k * 2 + 1]) * 0.5f, std::memory_order_relaxed);
      _ringPos.store(pos, std::memory_order_release);
      }

//---------------------------------------------------------
//   latestOutput
//    oldest sample first
//---------------------------------------------------------

void Equalizer::latestOutput(std::vector<float>& v) const
      {
      v.resize(SPECTRUM_SIZE);
      const unsigned pos = _ringPos.load(std::memory_order_acquire);
      for (int i = 0; i < SPECTRUM_SIZE; ++i)
            v[i] = _ring[(pos + i) % SPECTRUM_SIZE].load(std::memory_order_relaxed);
      }

//---------------------------------------------------------
//   setNValue
//---------------------------------------------------------

void Equalizer::setNValue(int idx, double value)
      {
      if (idx < 0 || idx >= PARAMETERS || !std::isfinite(value))
            return;
      const ParDescr& d = parDescr()[idx];
      double v          = std::max(double(d.min), std::min(double(d.max), value));
      const int p       = (idx - 1) % BAND_PARAMETERS;
      if (idx != OUTPUT && (p == ON || p == TYPE))
            v = std::floor(v + 0.5);
      _value[idx] = float(v);
      }

double Equalizer::nvalue(int idx) const
      {
      return (idx < 0 || idx >= PARAMETERS) ? 0.0 : double(_value[idx]);
      }

//---------------------------------------------------------
//   state
//---------------------------------------------------------

SynthesizerGroup Equalizer::state() const
      {
      SynthesizerGroup g;
      g.setName(name());
      for (int i = 0; i < PARAMETERS; ++i)
            g.push_back(IdValue(i, QString::number(nvalue(i))));
      return g;
      }

void Equalizer::setState(const SynthesizerGroup& g)
      {
      for (const IdValue& v : g)
            setNValue(v.id, v.data.toDouble());
      }

}
