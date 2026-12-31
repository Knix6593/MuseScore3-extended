//=============================================================================
//  MuseScore
//  VST3 instrument synthesizer
//=============================================================================

#include "vst3synth.h"

#include <algorithm>
#include <set>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QSettings>
#include <QThread>

#include "audio/midi/event.h"
#include "vst3gui.h"

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"

namespace Ms {

using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace VST3::Hosting;

namespace {

QString normalizedPath(const QString& path)
      {
      const QFileInfo info(path);
      QString result = info.canonicalFilePath();
      if (result.isEmpty())
            result = info.absoluteFilePath();
      return QDir::cleanPath(result);
      }

int stablePatchId(const QString& path, const QString& classId)
      {
      QByteArray key = (QDir::toNativeSeparators(path).toLower() + QLatin1Char('|') + classId.toLower()).toUtf8();
      const QByteArray hash = QCryptographicHash::hash(key, QCryptographicHash::Sha1);
      return ((static_cast<unsigned char>(hash[0]) << 16)
              | (static_cast<unsigned char>(hash[1]) << 8)
              | static_cast<unsigned char>(hash[2])) & 0x1fffff;
      }

bool isInstrument(const ClassInfo& classInfo)
      {
      if (classInfo.category() != kVstAudioEffectClass)
            return false;
      return classInfo.subCategoriesString().find("Instrument") != std::string::npos;
      }

// Date of the plug-in, for a bundle the newest of its files
qint64 modificationTime(const QString& path)
      {
      const QFileInfo info(path);
      qint64 time = info.lastModified().toMSecsSinceEpoch();
      if (info.isDir()) {
            QDirIterator it(path + "/Contents", QDir::Files, QDirIterator::Subdirectories);
            for (int i = 0; it.hasNext() && i < 200; ++i) {
                  it.next();
                  time = std::max(time, it.fileInfo().lastModified().toMSecsSinceEpoch());
                  }
            }
      return time;
      }

const char* const SCAN_CACHE   = "VST3Host/scan";
const char* const SCAN_CURRENT = "VST3Host/scanning";

// The plug-ins keep a pointer to the host. It must outlive every synthesizer,
// since audio export creates and deletes one of its own.
void initHost()
      {
      static HostApplication* host = nullptr;
      if (!host) {
            host = new HostApplication;
            PluginContextFactory::instance().setPluginContext(host);
            }
      }

} // namespace

Vst3Synth::Vst3Synth()
      {
      initHost();
      _stateCache.setName(name());
      loadCustomDirectories();
      loadScan(false);
      }

Vst3Synth::~Vst3Synth()
      {
      for (int channel = 0; channel < CHANNEL_COUNT; ++channel)
            std::atomic_store(&_instances[channel], std::shared_ptr<Vst3Plugin>());
      qDeleteAll(_patches);
      _patches.clear();
      }

void Vst3Synth::init(float sampleRate)
      {
      if (_sampleRate != sampleRate) {
            for (int channel = 0; channel < CHANNEL_COUNT; ++channel)
                  retire(channel);
            }
      Synthesizer::init(sampleRate);
      }

QStringList Vst3Synth::pluginPaths() const
      {
      QStringList paths;
      for (const std::string& path : Module::getModulePaths())
            paths.append(QString::fromStdString(path));

      for (const QString& customPath : _customDirectories) {
            QFileInfo customInfo(customPath);
            if (customInfo.suffix().compare("vst3", Qt::CaseInsensitive) == 0) {
                  paths.append(customInfo.absoluteFilePath());
                  continue;
                  }
            QDirIterator it(customPath, QStringList() << "*.vst3",
                            QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                            QDirIterator::Subdirectories);
            while (it.hasNext())
                  paths.append(it.next());
            }

      for (QString& path : paths)
            path = normalizedPath(path);
      paths.removeAll(QString());
      paths.removeDuplicates();
      std::sort(paths.begin(), paths.end(), [](const QString& left, const QString& right) {
            return left.compare(right, Qt::CaseInsensitive) < 0;
            });
      return paths;
      }

bool Vst3Synth::rescanPlugins()
      {
      loadScan(true);
      return !_descriptors.isEmpty();
      }

//---------------------------------------------------------
//   loadScan
//    Looking into a plug-in means running its code, which can
//    take long or even crash. So this is done only when the
//    user asks for it, and only for new and changed files. The
//    result is remembered.
//---------------------------------------------------------

void Vst3Synth::loadScan(bool scan)
      {
      QSettings settings;
      const QJsonObject before = QJsonDocument::fromJson(settings.value(SCAN_CACHE).toByteArray()).object();
      QJsonObject known        = before;

      // Still set if MuseScore crashed while looking into this file
      const QString crashed = settings.value(SCAN_CURRENT).toString();
      if (!crashed.isEmpty()) {
            QJsonObject entry;
            entry["time"]    = double(modificationTime(crashed));
            entry["error"]   = QString("skipped, because it crashed the last scan");
            entry["crashed"] = true;
            known[crashed]   = entry;
            settings.remove(SCAN_CURRENT);
            }

      if (scan) {
            const QJsonObject old = known;
            known                 = QJsonObject();
            for (const QString& path : pluginPaths()) {
                  const double time       = double(modificationTime(path));
                  const QJsonObject entry = old[path].toObject();
                  if (!entry.isEmpty() && entry["time"].toDouble() == time
                      && (!entry.contains("error") || entry["crashed"].toBool())) {
                        known[path] = entry;
                        continue;
                        }

                  settings.setValue(SCAN_CURRENT, path);
                  settings.sync();
                  std::string error;
                  QJsonObject result;
                  QJsonArray classes;
                  result["time"] = time;
                  try {
                        Module::Ptr module = Module::create(path.toStdString(), error);
                        if (module) {
                              for (const ClassInfo& classInfo : module->getFactory().classInfos()) {
                                    if (!isInstrument(classInfo))
                                          continue;
                                    QString vendor = QString::fromStdString(classInfo.vendor());
                                    if (vendor.isEmpty())
                                          vendor = QString::fromStdString(module->getFactory().info().vendor());
                                    QJsonObject c;
                                    c["id"]     = QString::fromStdString(classInfo.ID().toString());
                                    c["name"]   = QString::fromStdString(classInfo.name());
                                    c["vendor"] = vendor;
                                    classes.append(c);
                                    }
                              }
                        else if (error.empty())
                              error = "cannot be loaded";
                        }
                  catch (const std::exception& exception) {
                        error = exception.what();
                        }
                  catch (...) {
                        error = "unknown exception";
                        }
                  result["classes"] = classes;
                  if (!error.empty() && classes.isEmpty())
                        result["error"] = QString::fromStdString(error);
                  known[path] = result;
                  }
            settings.remove(SCAN_CURRENT);
            }
      if (scan || known != before)
            settings.setValue(SCAN_CACHE, QJsonDocument(known).toJson(QJsonDocument::Compact));

      QList<Vst3PluginDescriptor> descriptors;
      QStringList errors;
      for (auto it = known.constBegin(); it != known.constEnd(); ++it) {
            const QJsonObject entry = it.value().toObject();
            if (!QFileInfo::exists(it.key()))
                  continue;
            if (entry.contains("error"))
                  errors.append(QString("%1: %2").arg(QDir::toNativeSeparators(it.key()), entry["error"].toString()));
            for (const QJsonValue& v : entry["classes"].toArray()) {
                  Vst3PluginDescriptor descriptor;
                  descriptor.path    = it.key();
                  descriptor.classId = v.toObject()["id"].toString();
                  descriptor.name    = v.toObject()["name"].toString();
                  descriptor.vendor  = v.toObject()["vendor"].toString();
                  descriptors.append(descriptor);
                  }
            }
      _scanned = scan || settings.contains(SCAN_CACHE);

      std::sort(descriptors.begin(), descriptors.end(), [](const Vst3PluginDescriptor& left,
                                                            const Vst3PluginDescriptor& right) {
            const int vendorCompare = left.vendor.compare(right.vendor, Qt::CaseInsensitive);
            if (vendorCompare != 0)
                  return vendorCompare < 0;
            const int nameCompare = left.name.compare(right.name, Qt::CaseInsensitive);
            if (nameCompare != 0)
                  return nameCompare < 0;
            return left.classId < right.classId;
            });

      std::set<int> usedPatchIds;
      for (Vst3PluginDescriptor& descriptor : descriptors) {
            int patchId = stablePatchId(descriptor.path, descriptor.classId);
            while (usedPatchIds.count(patchId))
                  patchId = (patchId + 1) & 0x1fffff;
            usedPatchIds.insert(patchId);
            descriptor.bank = patchId >> 7;
            descriptor.program = patchId & 0x7f;
            }

      {
      QMutexLocker locker(&_metadataMutex);
      _descriptors = descriptors;
      _scanErrors = errors;
      rebuildPatchList();
      }
      }

void Vst3Synth::rebuildPatchList()
      {
      qDeleteAll(_patches);
      _patches.clear();
      int sfid = 10000;
      for (const Vst3PluginDescriptor& descriptor : _descriptors) {
            auto* patch = new MidiPatch;
            patch->drum = false;
            patch->synti = name();
            patch->bank = descriptor.bank;
            patch->prog = descriptor.program;
            patch->sfid = sfid++;
            patch->name = descriptor.displayName();
            _patches.append(patch);
            }
      }

const Vst3PluginDescriptor* Vst3Synth::descriptorForPatch(int bank, int program) const
      {
      for (const Vst3PluginDescriptor& descriptor : _descriptors) {
            if (descriptor.bank == bank && descriptor.program == program)
                  return &descriptor;
            }
      return nullptr;
      }

//---------------------------------------------------------
//   retire
//    Take an instrument out of use. The audio thread may just
//    be working with it, and must not be the one to delete it.
//---------------------------------------------------------

void Vst3Synth::retire(int channel)
      {
      std::shared_ptr<Vst3Plugin> old = std::atomic_exchange(&_instances[channel], std::shared_ptr<Vst3Plugin>());
      if (old)
            _retired.append(old);
      deleteRetired();
      }

void Vst3Synth::deleteRetired()
      {
      for (int i = _retired.size() - 1; i >= 0; --i) {
            if (_retired[i].use_count() == 1)
                  _retired.removeAt(i);
            }
      }

//---------------------------------------------------------
//   findSaved
//---------------------------------------------------------

const Vst3Synth::SavedInstance* Vst3Synth::findSaved(int channel, const Vst3PluginDescriptor& d) const
      {
      for (const QMap<int, SavedInstance>* saved : { &_scoreInstances, &_defaultInstances }) {
            auto it = saved->constFind(channel);
            if (it != saved->constEnd() && it->classId == d.classId)
                  return &*it;
            }
      // a new score gets the same sound as the default settings
      for (const SavedInstance& i : _defaultInstances) {
            if (i.classId == d.classId)
                  return &i;
            }
      return nullptr;
      }

//---------------------------------------------------------
//   setScore
//    The instruments belong to a score. Called before
//    prepareChannel() with the settings stored in the score.
//---------------------------------------------------------

void Vst3Synth::setScore(QObject* score, const SynthesizerGroup& group)
      {
      deleteRetired();
      if (score == _score && score)
            return;

      for (int i = _otherScores.size() - 1; i >= 0; --i) {
            if (!_otherScores[i].score)         // closed
                  _otherScores.removeAt(i);
            }
      if (_score) {
            ScoreInstances s;
            s.score     = _score;
            s.instances = parseInstances(captureInstances());
            _otherScores.append(s);
            }
      for (int channel = 0; channel < CHANNEL_COUNT; ++channel)
            retire(channel);

      _score          = score;
      _scoreInstances = parseInstances(group);
      for (int i = 0; i < _otherScores.size(); ++i) {
            if (_otherScores[i].score == score) {
                  if (!_otherScores[i].instances.isEmpty())
                        _scoreInstances = _otherScores[i].instances;
                  _otherScores.removeAt(i);
                  break;
                  }
            }
      }

//---------------------------------------------------------
//   prepareChannel
//---------------------------------------------------------

bool Vst3Synth::prepareChannel(int channel, int bank, int program)
      {
      if (channel < 0 || channel >= CHANNEL_COUNT)
            return false;

      Vst3PluginDescriptor descriptor;
      bool found = false;
      if (const Vst3PluginDescriptor* d = descriptorForPatch(bank, program)) {
            descriptor = *d;
            found      = true;
            }
      else {
            // not scanned, but the settings know where it is
            for (const QMap<int, SavedInstance>* saved : { &_scoreInstances, &_defaultInstances }) {
                  for (const SavedInstance& i : *saved) {
                        if (!found && i.bank == bank && i.program == program && QFileInfo::exists(i.path)) {
                              descriptor.path    = i.path;
                              descriptor.classId = i.classId;
                              descriptor.name    = QFileInfo(i.path).completeBaseName();
                              descriptor.bank    = bank;
                              descriptor.program = program;
                              found              = true;
                              }
                        }
                  }
            }
      if (!found) {
            retire(channel);
            return false;
            }

      std::shared_ptr<Vst3Plugin> current = std::atomic_load(&_instances[channel]);
      if (current && current->descriptor().path == descriptor.path
          && current->descriptor().classId == descriptor.classId) {
            setActive(true);        // reset() turns it off
            return true;
            }

      const SavedInstance* saved = findSaved(channel, descriptor);
      auto plugin                = std::make_shared<Vst3Plugin>(descriptor);
      if (!plugin->initialize(_sampleRate, saved ? &saved->state : nullptr, _offline)) {
            qWarning() << "Unable to prepare VST3 instrument" << descriptor.displayName();
            return false;
            }

      retire(channel);
      std::atomic_store(&_instances[channel], plugin);
      setActive(true);
      return true;
      }

void Vst3Synth::releaseChannel(int channel)
      {
      if (channel >= 0 && channel < CHANNEL_COUNT && std::atomic_load(&_instances[channel]))
            retire(channel);
      }

//---------------------------------------------------------
//   warmUp
//    Samplers load their sounds in the background. Give them
//    the time to do so before an export starts.
//---------------------------------------------------------

void Vst3Synth::warmUp()
      {
      bool any = false;
      for (int channel = 0; channel < CHANNEL_COUNT; ++channel)
            any |= bool(std::atomic_load(&_instances[channel]));
      if (!any)
            return;
      std::vector<float> buffer(512 * 2);
      for (int i = 0; i < 60; ++i) {
            process(512, buffer.data(), nullptr, nullptr);
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            QThread::msleep(25);
            }
      allSoundsOff(-1);
      }

void Vst3Synth::process(unsigned frames, float* output, float*, float*)
      {
      for (int channel = 0; channel < CHANNEL_COUNT; ++channel) {
            std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[channel]);
            if (plugin)
                  plugin->process(frames, output);
            }
      }

