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
#include "effects/effectgui.h"

namespace Ms {

//---------------------------------------------------------
//   ConvolutionGui
//---------------------------------------------------------

class ConvolutionGui : public EffectGui {
      Q_OBJECT

      ConvolutionReverb* _reverb;
      QComboBox* _space;
      QDoubleSpinBox* _spin[ConvolutionReverb::PARAMETERS];

      void addSpin(QGridLayout*, int column, int id, const QString& label, const QString& suffix, double step);

   private slots:
      void spaceActivated(int);
      void loadFile();

   public:
      ConvolutionGui(ConvolutionReverb*, QWidget* parent = 0);
      void updateValues() override;
      };

//---------------------------------------------------------
//   gui
//---------------------------------------------------------

EffectGui* ConvolutionReverb::gui()
      {
      if (!_gui)
            _gui = new ConvolutionGui(this);
      return _gui;
      }

//---------------------------------------------------------
//   ConvolutionGui
//---------------------------------------------------------

ConvolutionGui::ConvolutionGui(ConvolutionReverb* e, QWidget* parent)
   : EffectGui(e, parent), _reverb(e)
      {
      QGridLayout* grid = new QGridLayout(this);
      grid->setContentsMargins(0, 0, 0, 0);

      QHBoxLayout* top = new QHBoxLayout;
      QLabel* label    = new QLabel(tr("Space:"));
      _space           = new QComboBox;
      _space->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
      _space->setMinimumContentsLength(24);
      _space->setAccessibleName(tr("Space"));
      label->setBuddy(_space);
      QPushButton* load = new QPushButton(tr("Load Impulse Response..."));
      top->addWidget(label);
      top->addWidget(_space, 1);
      top->addWidget(load);
      grid->addLayout(top, 0, 0, 1, 6);

      addSpin(grid, 0, ConvolutionReverb::WET,      tr("Reverb"),    tr(" dB"), 1.0);
      addSpin(grid, 1, ConvolutionReverb::DRY,      tr("Dry"),       tr(" dB"), 1.0);
      addSpin(grid, 2, ConvolutionReverb::PREDELAY, tr("Pre-delay"), tr(" ms"), 5.0);
      addSpin(grid, 3, ConvolutionReverb::LENGTH,   tr("Length"),    tr("%"),   5.0);
      addSpin(grid, 4, ConvolutionReverb::LOWCUT,   tr("Low cut"),   tr(" Hz"), 10.0);
      addSpin(grid, 5, ConvolutionReverb::HIGHCUT,  tr("High cut"),  tr(" Hz"), 500.0);

      grid->setRowStretch(3, 1);

      connect(_space, SIGNAL(activated(int)), SLOT(spaceActivated(int)));
      connect(load,   SIGNAL(clicked()),      SLOT(loadFile()));
      updateValues();
      }

//---------------------------------------------------------
//   addSpin
//---------------------------------------------------------

void ConvolutionGui::addSpin(QGridLayout* grid, int column, int id, const QString& text, const QString& suffix, double step)
      {
      const ParDescr* p = _reverb->parameter(id);
      QLabel* label     = new QLabel(text);
      QDoubleSpinBox* s = new QDoubleSpinBox;
      s->setDecimals(0);
      s->setRange(p->min, p->max);
      s->setSingleStep(step);
      s->setSuffix(suffix);
      s->setKeyboardTracking(false);
      s->setAccessibleName(text);
      if (id == ConvolutionReverb::WET || id == ConvolutionReverb::DRY)
            s->setSpecialValueText(tr("Off"));
      label->setBuddy(s);
      grid->addWidget(label, 1, column);
      grid->addWidget(s, 2, column);
      _spin[id] = s;
      connect(s, static_cast<void (QDoubleSpinBox::*)(double)>(&QDoubleSpinBox::valueChanged),
         this, [this, id](double v) { EffectGui::valueChanged(v, id); });
      }

//---------------------------------------------------------
//   updateValues
//---------------------------------------------------------

void ConvolutionGui::updateValues()
      {
      const QSignalBlocker block(_space);
      _space->clear();
      _space->addItem(tr("Concert hall"), "hall");
      _space->addItem(tr("Studio"),       "studio");
      _space->addItem(tr("Large hall"),   "large");
      int idx = _space->findData(_reverb->source());
      if (idx < 0) {
            const QString file = QFileInfo(_reverb->source()).fileName();
            _space->addItem(_reverb->sourceMissing() ? tr("%1 (not found)").arg(file) : file, _reverb->source());
            idx = _space->count() - 1;
            }
      _space->setCurrentIndex(idx);
      _space->setToolTip(_space->findData(_reverb->source()) > 2 ? QDir::toNativeSeparators(_reverb->source()) : QString());

      for (int i = ConvolutionReverb::SOURCE + 1; i < ConvolutionReverb::PARAMETERS; ++i) {
            const QSignalBlocker b(_spin[i]);
            _spin[i]->setValue(_reverb->nvalue(i));
            }
      }

//---------------------------------------------------------
//   spaceActivated
//---------------------------------------------------------

void ConvolutionGui::spaceActivated(int idx)
      {
      _reverb->setSource(_space->itemData(idx).toString());
      emit EffectGui::valueChanged();
      }

//---------------------------------------------------------
//   loadFile
//---------------------------------------------------------

void ConvolutionGui::loadFile()
      {
      const QString before = _reverb->source();
      const QString dir    = QFileInfo(before).isAbsolute() ? QFileInfo(before).path()
                             : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
      const QString path   = QFileDialog::getOpenFileName(this, tr("Load Impulse Response"), dir,
         tr("Audio Files") + " (*.wav *.flac *.aif *.aiff);;" + tr("All Files") + " (*)");
      if (path.isEmpty())
            return;
      if (!_reverb->setSource(path)) {
            _reverb->setSource(before);
            QMessageBox::warning(this, tr("Load Impulse Response"),
               tr("This file can't be used as an impulse response:\n%1").arg(QDir::toNativeSeparators(path)));
            return;
            }
      updateValues();
      emit EffectGui::valueChanged();
      }

#include "convolutiongui.moc"

}
