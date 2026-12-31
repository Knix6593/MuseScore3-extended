//=============================================================================
//  MuseScore
//  Music Composition & Notation
//
//  Copyright (C) 2026 MuseScore Evolution contributors
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 2.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, write to the Free Software
//  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
//=============================================================================

#include "humanizerdialog.h"
#include "ui_humanizerdialog.h"

#include "pianoroll.h"

#include "libmscore/score.h"
#include "mscore/seq.h"

namespace Ms {

//---------------------------------------------------------
//   HumanizerDialog
//---------------------------------------------------------

HumanizerDialog::HumanizerDialog(PianorollEditor* editor)
   : QDialog(editor), ui(new Ui::HumanizerDialog), _editor(editor)
      {
      setObjectName("HumanizerDialog");
      setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
      ui->setupUi(this);
      ui->articulated->setCurrentIndex(int(HumanizerSettings::Articulated::KEEP_LENGTH));

      connect(ui->bnApply, &QPushButton::clicked, this, &HumanizerDialog::apply);
      connect(ui->bnShift, &QPushButton::clicked, this, &HumanizerDialog::shift);
      connect(ui->bnReset, &QPushButton::clicked, this, &HumanizerDialog::reset);
      connect(ui->bnClose, &QPushButton::clicked, this, &QDialog::close);

      readSettings();
      ui->baseVelocity->setEnabled(ui->overrideBase->isChecked());
      connect(ui->overrideBase, &QCheckBox::toggled, ui->baseVelocity, &QWidget::setEnabled);
      }

//---------------------------------------------------------
//   ~HumanizerDialog
//---------------------------------------------------------

HumanizerDialog::~HumanizerDialog()
      {
      delete ui;
      }

//---------------------------------------------------------
//   changeEvent
//---------------------------------------------------------

void HumanizerDialog::changeEvent(QEvent* event)
      {
      QDialog::changeEvent(event);
      if (event->type() == QEvent::LanguageChange)
            ui->retranslateUi(this);
      }

//---------------------------------------------------------
//   hideEvent
//---------------------------------------------------------

void HumanizerDialog::hideEvent(QHideEvent* event)
      {
      writeSettings();
      ui->status->clear();
      QDialog::hideEvent(event);
      }

//---------------------------------------------------------
//   scoreChanged
//---------------------------------------------------------

void HumanizerDialog::scoreChanged()
      {
      _humanizer.clear();
      ui->status->clear();
      }

//---------------------------------------------------------
//   settings
//---------------------------------------------------------

HumanizerSettings HumanizerDialog::settings() const
      {
      HumanizerSettings s;
      s.voices[0]           = ui->voice1->isChecked();
      s.voices[1]           = ui->voice2->isChecked();
      s.voices[2]           = ui->voice3->isChecked();
      s.voices[3]           = ui->voice4->isChecked();
      s.articulated         = HumanizerSettings::Articulated(ui->articulated->currentIndex());
      s.staccatoOnly        = ui->whichArticulations->currentIndex() == 1;

      s.velocity            = ui->groupVelocity->isChecked();
      s.absolute            = ui->velocityMode->currentIndex() == 1;
      s.range               = ui->velocityRange->value();
      s.wide                = ui->velocityShape->currentIndex() == 1;
      s.smoothness          = ui->smoothness->value();
      s.accent              = ui->accent->value();
      s.chordVelocitySpread = ui->chordVelocitySpread->value();
      s.overrideBase        = ui->overrideBase->isChecked();
      s.base                = ui->baseVelocity->value();

      s.onset               = ui->groupOnset->isChecked();
      s.maxShift            = ui->maxShift->value();
      s.chordOnsetSpread    = ui->chordOnsetSpread->value();
      s.allowEarly          = ui->allowEarly->isChecked();
      s.tightDownbeats      = ui->tightDownbeats->isChecked();
      s.shareVoices         = ui->shareVoices->isChecked();

      s.length              = ui->groupLength->isChecked();
      s.trimAll             = ui->lengthScope->currentIndex() == 1;
      s.trimMin             = ui->trimMin->value();
      s.trimMax             = ui->trimMax->value();
      return s;
      }

//---------------------------------------------------------
//   readSettings
//---------------------------------------------------------

void HumanizerDialog::readSettings()
      {
      QSettings settings;
      settings.beginGroup("Humanizer");
      for (QSpinBox* w : findChildren<QSpinBox*>())
            w->setValue(settings.value(w->objectName(), w->value()).toInt());
      for (QComboBox* w : findChildren<QComboBox*>())
            w->setCurrentIndex(qBound(0, settings.value(w->objectName(), w->currentIndex()).toInt(), w->count() - 1));
      for (QCheckBox* w : findChildren<QCheckBox*>())
            w->setChecked(settings.value(w->objectName(), w->isChecked()).toBool());
      for (QGroupBox* w : findChildren<QGroupBox*>()) {
            if (w->isCheckable())
                  w->setChecked(settings.value(w->objectName(), w->isChecked()).toBool());
            }
      settings.endGroup();
      }

//---------------------------------------------------------
//   writeSettings
//---------------------------------------------------------

void HumanizerDialog::writeSettings() const
      {
      QSettings settings;
      settings.beginGroup("Humanizer");
      for (const QSpinBox* w : findChildren<QSpinBox*>())
            settings.setValue(w->objectName(), w->value());
      for (const QComboBox* w : findChildren<QComboBox*>())
            settings.setValue(w->objectName(), w->currentIndex());
      for (const QCheckBox* w : findChildren<QCheckBox*>())
            settings.setValue(w->objectName(), w->isChecked());
      for (const QGroupBox* w : findChildren<QGroupBox*>()) {
            if (w->isCheckable())
                  settings.setValue(w->objectName(), w->isChecked());
            }
      settings.endGroup();
      }

//---------------------------------------------------------
//   getNotes
//---------------------------------------------------------

bool HumanizerDialog::getNotes(QList<Note*>& notes)
      {
      // During playback another thread reads the play events
      if (seq && seq->isPlaying()) {
            ui->status->setText(tr("Stop playback first."));
            return false;
            }
      notes = _editor->selectedNotes();
      if (notes.isEmpty()) {
            ui->status->setText(tr("Select notes in the piano roll first."));
            return false;
            }
      return true;
      }

//---------------------------------------------------------
//   report
//---------------------------------------------------------

void HumanizerDialog::report(const HumanizerResult& r, const QString& text)
      {
      QStringList parts { text };
      if (r.velocity)
            parts << tr("velocity of %n note(s)", "", r.velocity);
      if (r.timing)
            parts << tr("timing of %n note(s)", "", r.timing);
      if (!r.velocity && !r.timing)
            parts << tr("nothing changed");
      if (r.untouched)
            parts << tr("%n articulated note(s) left untouched", "", r.untouched);
      if (r.skipped)
            parts << tr("%n grace or ornamented note(s) without new timing", "", r.skipped);
      if (r.atLimit)
            parts << tr("%n note(s) at the velocity limit", "", r.atLimit);
      const QString head = parts.takeFirst();
      ui->status->setText(head + " " + parts.join(", ") + ".");
      _editor->notesHumanized();
      }

//---------------------------------------------------------
//   apply
//---------------------------------------------------------

void HumanizerDialog::apply()
      {
      QList<Note*> notes;
      if (!getNotes(notes))
            return;
      Score* score = _editor->score();
      score->startCmd();
      const HumanizerResult r = _humanizer.apply(notes, settings());
      score->endCmd();
      report(r, tr("Humanized:"));
      }

//---------------------------------------------------------
//   shift
//---------------------------------------------------------

void HumanizerDialog::shift()
      {
      QList<Note*> notes;
      if (!getNotes(notes))
            return;
      Score* score = _editor->score();
      score->startCmd();
      const HumanizerResult r = _humanizer.shiftVelocity(notes, settings(), ui->shiftAmount->value());
      score->endCmd();
      report(r, tr("Shifted:"));
      }

//---------------------------------------------------------
//   reset
//---------------------------------------------------------

void HumanizerDialog::reset()
      {
      QList<Note*> notes;
      if (!getNotes(notes))
            return;
      Score* score = _editor->score();
      score->startCmd();
      const HumanizerResult r = _humanizer.reset(notes, settings());
      score->endCmd();
      report(r, tr("Reset:"));
      }

}     // namespace Ms
