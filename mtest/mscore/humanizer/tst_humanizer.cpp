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

#include <QtTest/QtTest>
#include "mtest/testutils.h"

#include "libmscore/chord.h"
#include "libmscore/excerpt.h"
#include "libmscore/measure.h"
#include "libmscore/note.h"
#include "libmscore/score.h"
#include "libmscore/segment.h"
#include "libmscore/undo.h"
#include "audio/midi/event.h"
#include "mscore/pianoroll/humanizer.h"

#define DIR QString("mscore/humanizer/")

using namespace Ms;

struct Played {
      int pitch, on, off, velocity;
      bool operator==(const Played& p) const {
            return pitch == p.pitch && on == p.on && off == p.off && velocity == p.velocity;
            }
      };

//---------------------------------------------------------
//   TestHumanizer
//---------------------------------------------------------

class TestHumanizer : public QObject, public MTest
      {
      Q_OBJECT

      QList<Note*> notes(MasterScore*) const;
      QList<Played> play(MasterScore*) const;
      HumanizerSettings only(bool velocity, bool onset, bool length) const;

   private slots:
      void initTestCase() { initMTest(); }
      void offset();
      void velocity();
      void onset_data();
      void onset();
      void tied();
      void trim();
      void articulated();
      void again();
      void undoRedo();
      void reset();
      void resetPartOfChord();
      void resetUserTiming();
      void shift();
      void early();
      void parts();
      void redoAfterPlaying();
      };

// first of tied notes only, like the piano roll
QList<Note*> TestHumanizer::notes(MasterScore* score) const
      {
      QList<Note*> result;
      for (Segment* s = score->firstSegment(SegmentType::ChordRest); s; s = s->next1(SegmentType::ChordRest)) {
            if (s->element(0) && s->element(0)->isChord()) {
                  for (Note* n : toChord(s->element(0))->notes()) {
                        if (!n->tieBack())
                              result.append(n);
                        }
                  }
            }
      return result;
      }

QList<Played> TestHumanizer::play(MasterScore* score) const
      {
      EventMap events;
      score->renderMidi(&events, false, false, SynthesizerState());
      QList<Played> result;
      for (const auto& e : events) {
            if (e.second.type() != ME_NOTEON)
                  continue;
            if (e.second.velo())
                  result.append({ e.second.pitch(), e.first, -1, e.second.velo() });
            else {
                  for (Played& p : result) {
                        if (p.pitch == e.second.pitch() && p.off < 0) {
                              p.off = e.first;
                              break;
                              }
                        }
                  }
            }
      std::stable_sort(result.begin(), result.end(), [](const Played& a, const Played& b) {
            return a.on / 120 != b.on / 120 ? a.on / 120 < b.on / 120 : a.pitch < b.pitch;
            });
      return result;
      }

HumanizerSettings TestHumanizer::only(bool velocity, bool onset, bool length) const
      {
      HumanizerSettings s;
      s.velocity = velocity;
      s.onset    = onset;
      s.length   = length;
      return s;
      }

// every velocity can be reached exactly, up to a base of 100
void TestHumanizer::offset()
      {
      for (int base = 1; base <= 127; ++base) {
            for (int velocity = 1; velocity <= 127; ++velocity) {
                  const int offset = Humanizer::offsetForVelocity(base, velocity);
                  const int result = base + (base * offset) / 100;
                  QVERIFY(qAbs(result - velocity) <= (base > 100 ? 1 : 0));
                  }
            }
      }

