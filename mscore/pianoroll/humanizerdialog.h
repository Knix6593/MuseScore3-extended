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

#ifndef HUMANIZERDIALOG_H
#define HUMANIZERDIALOG_H

#include "humanizer.h"

namespace Ui {
class HumanizerDialog;
}

namespace Ms {

class PianorollEditor;

//---------------------------------------------------------
//   HumanizerDialog
//    works on the notes selected in the piano roll
//---------------------------------------------------------

class HumanizerDialog : public QDialog
      {
      Q_OBJECT

      Ui::HumanizerDialog* ui;
      PianorollEditor* _editor;
      Humanizer _humanizer;

      HumanizerSettings settings() const;
      void readSettings();
      void writeSettings() const;
      bool getNotes(QList<Note*>&);
      void report(const HumanizerResult&, const QString&);

   private slots:
      void apply();
      void shift();
      void reset();

   protected:
      void changeEvent(QEvent*) override;
      void hideEvent(QHideEvent*) override;

   public:
      explicit HumanizerDialog(PianorollEditor*);
      ~HumanizerDialog();

      void scoreChanged();
      };

}     // namespace Ms
#endif
