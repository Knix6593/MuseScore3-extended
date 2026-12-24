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

#include "convolution.h"

#include <algorithm>
#include <cmath>

#include "audiofile/audiofile.h"
#include "fftconvolver/FFTConvolver.h"

static void initConvolutionResources()
      {
      Q_INIT_RESOURCE(convolution);
      }

namespace Ms {

static const int PARTITION     = 1024;    // convolution block size
static const int BLOCK         = 512;     // process() works in blocks of this size
static const int FADE          = 4096;    // crossfade when the space changes
static const double MAX_LENGTH = 15.0;    // seconds
static const double MAX_DELAY  = 0.2;     // seconds
static const double PI_        = 3.14159265358979323846;

static const std::vector<ParDescr> pd = {
      { ConvolutionReverb::SOURCE,   "source",   false, 0.0,    1.0,     0.0     },
      { ConvolutionReverb::WET,      "wet",      false, -40.0,  6.0,     -12.0   },    // dB
      { ConvolutionReverb::DRY,      "dry",      false, -40.0,  0.0,     0.0     },    // dB
      { ConvolutionReverb::PREDELAY, "predelay", false, 0.0,    200.0,   0.0     },    // ms
      { ConvolutionReverb::LENGTH,   "length",   false, 10.0,   100.0,   100.0   },    // %
      { ConvolutionReverb::LOWCUT,   "lowcut",   false, 20.0,   1000.0,  80.0    },    // Hz
      { ConvolutionReverb::HIGHCUT,  "highcut",  false, 1000.0, 20000.0, 12000.0 },    // Hz
      };

//---------------------------------------------------------
//   builtIn
//    the first one is the default
//---------------------------------------------------------

const std::vector<const char*>& ConvolutionReverb::builtIn()
      {
      static const std::vector<const char*> l = { "hall", "studio", "large" };
      return l;
      }

static bool isBuiltIn(const QString& s)
      {
      for (const char* n : ConvolutionReverb::builtIn()) {
            if (s == n)
                  return true;
            }
      return false;
      }

//---------------------------------------------------------
//   dB2gain
//    the lowest setting is silence
//---------------------------------------------------------

static float dB2gain(float dB)
      {
      return dB <= -40.0f ? 0.0f : std::pow(10.0f, dB / 20.0f);
      }

//---------------------------------------------------------
//   readImpulseResponse
//---------------------------------------------------------

static ImpulseResponse readImpulseResponse(const QString& path)
      {
      ImpulseResponse ir;
      QFile f(path);
      if (!f.open(QIODevice::ReadOnly))
            return ir;
      AudioFile a;
      if (!a.open(f.readAll()))
            return ir;
      const int channels = a.channels();
      if (channels < 1 || a.samplerate() < 8000)
            return ir;
      const sf_count_t frames = std::min<sf_count_t>(a.frames(), sf_count_t(MAX_LENGTH * a.samplerate()));
      if (frames < 1)
            return ir;
      std::vector<float> buffer(size_t(frames) * channels);
      const sf_count_t n = a.readData(buffer.data(), frames);
      if (n < 1)
            return ir;

      const int used = channels >= 4 ? 4 : (channels >= 2 ? 2 : 1);
      ir.sampleRate  = a.samplerate();
      ir.channel.assign(used, std::vector<float>(size_t(n)));
      float peak = 0.0f;
      for (int c = 0; c < used; ++c) {
            for (sf_count_t i = 0; i < n; ++i) {
                  const float v = buffer[size_t(i) * channels + c];
                  ir.channel[c][size_t(i)] = std::isfinite(v) ? v : 0.0f;
                  peak = std::max(peak, std::fabs(ir.channel[c][size_t(i)]));
                  }
            }
      if (peak <= 0.0f)             // silent file
            ir.channel.clear();
      return ir;
      }

//---------------------------------------------------------
//   resample
//    windowed sinc interpolation
//---------------------------------------------------------

static std::vector<float> resample(const std::vector<float>& in, double from, double to)
      {
      if (std::fabs(from - to) < 0.5)
            return in;
      const double step   = from / to;
      const double cutoff = std::min(1.0, to / from) * 0.95;
      const int half      = int(std::ceil(16.0 / cutoff));
      const int size      = int(in.size());
      std::vector<float> out(size_t(std::ceil(size / step)));
      for (size_t i = 0; i < out.size(); ++i) {
            const double pos = i * step;
            const int center = int(pos);
            const int a      = std::max(0, center - half + 1);
            const int b      = std::min(size - 1, center + half);
            double sum       = 0.0;
            for (int k = a; k <= b; ++k) {
                  const double x = pos - k;
                  const double w = 0.5 + 0.5 * std::cos(PI_ * x / half);
                  const double s = std::fabs(x) < 1e-9 ? cutoff : std::sin(PI_ * cutoff * x) / (PI_ * x);
                  sum += in[size_t(k)] * s * w;
                  }
            out[i] = float(sum);
            }
      return out;
      }

//---------------------------------------------------------
//   CutFilter
//---------------------------------------------------------

void CutFilter::set(bool highPass, double freq, double sampleRate)
      {
      const double w     = 2.0 * PI_ * std::min(freq, sampleRate * 0.45) / sampleRate;
      const double c     = std::cos(w);
      const double alpha = std::sin(w) * std::sqrt(0.5);
      const double a0    = 1.0 + alpha;
      const double k     = highPass ? 1.0 + c : 1.0 - c;
      b0 = k * 0.5 / a0;
      b1 = (highPass ? -k : k) / a0;
      b2 = b0;
      a1 = -2.0 * c / a0;
      a2 = (1.0 - alpha) / a0;
      }

void CutFilter::process(int ch, float* p, int n)
      {
      double s1 = z1[ch];
      double s2 = z2[ch];
      for (int i = 0; i < n; ++i) {
            const double x = p[i];
            const double y = b0 * x + s1;
            s1   = b1 * x - a1 * y + s2;
            s2   = b2 * x - a2 * y;
            p[i] = float(y);
            }
      // avoid denormals after the reverb has died away
      z1[ch] = std::fabs(s1) < 1e-15 ? 0.0 : s1;
      z2[ch] = std::fabs(s2) < 1e-15 ? 0.0 : s2;
      }

//---------------------------------------------------------
//   Engine
//    the convolvers for one impulse response
//---------------------------------------------------------

class ConvolutionReverb::Engine {
      fftconvolver::FFTConvolver conv[4];
      size_t channels;
      float tmp[BLOCK];

