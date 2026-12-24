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

#include <algorithm>
#include <cmath>
#include <vector>

#include "equalizer.h"
#include "effects/effectgui.h"
#include "effects/convolution/fftconvolver/AudioFFT.h"

namespace Ms {

static const double MIN_FREQ = 20.0;
static const double MAX_FREQ = 20000.0;
static const double MAX_GAIN = 18.0;
static const int HANDLE      = 7;          // radius

//---------------------------------------------------------
//   EqCurve
//    Response curve with one handle for each band, in front
//    of the spectrum of the output
//---------------------------------------------------------

class EqCurve : public QWidget {
      Q_OBJECT

      Equalizer* _eq;
      int _selected  { 0 };
      int _hover     { -1 };
      bool _dragging { false };
      QPointF _grab;                      // from the pointer to the center of the handle

      QTimer _timer;
      audiofft::AudioFFT _fft;
      std::vector<float> _samples, _window, _re, _im;
      std::vector<double> _level;         // dB for each fft bin, falls slowly

      QRectF area() const              { return QRectF(rect()).adjusted(28, 6, -8, -18); }
      double x(double freq) const;
      double y(double gain) const;
      double freqAt(double x) const;
      double gainAt(double y) const;
      QPointF handle(int band) const;
      int bandAt(const QPointF&) const;
      QString typeName(int type) const;

      void set(int band, int parameter, double v) { emit edited(Equalizer::id(band, parameter), v); }
      void addBand(const QPointF&);
      void removeBand(int);
      void changeQ(int band, double factor);

   private slots:
      void updateSpectrum();

   protected:
      void paintEvent(QPaintEvent*) override;
      void mousePressEvent(QMouseEvent*) override;
      void mouseMoveEvent(QMouseEvent*) override;
      void mouseReleaseEvent(QMouseEvent*) override;
      void mouseDoubleClickEvent(QMouseEvent*) override;
      void wheelEvent(QWheelEvent*) override;
      void contextMenuEvent(QContextMenuEvent*) override;
      void keyPressEvent(QKeyEvent*) override;
      void leaveEvent(QEvent*) override;
      void showEvent(QShowEvent*) override { _timer.start(); }
      void hideEvent(QHideEvent*) override { _timer.stop();  }

   signals:
      void edited(int id, double value);
      void selected(int band);