void TestHumanizer::velocity()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      const QList<Played> before = play(score);
      QCOMPARE(before.size(), 12);
      HumanizerSettings s = only(true, false, false);
      s.accent = 0;
      s.chordVelocitySpread = 0;
      bool changed = false;
      for (unsigned seed = 0; seed < 50; ++seed) {
            for (bool absolute : { false, true }) {
                  s.absolute = absolute;
                  Humanizer h(seed);
                  score->startCmd();
                  QCOMPARE(h.apply(notes(score), s).velocity, 12);
                  score->endCmd();
                  const QList<Played> after = play(score);
                  for (int i = 0; i < before.size(); ++i) {
                        // really steps, in piano as well as in forte
                        if (!absolute)
                              QVERIFY(qAbs(after[i].velocity - before[i].velocity) <= s.range + 1);
                        changed |= after[i].velocity != before[i].velocity;
                        QCOMPARE(after[i].on, before[i].on);
                        QCOMPARE(after[i].off, before[i].off);
                        }
                  score->undoRedo(true, 0);
                  }
            }
      QVERIFY(changed);
      QCOMPARE(play(score), before);
      delete score;
      }

void TestHumanizer::onset_data()
      {
      QTest::addColumn<QString>("file");
      QTest::newRow("straight") << "humanizer.mscx";
      QTest::newRow("swing") << "swing.mscx";
      }

// a later start doesn't move the end and is never more than asked for
void TestHumanizer::onset()
      {
      QFETCH(QString, file);
      MasterScore* score = readScore(DIR + file);
      const QList<Played> before = play(score);
      HumanizerSettings s = only(false, true, false);
      s.articulated = HumanizerSettings::Articulated::HUMANIZE;
      for (unsigned seed = 0; seed < 50; ++seed) {
            Humanizer h(seed);
            score->startCmd();
            h.apply(notes(score), s);
            score->endCmd();
            const QList<Played> after = play(score);
            QCOMPARE(after.size(), before.size());
            for (int i = 0; i < before.size(); ++i) {
                  QCOMPARE(after[i].pitch, before[i].pitch);
                  const int d = after[i].on - before[i].on;
                  QVERIFY(d >= 0 && d <= s.maxShift + s.chordOnsetSpread);
                  QVERIFY(qAbs(after[i].off - before[i].off) <= 1);
                  }
            score->undoRedo(true, 0);
            }
      delete score;
      }

// the tied note must get as much as the others, whatever its length
void TestHumanizer::tied()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      const Played before = play(score).last();
      QCOMPARE(before.on, 3 * 1920 - 480);
      HumanizerSettings s = only(false, false, true);
      s.trimMin = s.trimMax = 40;
      Humanizer h(1);
      score->startCmd();
      h.apply(notes(score), s);
      score->endCmd();
      const Played after = play(score).last();
      QCOMPARE(after.on, before.on);
      QVERIFY(qAbs(before.off - after.off - 40) <= 1);
      QCOMPARE(Humanizer::noteOff(notes(score).last()), after.off + 1);
      delete score;
      }

void TestHumanizer::trim()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      const QList<Played> before = play(score);
      HumanizerSettings s = only(false, false, true);
      s.articulated = HumanizerSettings::Articulated::HUMANIZE;
      s.trimMin = s.trimMax = 24;
      Humanizer h(1);
      score->startCmd();
      h.apply(notes(score), s);
      score->endCmd();
      const QList<Played> after = play(score);
      for (int i = 0; i < before.size(); ++i) {
            // last quarter of m1, last eighth of m2 and the tied note
            const bool last = i == 5 || i == 10 || i == 11;
            QVERIFY(qAbs(before[i].off - after[i].off - (last ? 24 : 0)) <= 1);
            }
      delete score;
      }

void TestHumanizer::articulated()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      const QList<Played> before = play(score);
      HumanizerSettings s;
      s.trimAll = true;
      for (int mode = 0; mode < 2; ++mode) {
            s.staccatoOnly = mode;
            s.articulated  = HumanizerSettings::Articulated::UNTOUCHED;
            Humanizer h(3);
            score->startCmd();
            QCOMPARE(h.apply(notes(score), s).untouched, mode ? 1 : 2);
            score->endCmd();
            QCOMPARE(play(score)[3], before[3]);
            QCOMPARE(play(score)[5] == before[5], !mode);
            score->undoRedo(true, 0);

            s.articulated = HumanizerSettings::Articulated::KEEP_LENGTH;
            score->startCmd();
            h.apply(notes(score), s);
            score->endCmd();
            const Played p = play(score)[3];
            QVERIFY(qAbs((p.off - p.on) - (before[3].off - before[3].on)) <= 1);
            score->undoRedo(true, 0);
            }
      delete score;
      }