void Vst3Synth::play(const PlayEvent& event)
      {
      const int channel = event.channel();
      if (channel < 0 || channel >= CHANNEL_COUNT)
            return;
      std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[channel]);
      if (plugin)
            plugin->handleEvent(event);
      }

void Vst3Synth::setPlaybackState(bool playing, double tempo)
      {
      for (int channel = 0; channel < CHANNEL_COUNT; ++channel) {
            std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[channel]);
            if (plugin)
                  plugin->setPlaybackState(playing, tempo);
            }
      }

bool Vst3Synth::hasEditor(int channel) const
      {
      if (channel < 0 || channel >= CHANNEL_COUNT)
            return false;
      std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[channel]);
      return plugin && plugin->hasEditor();
      }

bool Vst3Synth::openEditor(int channel, QWidget* parent)
      {
      if (channel < 0 || channel >= CHANNEL_COUNT)
            return false;
      std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[channel]);
      return plugin && plugin->openEditor(parent);
      }

void Vst3Synth::allNotesOff(int channel)
      {
      if (channel == -1) {
            for (int currentChannel = 0; currentChannel < CHANNEL_COUNT; ++currentChannel) {
                  std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[currentChannel]);
                  if (plugin)
                        plugin->allNotesOff();
                  }
            return;
            }

      if (channel < 0 || channel >= CHANNEL_COUNT)
            return;
      std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[channel]);
      if (plugin)
            plugin->allNotesOff();
      }