   public:
      EqCurve(Equalizer*, QWidget* parent = 0);
      int selectedBand() const { return _selected; }
      void select(int band);
      QSize sizeHint() const override        { return QSize(600, 210); }
      QSize minimumSizeHint() const override { return QSize(420, 190); }
      };

//---------------------------------------------------------
//   EqCurve
//---------------------------------------------------------

EqCurve::EqCurve(Equalizer* eq, QWidget* parent)
   : QWidget(parent), _eq(eq)
      {
      setMouseTracking(true);
      setFocusPolicy(Qt::StrongFocus);
      setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
      setAccessibleName(tr("Equalizer curve"));
      setToolTip(tr("Drag a point to change frequency and gain. Mouse wheel: Q. Double-click: add a band, or reset a point. Right-click: type."));

      const int n = Equalizer::SPECTRUM_SIZE;
      _fft.init(n);
      _window.resize(n);
      for (int i = 0; i < n; ++i)
            _window[i] = float(0.5 - 0.5 * std::cos(2.0 * M_PI * i / n));
      _re.resize(audiofft::AudioFFT::ComplexSize(n));
      _im.resize(_re.size());
      _level.assign(_re.size(), -120.0);
      _timer.setInterval(40);
      connect(&_timer, SIGNAL(timeout()), SLOT(updateSpectrum()));
      }

//---------------------------------------------------------
//   coordinates
//---------------------------------------------------------

double EqCurve::x(double freq) const
      {
      const QRectF r = area();
      return r.left() + r.width() * std::log(freq / MIN_FREQ) / std::log(MAX_FREQ / MIN_FREQ);
      }

double EqCurve::y(double gain) const
      {
      const QRectF r = area();
      return r.center().y() - gain / MAX_GAIN * r.height() * 0.5;
      }

double EqCurve::freqAt(double px) const
      {
      const QRectF r = area();
      const double v = std::max(0.0, std::min(1.0, (px - r.left()) / r.width()));
      return MIN_FREQ * std::pow(MAX_FREQ / MIN_FREQ, v);
      }

double EqCurve::gainAt(double py) const
      {
      const QRectF r = area();
      const double v = (r.center().y() - py) / (r.height() * 0.5) * MAX_GAIN;
      return std::max(-MAX_GAIN, std::min(MAX_GAIN, v));
      }

QPointF EqCurve::handle(int band) const
      {
      const EqBand b = _eq->band(band);
      return QPointF(x(b.freq), y(EqBand::hasGain(b.type) ? b.gain : 0.0));
      }

int EqCurve::bandAt(const QPointF& p) const
      {
      int found   = -1;
      double best = HANDLE + 5;
      for (int i = 0; i < Equalizer::BANDS; ++i) {
            if (!_eq->band(i).on)
                  continue;
            const double d = QLineF(p, handle(i)).length() - (i == _selected ? 0.5 : 0.0);
            if (d < best) {
                  best  = d;
                  found = i;
                  }
            }
      return found;
      }

void EqCurve::select(int band)
      {
      if (band != _selected) {
            _selected = band;
            emit selected(band);
            }
      update();
      }

//---------------------------------------------------------
//   updateSpectrum
//---------------------------------------------------------

void EqCurve::updateSpectrum()
      {
      _eq->latestOutput(_samples);
      for (size_t i = 0; i < _samples.size(); ++i)
            _samples[i] *= _window[i];
      _fft.fft(_samples.data(), _re.data(), _im.data());
      const double scale = 4.0 / _samples.size();           // full scale sine = 0 dB
      bool changed       = false;
      for (size_t i = 0; i < _level.size(); ++i) {
            const double p  = (double(_re[i]) * _re[i] + double(_im[i]) * _im[i]) * scale * scale;
            const double db = 10.0 * std::log10(std::max(1e-12, p));
            const double v  = std::max(std::isfinite(db) ? db : -120.0, _level[i] - 1.6);
            changed        |= v > -110.0 || _level[i] > -110.0;
            _level[i]       = std::max(-120.0, v);
            }
      if (changed)
            update();
      }

//---------------------------------------------------------
//   paintEvent
//---------------------------------------------------------

void EqCurve::paintEvent(QPaintEvent*)
      {
      QPainter p(this);
      p.setRenderHint(QPainter::Antialiasing);
      const QRectF r      = area();
      const QColor text   = palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::Text);
      QColor accent       = palette().color(QPalette::Highlight);
      if (palette().color(QPalette::Base).lightness() > 128 && accent.lightness() > 130)
            accent = accent.darker(100 * accent.lightness() / 115);     // readable on white
      auto faded = [](QColor c, int alpha) { c.setAlpha(alpha); return c; };

      p.setPen(Qt::NoPen);
      p.setBrush(palette().color(QPalette::Base));
      p.drawRoundedRect(r, 3, 3);

      // grid
      QFont f = font();
      f.setPointSizeF(std::max(6.0, f.pointSizeF() * 0.8));
      p.setFont(f);
      static const struct { int freq; const char* label; } lines[] = {
            { 50, "50" }, { 100, "100" }, { 200, "200" }, { 500, "500" }, { 1000, "1k" },
            { 2000, "2k" }, { 5000, "5k" }, { 10000, "10k" }
            };
      for (const auto& l : lines) {
            p.setPen(QPen(faded(text, 28), 1));
            p.drawLine(QPointF(x(l.freq), r.top()), QPointF(x(l.freq), r.bottom()));
            p.setPen(faded(text, 170));
            p.drawText(QRectF(x(l.freq) - 20, r.bottom() + 1, 40, 16), Qt::AlignCenter, l.label);
            }
      for (int g = -12; g <= 12; g += 6) {
            p.setPen(QPen(faded(text, g ? 28 : 80), 1));
            p.drawLine(QPointF(r.left(), y(g)), QPointF(r.right(), y(g)));
            p.setPen(faded(text, 170));
            p.drawText(QRectF(0, y(g) - 8, r.left() - 5, 16), Qt::AlignRight | Qt::AlignVCenter,
               g > 0 ? QString("+%1").arg(g) : QString::number(g));
            }

