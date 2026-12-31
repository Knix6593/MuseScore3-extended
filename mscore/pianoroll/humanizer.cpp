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

#include "humanizer.h"

#include "libmscore/articulation.h"
#include "libmscore/chord.h"
#include "libmscore/measure.h"
#include "libmscore/navigate.h"
#include "libmscore/note.h"
#include "libmscore/noteevent.h"
#include "libmscore/score.h"
#include "libmscore/staff.h"
#include "libmscore/sym.h"
#include "libmscore/tie.h"
#include "libmscore/undo.h"

namespace Ms {

//---------------------------------------------------------
//   primaryNote
//    Parts and linked staves have copies of a note. Only the
//    one in the primary staff of the master score is played.
//---------------------------------------------------------

static Note* primaryNote(Note* note)
      {
      for (ScoreElement* e : note->linkList()) {
            Note* n = toNote(e);
            if (n->score()->isMaster() && n->staff() && n->staff()->primaryStaff())
                  return n;
            }
      return note;
      }

//---------------------------------------------------------
//   primaryNotes
//    sorted by voice and time, every note once
//---------------------------------------------------------

static QList<Note*> primaryNotes(const QList<Note*>& notes, const HumanizerSettings& s)
      {
      QList<Note*> result;
      QSet<Note*> seen;
      for (Note* n : notes) {
            Note* note = primaryNote(n->firstTiedNote());
            if (!s.voices[note->voice()] || seen.contains(note))
                  continue;
            seen.insert(note);
            result.append(note);
            }
      std::stable_sort(result.begin(), result.end(), [](const Note* a, const Note* b) {
            if (a->track() != b->track())
                  return a->track() < b->track();
            if (a->tick() != b->tick())
                  return a->tick() < b->tick();
            if (a->chord() != b->chord()) {         // grace notes
                  if (a->chord()->isGrace() != b->chord()->isGrace())
                        return a->chord()->isGrace();
                  return std::less<const Chord*>()(a->chord(), b->chord());
                  }
            return a->pitch() < b->pitch();
            });
      return result;
      }

//---------------------------------------------------------
//   setEvents, setVelocity
//    including the linked notes
//---------------------------------------------------------

static void setEvents(Note* note, NoteEventList events)
      {
      for (ScoreElement* e : note->linkList())
            note->score()->undo(new ChangeNoteEventList(toNote(e), events));
      }

static void setVelocity(Note* note, Note::ValueType type, int value)
      {
      for (ScoreElement* e : note->linkList())
            note->score()->undo(new ChangeVelocity(toNote(e), type, value));
      }

//---------------------------------------------------------
//   updateScore
//    Bring the dynamics and the automatic play events (swing,
//    articulations, arpeggios) up to date.
//---------------------------------------------------------

static void updateScore(const QList<Note*>& notes)
      {
      if (notes.isEmpty())
            return;
      const Measure* first = notes.front()->chord()->measure();
      const Measure* last  = first;
      for (const Note* note : notes) {
            const Measure* m = note->chord()->measure();
            if (m->tick() < first->tick())
                  first = m;
            if (m->tick() > last->tick())
                  last = m;
            }
      Score* score = notes.front()->score();
      score->createPlayEvents(first, last->nextMeasure());
      score->updateVelo();
      }

//---------------------------------------------------------
//   isArticulated
//---------------------------------------------------------

static bool isArticulated(const Chord* chord, bool staccatoOnly)
      {
      for (const Articulation* a : chord->articulations()) {
            // also finds the staccatissimos, which Articulation::isStaccato() doesn't
            if (!staccatoOnly || QString(Sym::id2name(a->symId())).contains("staccat", Qt::CaseInsensitive))
                  return true;
            }
      return false;
      }

//---------------------------------------------------------
//   metricWeight
//    1 = downbeat, 0.5 = secondary strong beat, 0.25 = other
//    beats, negative = between the beats
//---------------------------------------------------------

static qreal metricWeight(const Chord* chord)
      {
      const Measure* m      = chord->measure();
      const TimeSigFrac sig = m->timesig();
      const int beatTicks   = sig.beatTicks();
      const int beats       = sig.beatsPerMeasure();
      const int tick        = (chord->rtick() + m->anacrusisOffset()).ticks();

      if (tick % beatTicks == 0) {
            const int beat = tick / beatTicks;
            if (beat == 0)
                  return 1.0;
            if (beats % 2 == 0 && beat == beats / 2 && (beats >= 4 || sig.isCompound()))
                  return 0.5;
            return 0.25;
            }
      return (tick * 2) % beatTicks == 0 ? -0.25 : -0.4;
      }

//---------------------------------------------------------
//   baseVelocity
//    from dynamics and hairpins
//---------------------------------------------------------

static int baseVelocity(const Note* note, const HumanizerSettings& s)
      {
      if (s.overrideBase)
            return qBound(1, s.base, 127);
      return qBound(1, note->staff()->velocities().val(note->tick()), 127);
      }

//---------------------------------------------------------
//   key
//---------------------------------------------------------

static QString key(const Note* note)
      {
      return QString("%1:%2:%3").arg(note->track()).arg(note->tick().ticks()).arg(note->pitch());
      }

//---------------------------------------------------------
//   Humanizer
//---------------------------------------------------------

Humanizer::Humanizer()
   : _random(std::random_device{}())
      {
      }

//---------------------------------------------------------
//   uniform
//    0 <= x < 1
//---------------------------------------------------------

qreal Humanizer::uniform()
      {
      return _random() / 4294967296.0;
      }

//---------------------------------------------------------
//   gauss
//    standard normal distribution (Box-Muller)
//---------------------------------------------------------

qreal Humanizer::gauss()
      {
      const qreal u = 1.0 - uniform();
      const qreal v = uniform();
      return std::sqrt(-2.0 * std::log(u)) * std::cos(2.0 * M_PI * v);
      }

//---------------------------------------------------------
//   drawOnset
//---------------------------------------------------------

qreal Humanizer::drawOnset(const HumanizerSettings& s, qreal weight)
      {
      const qreal g = gauss() * 0.4;
      qreal onset   = qBound(-1.0, s.allowEarly ? g : std::abs(g), 1.0) * s.maxShift;
      if (s.tightDownbeats && weight >= 1.0)
            onset *= 0.5;
      return onset;
      }

//---------------------------------------------------------
//   original
//    0 if we have not changed the note, or if somebody else
//    has changed it since
//---------------------------------------------------------

const Humanizer::Original* Humanizer::original(const Note* note) const
      {
      auto i = _originals.constFind(key(note));
      if (i == _originals.constEnd() || note->playEvents().size() != 1)
            return nullptr;
      const NoteEvent& e = note->playEvents().front();
      if (e.ontime() != i->newOntime || e.len() != i->newLen)
            return nullptr;
      return &*i;
      }

//---------------------------------------------------------
//   offsetForVelocity
//    The offset of a note is a percentage of the velocity
//    given by the dynamics, see Note::customizeVelocity().
//    That rounds towards zero, so round away from it here.
//---------------------------------------------------------

int Humanizer::offsetForVelocity(int base, int velocity)
      {
      const int delta = velocity - base;
      const int abs   = (std::abs(delta) * 100 + base - 1) / base;
      return delta < 0 ? -abs : abs;
      }

//---------------------------------------------------------
//   noteOff
//    Tick where a note ends when played. Like the renderer:
//    play events are per mille of the first of tied notes,
//    the others are appended.
//---------------------------------------------------------

int Humanizer::noteOff(const Note* note)
      {
      if (note->playEvents().isEmpty())
            return note->tick().ticks();
      const int ticks    = note->chord()->actualTicks().ticks();
      const NoteEvent& e = note->playEvents().back();
      int off            = note->tick().ticks() + ticks * e.ontime() / 1000 + ticks * e.len() / 1000;
      QSet<const Note*> seen { note };
      for (const Note* n = note; n->tieFor() && n->tieFor()->endNote(); ) {
            n = n->tieFor()->endNote();
            if (seen.contains(n) || n->playEvents().size() != 1)
                  break;
            seen.insert(n);
            off += n->chord()->actualTicks().ticks() * n->playEvents().front().len() / 1000;
            }
      return off;
      }

//---------------------------------------------------------
//   apply
//---------------------------------------------------------

HumanizerResult Humanizer::apply(const QList<Note*>& noteList, const HumanizerSettings& s)
      {
      HumanizerResult result;
      const QList<Note*> notes = primaryNotes(noteList, s);
      updateScore(notes);

      const qreal sigma       = s.range * (s.wide ? 0.7 : 0.45);
      const qreal persistence = s.smoothness / 100.0 * 0.9;
      const qreal innovation  = std::sqrt(1.0 - persistence * persistence);
      const int trimMin       = qMin(s.trimMin, s.trimMax);
      const int trimMax       = qMax(s.trimMin, s.trimMax);

      int track   = -1;
      qreal drift = 0.0;
      QHash<QPair<int, int>, qreal> onsets;           // staff, tick

      for (int i = 0; i < notes.size(); ) {
            Chord* chord = notes[i]->chord();
            int end      = i + 1;
            while (end < notes.size() && notes[end]->chord() == chord)
                  ++end;
            const int first = i;
            i = end;
            const bool several = chord->notes().size() > 1;

            if (chord->isGrace()) {
                  result.skipped += end - first;
                  continue;
                  }
            const bool articulated = s.articulated != HumanizerSettings::Articulated::HUMANIZE
                                     && isArticulated(chord, s.staccatoOnly);
            if (articulated && s.articulated == HumanizerSettings::Articulated::UNTOUCHED) {
                  result.untouched += end - first;
                  continue;
                  }

            if (chord->track() != track) {
                  track = chord->track();
                  drift = 0.0;
                  }
            const qreal weight = metricWeight(chord);

            qreal chordVelocity = 0.0;
            if (s.velocity) {
                  drift         = persistence * drift + innovation * gauss() * sigma;
                  chordVelocity = qBound(qreal(-s.range), drift, qreal(s.range)) + weight * s.accent;
                  }

            qreal chordOnset = 0.0;
            if (s.onset) {
                  const QPair<int, int> k(chord->staffIdx(), chord->tick().ticks());
                  if (s.shareVoices && onsets.contains(k))
                        chordOnset = onsets.value(k);
                  else {
                        chordOnset = drawOnset(s, weight);
                        onsets.insert(k, chordOnset);
                        }
                  }

            // the first change turns it off for the whole chord
            const bool automatic = chord->playEventType() == PlayEventType::Auto;
            const int ticks      = chord->actualTicks().ticks();

            for (int k = first; k < end; ++k) {
                  Note* note = notes[k];

                  if (s.velocity) {
                        const int base = baseVelocity(note, s);
                        qreal spread   = 0.0;
                        if (several) {
                              const qreal limit = s.chordVelocitySpread;
                              spread = qBound(-limit, gauss() * limit * (s.wide ? 0.8 : 0.5), limit);
                              }
                        const int wanted   = base + qRound(chordVelocity + spread);
                        const int velocity = qBound(1, wanted, 127);
                        if (velocity != wanted)
                              ++result.atLimit;
                        if (s.absolute)
                              setVelocity(note, Note::ValueType::USER_VAL, velocity);
                        else
                              setVelocity(note, Note::ValueType::OFFSET_VAL, offsetForVelocity(base, velocity));
                        ++result.velocity;
                        }

                  if (!s.onset && !s.length)
                        continue;
                  if (note->playEvents().size() != 1 || ticks <= 0) {
                        ++result.skipped;
                        continue;
                        }

                  // Swing, articulations and arpeggios are in here: only add to it
                  NoteEvent event = note->playEvents().front();
                  bool wasAuto    = automatic;
                  if (const Original* o = original(note)) {
                        event.setOntime(o->ontime);
                        event.setLen(o->len);
                        wasAuto = o->automatic;
                        }
                  const int oldOntime = event.ontime();
                  const int oldLen    = event.len();
                  const int oldEnd    = event.offtime();

                  qreal onset = 0.0;
                  if (s.onset) {
                        const qreal cap = qMin(qreal(s.maxShift + s.chordOnsetSpread), 0.2 * ticks);
                        qreal spread    = 0.0;
                        if (several) {
                              spread = qBound(-1.0, gauss() * 0.5, 1.0) * s.chordOnsetSpread;
                              if (!s.allowEarly)
                                    spread = std::abs(spread);
                              }
                        onset = qBound(s.allowEarly ? -cap : 0.0, chordOnset + spread, cap);

                        // not before the same key has been released
                        ChordRest* prev = onset < 0.0 ? prevChordRest(chord) : nullptr;
                        if (prev && prev->isChord()) {
                              const qreal start = note->tick().ticks() + ticks * oldOntime / 1000.0;
                              for (const Note* n : toChord(prev)->notes()) {
                                    if (n->ppitch() == note->ppitch())
                                          onset = qMax(onset, qMin(0.0, noteOff(n->firstTiedNote()) - start));
                                    }
                              }
                        }
                  const int shift = qRound(1000.0 * onset / ticks);

                  int newEnd = oldEnd;                // a later start does not move the end
                  if (articulated)
                        newEnd = qMin(oldEnd + shift, qMax(oldEnd, 1000));
                  else if (s.length) {
                        const Chord* lastChord = note->lastTiedNote()->chord();
                        const Fraction written = lastChord->tick() + lastChord->actualTicks();
                        const int tied         = (written - chord->tick()).ticks() - ticks;
                        const bool atBarline   = written == lastChord->measure()->endTick()
                                                 && oldEnd >= 950;
                        if (s.trimAll || atBarline) {
                              const qreal sounding = ticks * oldLen / 1000.0;
                              const qreal late     = qMax(0.0, onset);
                              const qreal room     = qMin(0.8 * (sounding + tied), sounding) - late;
                              const qreal trim     = trimMin + uniform() * (trimMax - trimMin);
                              newEnd -= qRound(1000.0 * qBound(0.0, trim, qMax(0.0, room)) / ticks);
                              }
                        }

                  event.setOntime(oldOntime + shift);
                  event.setLen(qMax(1, newEnd - event.ontime()));

                  NoteEventList events;
                  events.clear();
                  events.append(event);
                  setEvents(note, events);
                  _originals.insert(key(note), { oldOntime, oldLen, wasAuto, event.ontime(), event.len() });
                  ++result.timing;
                  }
            }
      return result;
      }

//---------------------------------------------------------
//   shiftVelocity
//    louder or softer by a fixed amount, keeps the differences
//---------------------------------------------------------

HumanizerResult Humanizer::shiftVelocity(const QList<Note*>& noteList, const HumanizerSettings& s, int delta)
      {
      HumanizerResult result;
      const QList<Note*> notes = primaryNotes(noteList, s);
      updateScore(notes);

      for (Note* note : notes) {
            const int base     = baseVelocity(note, s);
            const int wanted   = note->customizeVelocity(base) + delta;
            const int velocity = qBound(1, wanted, 127);
            if (velocity != wanted)
                  ++result.atLimit;
            if (note->veloType() == Note::ValueType::USER_VAL)
                  setVelocity(note, Note::ValueType::USER_VAL, velocity);
            else
                  setVelocity(note, Note::ValueType::OFFSET_VAL, offsetForVelocity(base, velocity));
            ++result.velocity;
            }
      return result;
      }

//---------------------------------------------------------
//   reset
//    Velocity as given by the dynamics. Timing as it was
//    before humanizing if that was edited by the user, else
//    MuseScore's own, with swing and articulations.
//---------------------------------------------------------

HumanizerResult Humanizer::reset(const QList<Note*>& noteList, const HumanizerSettings& s)
      {
      HumanizerResult result;
      const QList<Note*> notes = primaryNotes(noteList, s);
      const bool timing        = s.onset || s.length;

      QSet<Note*> selected;
      QList<Chord*> chords;
      for (Note* note : notes) {
            if (s.velocity && (note->veloType() != Note::ValueType::OFFSET_VAL || note->veloOffset())) {
                  setVelocity(note, Note::ValueType::OFFSET_VAL, 0);
                  ++result.velocity;
                  }
            if (timing && note->chord()->playEventType() == PlayEventType::User) {
                  selected.insert(note);
                  if (chords.isEmpty() || chords.back() != note->chord())
                        chords.append(note->chord());
                  }
            }
      if (chords.isEmpty())
            return result;

      // Automatic play events are a property of the whole chord. So make
      // all of it automatic, then put back what shall stay as it is.
      QList<QPair<Note*, NoteEventList>> keep;
      for (Chord* chord : qAsConst(chords)) {
            for (Note* note : chord->notes()) {
                  NoteEventList events = note->playEvents();
                  if (selected.contains(note)) {
                        ++result.timing;
                        const Original* o = original(note);
                        if (!o || o->automatic)
                              continue;
                        events.front().setOntime(o->ontime);
                        events.front().setLen(o->len);
                        }
                  keep.append({ note, events });
                  }
            for (ScoreElement* e : chord->notes().front()->linkList()) {
                  Chord* c = toNote(e)->chord();
                  c->score()->undo(new ChangeChordPlayEventType(c, PlayEventType::Auto));
                  }
            }
      updateScore(notes);

      for (const auto& k : qAsConst(keep)) {
            if (static_cast<const QList<NoteEvent>&>(k.first->playEvents()) != k.second)
                  setEvents(k.first, k.second);
            }
      for (const Note* note : qAsConst(selected))
            _originals.remove(key(note));
      return result;
      }

}     // namespace Ms