// applying many times must not add up
void TestHumanizer::again()
      {
      MasterScore* score = readScore(DIR + "swing.mscx");
      const QList<Played> before = play(score);
      HumanizerSettings s;
      s.trimAll = true;
      Humanizer h(4);
      for (int i = 0; i < 100; ++i) {
            score->startCmd();
            h.apply(notes(score), s);
            score->endCmd();
            }
      const QList<Played> after = play(score);
      for (int i = 0; i < before.size(); ++i) {
            QVERIFY(after[i].on >= before[i].on && after[i].on <= before[i].on + 24);
            QVERIFY(before[i].off - after[i].off <= 21);
            }
      delete score;
      }

void TestHumanizer::undoRedo()
      {
      MasterScore* score = readScore(DIR + "swing.mscx");
      const QList<Played> before = play(score);
      Humanizer h(5);
      score->startCmd();
      h.apply(notes(score), HumanizerSettings());
      score->endCmd();
      const QList<Played> after = play(score);
      QVERIFY(!(after == before));
      score->undoRedo(true, 0);
      QCOMPARE(play(score), before);
      for (Note* n : notes(score))
            QCOMPARE(int(n->chord()->playEventType()), int(PlayEventType::Auto));
      score->undoRedo(false, 0);
      QCOMPARE(play(score), after);
      delete score;
      }

// also without knowing the original, as after loading a file
void TestHumanizer::reset()
      {
      for (bool reloaded : { false, true }) {
            MasterScore* score = readScore(DIR + "swing.mscx");
            const QList<Played> before = play(score);
            Humanizer h(6);
            score->startCmd();
            h.apply(notes(score), HumanizerSettings());
            score->endCmd();
            const QList<Played> after = play(score);
            if (reloaded)
                  h.clear();
            score->startCmd();
            h.reset(notes(score), HumanizerSettings());
            score->endCmd();
            QCOMPARE(play(score), before);
            score->undoRedo(true, 0);
            QCOMPARE(play(score), after);
            delete score;
            }
      }

void TestHumanizer::resetPartOfChord()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      const QList<Played> before = play(score);
      Humanizer h(7);
      score->startCmd();
      h.apply(notes(score), HumanizerSettings());
      score->endCmd();
      const QList<Played> after = play(score);
      score->startCmd();
      h.reset({ notes(score)[1] }, HumanizerSettings());
      score->endCmd();
      const QList<Played> now = play(score);
      QCOMPARE(now[0], after[0]);
      QCOMPARE(now[1], before[1]);
      QCOMPARE(now[2], after[2]);
      delete score;
      }

void TestHumanizer::resetUserTiming()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      play(score);
      Note* note = notes(score)[4];
      score->startCmd();
      score->undo(new ChangeNoteEvent(note, &note->playEvents()[0], NoteEvent(0, 100, 600)));
      score->endCmd();
      const QList<Played> before = play(score);
      Humanizer h(8);
      for (int i = 0; i < 2; ++i) {
            score->startCmd();
            h.apply(notes(score), HumanizerSettings());
            score->endCmd();
            }
      QVERIFY(!(play(score) == before));
      score->startCmd();
      h.reset(notes(score), HumanizerSettings());
      score->endCmd();
      QCOMPARE(play(score), before);
      delete score;
      }