      p.save();
      p.setClipRect(r);
      const int left      = int(r.left());
      const int right     = int(r.right());
      const double nyq    = _eq->sampleRate() * 0.499;

      // spectrum, tilted by 3 dB per octave so that music looks level
      {
      const double binWidth = _eq->sampleRate() / Equalizer::SPECTRUM_SIZE;
      QPolygonF poly;
      poly << r.bottomLeft();
      for (int px = left; px <= right; px += 2) {
            const double from = freqAt(px) / binWidth;
            const double to   = freqAt(px + 2) / binWidth;
            double db         = -120.0;
            if (to - from < 1.0) {                         // interpolate low frequencies
                  const size_t i = std::min(size_t(from), _level.size() - 2);
                  db = _level[i] + (_level[i + 1] - _level[i]) * std::min(1.0, from - i);
                  }
            else {
                  for (size_t i = size_t(from); i <= size_t(to) && i < _level.size(); ++i)
                        db = std::max(db, _level[i]);
                  }
            db += 3.0 * std::log2(freqAt(px) / 1000.0);
            poly << QPointF(px, r.bottom() - r.height() * std::max(0.0, std::min(1.0, (db + 90.0) / 80.0)));
            }
      poly << r.bottomRight();
      p.setPen(Qt::NoPen);
      p.setBrush(faded(text, 38));
      p.drawPolygon(poly);
      }

      // the selected band
      const EqBand sel = _eq->band(_selected);
      if (!sel.flat()) {
            const EqCoefficients c = EqCoefficients::design(sel.type, sel.freq, sel.gain, sel.q, _eq->sampleRate());
            QPolygonF poly;
            poly << QPointF(left, y(0));
            for (int px = left; px <= right; px += 2)
                  poly << QPointF(px, y(std::max(-60.0, c.responseDb(std::min(nyq, freqAt(px)), _eq->sampleRate()))));
            poly << QPointF(right, y(0));
            p.setPen(Qt::NoPen);
            p.setBrush(faded(accent, 55));
            p.drawPolygon(poly);
            }

      // the sum
      {
      std::vector<EqCoefficients> c;
      for (int i = 0; i < Equalizer::BANDS; ++i) {
            const EqBand b = _eq->band(i);
            if (!b.flat())
                  c.push_back(EqCoefficients::design(b.type, b.freq, b.gain, b.q, _eq->sampleRate()));
            }
      QPainterPath path;
      for (int px = left; px <= right; ++px) {
            const double freq = std::min(nyq, freqAt(px));
            double sum        = _eq->nvalue(Equalizer::OUTPUT);
            for (const EqCoefficients& k : c)
                  sum += k.responseDb(freq, _eq->sampleRate());
            const QPointF pt(px, y(std::max(-60.0, sum)));
            if (px == left)
                  path.moveTo(pt);
            else
                  path.lineTo(pt);
            }
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(accent, 2));
      p.drawPath(path);
      }
      p.restore();

      // handles, the selected one on top
      for (int k = 0; k <= Equalizer::BANDS; ++k) {
            const int i = k == Equalizer::BANDS ? _selected : k;
            if ((k < Equalizer::BANDS && i == _selected) || !_eq->band(i).on)
                  continue;
            const bool s = i == _selected;
            p.setPen(QPen(s || i == _hover ? accent : faded(text, 170), s ? 2 : 1.3));
            p.setBrush(s ? accent : palette().color(QPalette::Base));
            p.drawEllipse(handle(i), HANDLE + 1, HANDLE + 1);
            p.setPen(s ? (accent.lightness() > 150 ? QColor(Qt::black) : QColor(Qt::white)) : text);
            p.drawText(QRectF(handle(i) - QPointF(10, 10), QSizeF(20, 20)), Qt::AlignCenter, QString::number(i + 1));
            }
      if (hasFocus()) {
            p.setPen(QPen(faded(accent, 130), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r, 3, 3);
            }
      }