void Vst3Synth::allSoundsOff(int channel)
      {
      allNotesOff(channel);
      if (_offline && channel == -1) {
            // Export renders the score twice, the second pass must not start
            // with the end of the first one
            for (int i = 0; i < CHANNEL_COUNT; ++i) {
                  std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[i]);
                  if (plugin)
                        plugin->flush();
                  }
            }
      }

void Vst3Synth::reset()
      {
      for (int channel = 0; channel < CHANNEL_COUNT; ++channel)
            allNotesOff(channel);
      Synthesizer::reset();
      }

void Vst3Synth::loadCustomDirectories()
      {
      QSettings settings;
      _customDirectories = settings.value("VST3Host/directories").toStringList();
      for (QString& directory : _customDirectories)
            directory = normalizedPath(directory);
      _customDirectories.removeAll(QString());
      _customDirectories.removeDuplicates();
      }

void Vst3Synth::saveCustomDirectories() const
      {
      QSettings settings;
      settings.setValue("VST3Host/directories", _customDirectories);
      }

bool Vst3Synth::loadSoundFonts(const QStringList& paths)
      {
      _customDirectories.clear();
      for (const QString& path : paths) {
            const QString normalized = normalizedPath(path);
            if (!normalized.isEmpty())
                  _customDirectories.append(normalized);
            }
      _customDirectories.removeDuplicates();
      saveCustomDirectories();
      return rescanPlugins();
      }

