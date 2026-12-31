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

#ifndef HUMANIZER_H
#define HUMANIZER_H

#include <random>

namespace Ms {

class Chord;
class Note;
class NoteEventList;
class Score;

//---------------------------------------------------------
//   HumanizerSettings
//    velocities are MIDI velocity steps,
//    times are ticks (480 = quarter note)
//---------------------------------------------------------

struct HumanizerSettings {
      enum class Articulated { HUMANIZE, KEEP_LENGTH, UNTOUCHED };

      bool voices[4]             { true, true, true, true };
      Articulated articulated    { Articulated::KEEP_LENGTH };
      bool staccatoOnly          { false };     // which articulations count

      bool velocity              { true };
      bool absolute              { false };     // write fixed values, not offsets to the dynamics
      int  range                 { 8 };
      bool wide                  { false };     // use the full range instead of a bell curve
      int  smoothness            { 50 };        // percent
      int  accent                { 3 };
      int  chordVelocitySpread   { 10 };
      bool overrideBase          { false };
      int  base                  { 64 };

      bool onset                 { true };
      int  maxShift              { 12 };
      int  chordOnsetSpread      { 12 };
      bool allowEarly            { false };
      bool tightDownbeats        { true };
      bool shareVoices           { true };      // same onset for all voices of a staff

      bool length                { true };
      bool trimAll               { false };     // else only notes which end at a barline
      int  trimMin               { 5 };
      int  trimMax               { 20 };
      };

struct HumanizerResult {
      int velocity   { 0 };         // number of notes changed
      int timing     { 0 };
      int untouched  { 0 };         // notes left alone because of an articulation
      int skipped    { 0 };         // grace notes, ornaments, tremolos ...
      int atLimit    { 0 };         // velocity would have left 1-127
      };

//---------------------------------------------------------
//   Humanizer
//    The functions which change notes must be called between
//    Score::startCmd() and Score::endCmd(). The notes may come
//    in any order, tied notes are represented by the first one.
//---------------------------------------------------------

class Humanizer {
      // Timing as it was before, so that applying again starts from
      // the original instead of adding up. Valid for one score.
      struct Original {
            int ontime;
            int len;
            bool automatic;         // came from MuseScore, not from the user
            int newOntime;          // what we made of it
            int newLen;
            };

      std::mt19937 _random;
      QHash<QString, Original> _originals;

      qreal uniform();
      qreal gauss();
      qreal drawOnset(const HumanizerSettings&, qreal metricWeight);

      const Original* original(const Note*) const;

   public:
      Humanizer();
      explicit Humanizer(unsigned seed) : _random(seed) {}

      void clear() { _originals.clear(); }

      HumanizerResult apply(const QList<Note*>&, const HumanizerSettings&);
      HumanizerResult shiftVelocity(const QList<Note*>&, const HumanizerSettings&, int delta);
      HumanizerResult reset(const QList<Note*>&, const HumanizerSettings&);

      static int offsetForVelocity(int base, int velocity);
      static int noteOff(const Note*);
      };

}     // namespace Ms
#endif