//---------------------------------------------------------
//   editing
//---------------------------------------------------------

void EqCurve::addBand(const QPointF& pos)
      {
      for (int i = 0; i < Equalizer::BANDS; ++i) {
            if (_eq->band(i).on)
                  continue;
            set(i, Equalizer::TYPE, EqBand::BELL);
            set(i, Equalizer::FREQ, freqAt(pos.x()));
            set(i, Equalizer::GAIN, gainAt(pos.y()));
            set(i, Equalizer::Q,    1.0);
            set(i, Equalizer::ON,   1.0);
            select(i);
            return;
            }
      QToolTip::showText(mapToGlobal(pos.toPoint()), tr("All %1 bands are in use").arg(int(Equalizer::BANDS)), this);
      }

void EqCurve::removeBand(int i)
      {
      set(i, Equalizer::ON, 0.0);
      update();
      }

void EqCurve::changeQ(int i, double factor)
      {
      set(i, Equalizer::Q, _eq->band(i).q * factor);
      }

QString EqCurve::typeName(int type) const
      {
      switch (type) {
            case EqBand::BELL:       return tr("Bell");
            case EqBand::LOW_SHELF:  return tr("Low shelf");
            case EqBand::HIGH_SHELF: return tr("High shelf");
            case EqBand::LOW_CUT:    return tr("Low cut");
            case EqBand::HIGH_CUT:   return tr("High cut");
            case EqBand::NOTCH:      return tr("Notch");
            default:                 return QString();
            }
      }

void EqCurve::mousePressEvent(QMouseEvent* e)
      {
      if (e->button() != Qt::LeftButton)
            return;
      const int i = bandAt(e->localPos());
      if (i < 0)
            return;
      select(i);
      _grab     = handle(i) - e->localPos();
      _dragging = true;
      }