bool Vst3Synth::addSoundFont(const QString& path)
      {
      return addCustomDirectory(path);
      }

bool Vst3Synth::removeSoundFont(const QString& path)
      {
      return removeCustomDirectory(path);
      }

std::vector<SoundFontInfo> Vst3Synth::soundFontsInfo() const
      {
      std::vector<SoundFontInfo> result;
      QMutexLocker locker(&_metadataMutex);
      result.reserve(_descriptors.size());
      for (const Vst3PluginDescriptor& descriptor : _descriptors)
            result.emplace_back(descriptor.path, descriptor.displayName());
      return result;
      }

bool Vst3Synth::addCustomDirectory(const QString& path)
      {
      const QString normalized = normalizedPath(path);
      if (normalized.isEmpty() || !QFileInfo(normalized).exists())
            return false;
      if (!_customDirectories.contains(normalized, Qt::CaseInsensitive))
            _customDirectories.append(normalized);
      saveCustomDirectories();
      rescanPlugins();
      return true;
      }

bool Vst3Synth::removeCustomDirectory(const QString& path)
      {
      const QString normalized = normalizedPath(path);
      for (int index = 0; index < _customDirectories.size(); ++index) {
            if (_customDirectories[index].compare(normalized, Qt::CaseInsensitive) == 0) {
                  _customDirectories.removeAt(index);
                  saveCustomDirectories();
                  rescanPlugins();
                  return true;
                  }
            }
      return false;
      }