void TestHumanizer::shift()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      const QList<Note*> list = notes(score);
      Humanizer h(9);
      const HumanizerSettings s;
      score->startCmd();
      const int base = 49;
      const int v    = list[0]->customizeVelocity(base);
      h.shiftVelocity(list, s, 10);
      QCOMPARE(list[0]->customizeVelocity(base), v + 10);
      h.shiftVelocity(list, s, -10);
      QCOMPARE(list[0]->customizeVelocity(base), v);
      QCOMPARE(h.shiftVelocity(list, s, 126).atLimit, 12);
      score->endCmd();
      delete score;
      }

// repeated keys must not overlap
void TestHumanizer::early()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      HumanizerSettings s = only(false, true, false);
      s.allowEarly = true;
      s.maxShift   = 100;
      bool early   = false;
      for (unsigned seed = 0; seed < 200; ++seed) {
            Humanizer h(seed);
            score->startCmd();
            h.apply(notes(score), s);
            score->endCmd();
            const QList<Played> p = play(score);
            QList<Played> a;
            for (const Played& i : p) {
                  if (i.pitch == 69)
                        a.append(i);
                  early |= i.on % 240 > 120;
                  }
            QCOMPARE(a.size(), 2);
            QVERIFY(qMax(a[0].on, a[1].on) >= qMin(a[0].off, a[1].off));
            score->undoRedo(true, 0);
            }
      QVERIFY(early);
      delete score;
      }

// notes selected in a part: the score is what gets played, both must agree
void TestHumanizer::parts()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      score->startCmd();
      score->insertMeasure(ElementType::VBOX, score->first());    // parts need a title frame
      score->endCmd();
      Score* part = new Score(score);
      Excerpt* ex = new Excerpt(score);
      ex->setPartScore(part);
      ex->setParts({ score->parts().front() });
      ex->setTitle("Piano");
      Excerpt::createExcerpt(ex);
      score->excerpts().append(ex);
      score->setExcerptsChanged(true);

      const QList<Played> before = play(score);
      QList<Note*> list;
      for (Note* n : notes(score)) {
            QCOMPARE(n->linkList().size(), 2);
            for (ScoreElement* e : n->linkList()) {
                  if (e->score() == part)
                        list.append(toNote(e));
                  }
            }
      QCOMPARE(list.size(), 12);

      Humanizer h(10);
      part->doLayout();
      part->startCmd();
      QCOMPARE(h.apply(list + notes(score), HumanizerSettings()).timing, 12);     // each note once
      part->endCmd();
      const QList<Played> after = play(score);
      QVERIFY(!(after == before));
      for (Note* n : notes(score)) {
            for (ScoreElement* e : n->linkList()) {
                  QCOMPARE(toNote(e)->veloOffset(), n->veloOffset());
                  QCOMPARE(toNote(e)->playEvents()[0].ontime(), n->playEvents()[0].ontime());
                  QCOMPARE(toNote(e)->playEvents()[0].len(), n->playEvents()[0].len());
                  }
            }
      part->startCmd();
      h.reset(list, HumanizerSettings());
      part->endCmd();
      QCOMPARE(play(score), before);
      score->undoRedo(true, 0);
      QCOMPARE(play(score), after);
      score->undoRedo(true, 0);
      QCOMPARE(play(score), before);
      delete score;
      }

// Playing makes new automatic play events. Undone changes must still be
// redone in the note, not where its play event was before.
void TestHumanizer::redoAfterPlaying()
      {
      MasterScore* score = readScore(DIR + "humanizer.mscx");
      play(score);
      Note* note = notes(score)[4];
      score->startCmd();
      score->undo(new ChangeNoteEvent(note, &note->playEvents()[0], NoteEvent(0, 100, 600)));
      score->endCmd();
      const QList<Played> after = play(score);
      for (int i = 0; i < 3; ++i) {
            score->undoRedo(true, 0);
            QVERIFY(!(play(score) == after));
            score->undoRedo(false, 0);
            QCOMPARE(play(score), after);
            }
      delete score;
      }

QTEST_MAIN(TestHumanizer)
#include "tst_humanizer.moc"