void EqCurve::mouseMoveEvent(QMouseEvent* e)
      {
      if (!_dragging) {
            const int i = bandAt(e->localPos());
            if (i != _hover) {
                  _hover = i;
                  setCursor(i >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
                  update();
                  }
            return;
            }
      const QPointF p = e->localPos() + _grab;
      set(_selected, Equalizer::FREQ, freqAt(p.x()));
      if (EqBand::hasGain(_eq->band(_selected).type)) {
            double g = gainAt(p.y());
            if (std::fabs(g) < 0.35)                        // easy to find zero
                  g = 0.0;
            set(_selected, Equalizer::GAIN, g);
            }
      }

void EqCurve::mouseReleaseEvent(QMouseEvent*)
      {
      _dragging = false;
      }

void EqCurve::mouseDoubleClickEvent(QMouseEvent* e)
      {
      if (e->button() != Qt::LeftButton)
            return;
      const int i = bandAt(e->localPos());
      if (i >= 0) {
            select(i);
            set(i, Equalizer::GAIN, 0.0);
            }
      else if (area().contains(e->localPos()))
            addBand(e->localPos());
      _dragging = false;
      }

void EqCurve::wheelEvent(QWheelEvent* e)
      {
      const QPointF pos = mapFromGlobal(QCursor::pos());
      const int i       = _dragging ? _selected : bandAt(pos);
      const int delta   = e->angleDelta().y();
      if (i < 0 || delta == 0) {
            e->ignore();
            return;
            }
      select(i);
      changeQ(i, std::pow(1.15, delta / 120.0));
      e->accept();
      }

void EqCurve::contextMenuEvent(QContextMenuEvent* e)
      {
      const int i = e->reason() == QContextMenuEvent::Mouse ? bandAt(e->pos()) : (_eq->band(_selected).on ? _selected : -1);
      _dragging   = false;
      QMenu menu;
      if (i < 0) {
            QAction* add = menu.addAction(tr("Add Band"));
            if (menu.exec(e->globalPos()) == add)
                  addBand(e->pos());
            return;
            }
      select(i);
      for (int t = 0; t < EqBand::TYPES; ++t) {
            QAction* a = menu.addAction(typeName(t));
            a->setCheckable(true);
            a->setChecked(_eq->band(i).type == t);
            a->setData(t);
            }
      menu.addSeparator();
      QAction* remove = menu.addAction(tr("Remove Band"));
      QAction* a      = menu.exec(e->globalPos());
      if (a == remove)
            removeBand(i);
      else if (a)
            set(i, Equalizer::TYPE, a->data().toInt());
      }

void EqCurve::keyPressEvent(QKeyEvent* e)
      {
      const EqBand b = _eq->band(_selected);
      if (b.on) {
            switch (e->key()) {
                  case Qt::Key_Left:      set(_selected, Equalizer::FREQ, b.freq / 1.03);  return;
                  case Qt::Key_Right:     set(_selected, Equalizer::FREQ, b.freq * 1.03);  return;
                  case Qt::Key_Up:        set(_selected, Equalizer::GAIN, b.gain + 0.5);   return;
                  case Qt::Key_Down:      set(_selected, Equalizer::GAIN, b.gain - 0.5);   return;
                  case Qt::Key_PageUp:    changeQ(_selected, 1.15);                        return;
                  case Qt::Key_PageDown:  changeQ(_selected, 1.0 / 1.15);                  return;
                  case Qt::Key_Delete:
                  case Qt::Key_Backspace: removeBand(_selected);                           return;
                  default: break;
                  }
            }
      QWidget::keyPressEvent(e);
      }

void EqCurve::leaveEvent(QEvent*)
      {
      _hover = -1;
      update();
      }

//---------------------------------------------------------
//   EqualizerGui
//---------------------------------------------------------

class EqualizerGui : public EffectGui {
      Q_OBJECT

      Equalizer* _eq;
      EqCurve* _curve;
      QComboBox* _band;
      QCheckBox* _on;
      QComboBox* _type;
      QDoubleSpinBox* _freq;
      QDoubleSpinBox* _gain;
      QDoubleSpinBox* _q;
      QDoubleSpinBox* _output;

      QDoubleSpinBox* spin(int id, const QString& label, const QString& suffix, int decimals, double step);

   private slots:
      void edit(int id, double value);
      void reset();
      void updateControls();

   public:
      EqualizerGui(Equalizer*, QWidget* parent = 0);
      void updateValues() override;
      };

//---------------------------------------------------------
//   gui
//---------------------------------------------------------

EffectGui* Equalizer::gui()
      {
      if (!_gui)
            _gui = new EqualizerGui(this);
      return _gui;
      }

//---------------------------------------------------------
//   EqualizerGui
//---------------------------------------------------------

QDoubleSpinBox* EqualizerGui::spin(int id, const QString& label, const QString& suffix, int decimals, double step)
      {
      const ParDescr* d = _eq->parameter(id);
      QDoubleSpinBox* s = new QDoubleSpinBox;
      s->setDecimals(decimals);
      s->setRange(d->min, d->max);
      s->setSingleStep(step);
      s->setSuffix(suffix);
      s->setKeyboardTracking(false);
      s->setAccessibleName(label);
      return s;
      }

EqualizerGui::EqualizerGui(Equalizer* e, QWidget* parent)
   : EffectGui(e, parent), _eq(e)
      {
      QVBoxLayout* v = new QVBoxLayout(this);
      v->setContentsMargins(0, 0, 0, 0);
      v->setSpacing(4);
      _curve = new EqCurve(e);
      v->addWidget(_curve, 1);

      _band = new QComboBox;
      for (int i = 0; i < Equalizer::BANDS; ++i)
            _band->addItem(tr("Band %1").arg(i + 1));
      _band->setAccessibleName(tr("Band"));
      _on   = new QCheckBox(tr("On"));
      _type = new QComboBox;
      _type->addItems({ tr("Bell"), tr("Low shelf"), tr("High shelf"), tr("Low cut"), tr("High cut"), tr("Notch") });
      _type->setAccessibleName(tr("Type"));
      _freq   = spin(Equalizer::id(0, Equalizer::FREQ), tr("Frequency"), tr(" Hz"), 0, 10.0);
      _gain   = spin(Equalizer::id(0, Equalizer::GAIN), tr("Gain"),      tr(" dB"), 1, 0.5);
      _q      = spin(Equalizer::id(0, Equalizer::Q),    tr("Q"),         QString(), 2, 0.1);
      _output = spin(Equalizer::OUTPUT,                 tr("Output"),    tr(" dB"), 1, 0.5);
      _q->setPrefix(tr("Q "));
      _output->setPrefix(tr("Output "));
      QPushButton* reset = new QPushButton(tr("Reset"));

      QHBoxLayout* h = new QHBoxLayout;
      h->setSpacing(4);
      h->addWidget(_band);
      h->addWidget(_on);
      h->addWidget(_type);
      h->addWidget(_freq);
      h->addWidget(_gain);
      h->addWidget(_q);
      h->addStretch(1);
      h->addWidget(_output);
      h->addWidget(reset);
      v->addLayout(h);

      connect(_curve, SIGNAL(edited(int,double)), SLOT(edit(int,double)));
      connect(_curve, SIGNAL(selected(int)),      SLOT(updateControls()));
      connect(reset,  SIGNAL(clicked()),          SLOT(reset()));
      connect(_band,  static_cast<void (QComboBox::*)(int)>(&QComboBox::activated), this, [this](int i) {
            _curve->select(i);
            });
      connect(_on,    &QCheckBox::clicked, this, [this](bool on) {
            edit(Equalizer::id(_curve->selectedBand(), Equalizer::ON), on ? 1.0 : 0.0);
            });
      connect(_type,  static_cast<void (QComboBox::*)(int)>(&QComboBox::activated), this, [this](int t) {
            edit(Equalizer::id(_curve->selectedBand(), Equalizer::TYPE), t);
            });
      auto changed = static_cast<void (QDoubleSpinBox::*)(double)>(&QDoubleSpinBox::valueChanged);
      connect(_freq,   changed, this, [this](double d) { edit(Equalizer::id(_curve->selectedBand(), Equalizer::FREQ), d); });
      connect(_gain,   changed, this, [this](double d) { edit(Equalizer::id(_curve->selectedBand(), Equalizer::GAIN), d); });
      connect(_q,      changed, this, [this](double d) { edit(Equalizer::id(_curve->selectedBand(), Equalizer::Q), d); });
      connect(_output, changed, this, [this](double d) { edit(Equalizer::OUTPUT, d); });
      updateValues();
      }

//---------------------------------------------------------
//   edit
//---------------------------------------------------------

void EqualizerGui::edit(int id, double value)
      {
      EffectGui::valueChanged(value, id);
      updateValues();
      }

//---------------------------------------------------------
//   reset
//---------------------------------------------------------

void EqualizerGui::reset()
      {
      for (const ParDescr& d : _eq->parDescr())
            EffectGui::valueChanged(d.init, d.id);
      updateValues();
      }

//---------------------------------------------------------
//   updateValues
//---------------------------------------------------------

void EqualizerGui::updateValues()
      {
      updateControls();
      _curve->update();
      }

void EqualizerGui::updateControls()
      {
      const int i    = _curve->selectedBand();
      const EqBand b = _eq->band(i);
      const QSignalBlocker b1(_band), b2(_on), b3(_type), b4(_freq), b5(_gain), b6(_q), b7(_output);
      _band->setCurrentIndex(i);
      _on->setChecked(b.on);
      _type->setCurrentIndex(b.type);
      _freq->setValue(b.freq);
      _gain->setValue(b.gain);
      _q->setValue(b.q);
      _output->setValue(_eq->nvalue(Equalizer::OUTPUT));
      _type->setEnabled(b.on);
      _freq->setEnabled(b.on);
      _gain->setEnabled(b.on && EqBand::hasGain(b.type));
      _q->setEnabled(b.on);
      }

#include "equalizergui.moc"

}