QStringList Vst3Synth::customDirectories() const
      {
      return _customDirectories;
      }

QList<Vst3PluginDescriptor> Vst3Synth::descriptors() const
      {
      QMutexLocker locker(&_metadataMutex);
      return _descriptors;
      }

QStringList Vst3Synth::scanErrors() const
      {
      QMutexLocker locker(&_metadataMutex);
      return _scanErrors;
      }

int Vst3Synth::activeChannel(int bank, int program) const
      {
      for (int channel = 0; channel < CHANNEL_COUNT; ++channel) {
            std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[channel]);
            if (plugin && plugin->descriptor().bank == bank
                && plugin->descriptor().program == program)
                  return channel;
            }
      return -1;
      }

SynthesizerGroup Vst3Synth::captureInstances() const
      {
      SynthesizerGroup group;
      group.setName(name());
      for (int channel = 0; channel < CHANNEL_COUNT; ++channel) {
            std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[channel]);
            if (!plugin)
                  continue;

            const Vst3PluginState pluginState = plugin->captureState();
            QJsonObject object;
            object["channel"]    = channel;
            object["bank"]       = plugin->descriptor().bank;
            object["program"]    = plugin->descriptor().program;
            object["path"]       = plugin->descriptor().path;
            object["classId"]    = plugin->descriptor().classId;
            object["component"]  = QString::fromLatin1(pluginState.component.toBase64());
            object["controller"] = QString::fromLatin1(pluginState.controller.toBase64());
            group.push_back(IdValue(1, QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact))));
            }
      return group;
      }

void Vst3Synth::prepareState()
      {
      _stateCache = captureInstances();
      }

SynthesizerGroup Vst3Synth::state() const
      {
      return _stateCache;
      }

QMap<int, Vst3Synth::SavedInstance> Vst3Synth::parseInstances(const SynthesizerGroup& group)
      {
      QMap<int, SavedInstance> instances;
      for (const IdValue& value : group) {
            if (value.id != 1)
                  continue;
            const QJsonObject object = QJsonDocument::fromJson(value.data.toUtf8()).object();
            const int channel        = object["channel"].toInt(-1);
            if (channel < 0 || channel >= CHANNEL_COUNT)
                  continue;
            SavedInstance saved;
            saved.bank             = object["bank"].toInt();
            saved.program          = object["program"].toInt();
            saved.path             = object["path"].toString();
            saved.classId          = object["classId"].toString();
            saved.state.component  = QByteArray::fromBase64(object["component"].toString().toLatin1());
            saved.state.controller = QByteArray::fromBase64(object["controller"].toString().toLatin1());
            instances[channel]     = saved;
            }
      return instances;
      }

bool Vst3Synth::setState(const SynthesizerGroup& group)
      {
      _defaultInstances = parseInstances(group);
      _stateCache       = group;
      _stateCache.setName(name());

      // the user loads other settings while the instruments are in use
      for (auto it = _defaultInstances.constBegin(); it != _defaultInstances.constEnd(); ++it) {
            std::shared_ptr<Vst3Plugin> plugin = std::atomic_load(&_instances[it.key()]);
            if (plugin && plugin->descriptor().classId == it->classId)
                  plugin->applyState(it->state);
            }
      return true;
      }

SynthesizerGui* Vst3Synth::gui()
      {
      if (!_gui)
            _gui = new Vst3Gui(this);
      return _gui;
      }

Synthesizer* createVst3Synth()
      {
      return new Vst3Synth;
      }

} // namespace Ms
