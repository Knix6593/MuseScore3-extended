//=============================================================================
//  MuseScore
//  Music Composition & Notation
//
//  Copyright (C) 2002-2012 Werner Schweer
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 2
//  as published by the Free Software Foundation and appearing in
//  the file LICENCE.GPL
//=============================================================================

#ifndef __SYNTHESIZER_H__
#define __SYNTHESIZER_H__

#include "libmscore/synthesizerstate.h"

#include <atomic>

class QObject;
class QWidget;

namespace Ms {

struct MidiPatch;
class PlayEvent;
class Synth;
class SynthesizerGui;

//---------------------------------------------------------
//   SoundFontInfo
//---------------------------------------------------------

struct SoundFontInfo {
      QString fileName;
      QString fontName;

      SoundFontInfo(QString _fileName) : fileName(_fileName), fontName(_fileName) {}
      SoundFontInfo(QString _fileName, QString _fontName) : fileName(_fileName), fontName(_fontName) {}
      };

//---------------------------------------------------------
//   Synthesizer
//---------------------------------------------------------

class Synthesizer {
      std::atomic<bool> _active;

   protected:
      float _sampleRate { 44100.0f };
      SynthesizerGui* _gui { nullptr };

   public:
      Synthesizer() : _active(false) { _gui = 0; }
      virtual ~Synthesizer() {}
      virtual void init(float sr)    { _sampleRate = sr; }
      float sampleRate() const       { return _sampleRate; }

      virtual const char* name() const = 0;

      virtual void setMasterTuning(double) {}
      virtual double masterTuning() const { return 440.0; }

      virtual bool loadSoundFonts(const QStringList&) = 0;
      virtual bool addSoundFont(const QString&)    { return false; }
      virtual bool removeSoundFont(const QString&) { return false; }

      virtual std::vector<SoundFontInfo> soundFontsInfo() const = 0;

      virtual void process(unsigned, float*, float*, float*) = 0;
      virtual void play(const PlayEvent&) = 0;
      virtual void setPlaybackState(bool /*playing*/, double /*tempo*/) {}

      // For synthesizers which host instruments (VST3). These have to be created
      // in the main thread, before a channel is played.
      virtual void setScore(QObject*, const SynthesizerGroup&) {}
      virtual bool prepareChannel(int /*channel*/, int /*bank*/, int /*program*/) { return true; }
      virtual void releaseChannel(int /*channel*/) {}
      virtual void setOffline(bool) {}
      virtual void warmUp() {}
      virtual bool hasEditor(int /*channel*/) const { return false; }
      virtual bool openEditor(int /*channel*/, QWidget*) { return false; }

      virtual const QList<MidiPatch*>& getPatchInfo() const = 0;

      // get/set synthesizer state
      // state() must be cheap, prepareState() may be expensive and updates
      // what state() returns
      virtual void prepareState() {}
      virtual SynthesizerGroup state() const = 0;
      virtual bool setState(const SynthesizerGroup&) = 0;
      virtual void setValue(int, double) {}
      virtual double value(int) const { return 0.0; }

      virtual void reset()            { _active = false; }
      bool active() const             { return _active; }
      void setActive(bool val = true) { _active = val;  }

      virtual void allSoundsOff(int /*channel*/) {}
      virtual void allNotesOff(int /*channel*/) {}

      virtual SynthesizerGui* gui()  { return _gui; }
      };

}
#endif