   public:
      Engine(const ImpulseResponse& ir, double sampleRate, double length)
         : channels(ir.channel.size())
            {
            std::vector<std::vector<float>> data;
            for (const std::vector<float>& c : ir.channel)
                  data.push_back(resample(c, ir.sampleRate, sampleRate));

            // shorten with a smooth fade out
            size_t size = data[0].size();
            if (length < 1.0) {
                  size = std::max<size_t>(1, size_t(size * length));
                  const size_t fade = std::max<size_t>(1, size / 2);
                  for (std::vector<float>& c : data) {
                        c.resize(size);
                        for (size_t i = 0; i < fade; ++i)
                              c[size - 1 - i] *= float(0.5 - 0.5 * std::cos(PI_ * i / fade));
                        }
                  }

            // Same loudness for every space: unit energy per output
            double energy = 0.0;
            for (const std::vector<float>& c : data) {
                  for (float v : c)
                        energy += double(v) * v;
                  }
            energy *= channels == 1 ? 1.0 : 0.5;
            const float gain = energy > 0.0 ? float(1.0 / std::sqrt(energy)) : 0.0f;
            for (size_t i = 0; i < channels; ++i) {
                  for (float& v : data[i])
                        v *= gain;
                  conv[i].init(PARTITION, data[i].data(), data[i].size());
                  }
            if (channels == 1) {
                  conv[1].init(PARTITION, data[0].data(), data[0].size());
                  channels = 2;
                  }
            }

      void process(const float* l, const float* r, float* outL, float* outR, int n)
            {
            if (channels == 2) {
                  conv[0].process(l, outL, n);
                  conv[1].process(r, outR, n);
                  return;
                  }
            conv[0].process(l, outL, n);        // left  -> left
            conv[1].process(l, outR, n);        // left  -> right
            conv[2].process(r, tmp, n);         // right -> left
            for (int i = 0; i < n; ++i)
                  outL[i] += tmp[i];
            conv[3].process(r, tmp, n);         // right -> right
            for (int i = 0; i < n; ++i)
                  outR[i] += tmp[i];
            }
      };

//---------------------------------------------------------
//   ConvolutionReverb
//---------------------------------------------------------

ConvolutionReverb::ConvolutionReverb()
   : _source(builtIn()[0])
      {
      for (int i = 0; i < PARAMETERS; ++i)
            _value[i] = pd[i].init;
      _old.reserve(8);
      }

ConvolutionReverb::~ConvolutionReverb()
      {
      }

//---------------------------------------------------------
//   init
//---------------------------------------------------------

void ConvolutionReverb::init(float sr)
      {
      if (sr <= 0.0f || (sr == _sampleRate && _ir.valid()))
            return;
      // the audio driver is not running while the sample rate changes
      _sampleRate = sr;
      const size_t n = size_t(MAX_DELAY * sr) + 2;
      _delay[0].assign(n, 0.0f);
      _delay[1].assign(n, 0.0f);
      _delayPos = 0;
      _curLow   = -1.0f;
      _curHigh  = -1.0f;
      _curWet   = dB2gain(_value[WET]);
      _curDry   = dB2gain(_value[DRY]);
      if (!_ir.valid())
            loadSource();
      _engine.reset();
      _fading.reset();
      rebuild();
      }

//---------------------------------------------------------
//   loadSource
//---------------------------------------------------------

void ConvolutionReverb::loadSource()
      {
      initConvolutionResources();
      _ir = readImpulseResponse(isBuiltIn(_source) ? QString(":/convolution/%1.wav").arg(_source) : _source);
      _missing = !_ir.valid();
      if (_missing) {
            qDebug("ConvolutionReverb: cannot read <%s>", qPrintable(_source));
            _ir = readImpulseResponse(QString(":/convolution/%1.wav").arg(builtIn()[0]));
            }
      }

//---------------------------------------------------------
//   rebuild
//    prepare a new engine for the audio thread
//---------------------------------------------------------

void ConvolutionReverb::rebuild()
      {
      if (_sampleRate <= 0.0f || !_ir.valid())
            return;
      std::unique_ptr<Engine> e(new Engine(_ir, _sampleRate, _value[LENGTH] / 100.0));
      std::vector<std::unique_ptr<Engine>> old;      // deleted after unlocking
      old.reserve(8);
      {
      std::lock_guard<std::mutex> lock(_mutex);
      std::swap(_next, e);
      std::swap(_old, old);
      }
      }

//---------------------------------------------------------
//   setSource
//    return false if the file can't be used
//---------------------------------------------------------

bool ConvolutionReverb::setSource(const QString& s)
      {
      if (s.isEmpty())
            return false;
      if (s != _source || !_ir.valid()) {
            _source = s;
            loadSource();
            rebuild();
            }
      return !_missing;
      }

//---------------------------------------------------------
//   process
//---------------------------------------------------------

void ConvolutionReverb::process(int frames, float* in, float* out)
      {
      if (_mutex.try_lock()) {
            if (_next && !_fading) {
                  _fading  = std::move(_engine);
                  _engine  = std::move(_next);
                  _fadePos = 0;
                  }
            _mutex.unlock();
            }
      if (!_engine) {
            std::copy(in, in + frames * 2, out);
            return;
            }
      while (frames > 0) {
            const int n = std::min(frames, BLOCK);
            processBlock(n, in, out);
            in     += n * 2;
            out    += n * 2;
            frames -= n;
            }
      if (_fading && _fadePos >= FADE && _mutex.try_lock()) {
            if (_old.size() < _old.capacity())
                  _old.push_back(std::move(_fading));
            _mutex.unlock();
            }
      }

//---------------------------------------------------------
//   processBlock
//---------------------------------------------------------

void ConvolutionReverb::processBlock(int n, const float* in, float* out)
      {
      float dl[BLOCK], dr[BLOCK], wl[BLOCK], wr[BLOCK];

      // predelay
      const int size  = int(_delay[0].size());
      const int delay = std::min(size - 1, int(_value[PREDELAY] * 0.001f * _sampleRate));
      for (int i = 0; i < n; ++i) {
            _delay[0][_delayPos] = in[i * 2];
            _delay[1][_delayPos] = in[i * 2 + 1];
            int k = _delayPos - delay;
            if (k < 0)
                  k += size;
            dl[i] = _delay[0][k];
            dr[i] = _delay[1][k];
            if (++_delayPos == size)
                  _delayPos = 0;
            }

      _engine->process(dl, dr, wl, wr, n);
      if (_fading) {
            float ol[BLOCK], or_[BLOCK];
            _fading->process(dl, dr, ol, or_, n);
            for (int i = 0; i < n; ++i) {
                  const float f = std::min(1.0f, float(_fadePos + i) / FADE);
                  wl[i] = wl[i] * f + ol[i]  * (1.0f - f);
                  wr[i] = wr[i] * f + or_[i] * (1.0f - f);
                  }
            _fadePos = std::min(FADE, _fadePos + n);
            }

      // tone of the reverb
      if (_curLow != _value[LOWCUT]) {
            _curLow = _value[LOWCUT];
            _low.set(true, _curLow, _sampleRate);
            }
      if (_curHigh != _value[HIGHCUT]) {
            _curHigh = _value[HIGHCUT];
            _high.set(false, _curHigh, _sampleRate);
            }
      _low.process(0, wl, n);
      _low.process(1, wr, n);
      _high.process(0, wl, n);
      _high.process(1, wr, n);

      // mix, with level changes spread over the block
      const float wet  = dB2gain(_value[WET]);
      const float dry  = dB2gain(_value[DRY]);
      const float wetD = (wet - _curWet) / n;
      const float dryD = (dry - _curDry) / n;
      for (int i = 0; i < n; ++i) {
            _curWet += wetD;
            _curDry += dryD;
            out[i * 2]     = in[i * 2]     * _curDry + wl[i] * _curWet;
            out[i * 2 + 1] = in[i * 2 + 1] * _curDry + wr[i] * _curWet;
            }
      _curWet = wet;
      _curDry = dry;
      }

//---------------------------------------------------------
//   parameters
//---------------------------------------------------------

const std::vector<ParDescr>& ConvolutionReverb::parDescr() const
      {
      return pd;
      }

void ConvolutionReverb::setNValue(int idx, double value)
      {
      if (idx <= SOURCE || idx >= PARAMETERS)
            return;
      const float v = float(std::max(double(pd[idx].min), std::min(double(pd[idx].max), value)));
      if (_value[idx] == v)
            return;
      _value[idx] = v;
      if (idx == LENGTH)
            rebuild();
      }

double ConvolutionReverb::nvalue(int idx) const
      {
      return (idx <= SOURCE || idx >= PARAMETERS) ? 0.0 : _value[idx];
      }

//---------------------------------------------------------
//   state
//---------------------------------------------------------

SynthesizerGroup ConvolutionReverb::state() const
      {
      SynthesizerGroup g;
      g.setName(name());
      g.push_back(IdValue(SOURCE, _source));
      for (int i = SOURCE + 1; i < PARAMETERS; ++i)
            g.push_back(IdValue(i, QString::number(_value[i])));
      return g;
      }

void ConvolutionReverb::setState(const SynthesizerGroup& g)
      {
      for (const IdValue& v : g) {
            if (v.id == SOURCE)
                  setSource(v.data);
            else
                  setNValue(v.id, v.data.toDouble());
            }
      }

}
