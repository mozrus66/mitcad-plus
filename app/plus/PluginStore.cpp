// SPDX-License-Identifier: MIT
#include "PluginStore.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>

namespace mitcad {
namespace {

QString statePath() { return QDir(pluginsRoot()).filePath(QStringLiteral("plugins-state.json")); }

QStringList disabledIds() {
  QFile file(statePath());
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  const QJsonArray list = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("disabled")).toArray();
  QStringList ids;
  for (const QJsonValue& item : list) {
    ids.append(item.toString());
  }
  return ids;
}

bool writeDisabled(const QStringList& ids, QString* error) {
  QDir().mkpath(pluginsRoot());
  QFile file(statePath());
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error != nullptr) {
      *error = file.errorString();
    }
    return false;
  }
  QJsonArray list;
  for (const QString& id : ids) {
    list.append(id);
  }
  file.write(QJsonDocument(QJsonObject{{QStringLiteral("disabled"), list}}).toJson());
  return true;
}

bool safeId(const QString& id) {
  static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"));
  return pattern.match(id).hasMatch();
}

int versionPart(const QString& text, int index) {
  const QStringList parts = text.split(QLatin1Char('.'));
  if (index >= parts.size()) {
    return 0;
  }
  return parts.at(index).toInt();
}

bool versionAtLeast(const QString& have, const QString& need) {
  if (need.isEmpty()) {
    return true;
  }
  for (int i = 0; i < 3; ++i) {
    const int a = versionPart(have, i);
    const int b = versionPart(need, i);
    if (a != b) {
      return a > b;
    }
  }
  return true;
}

QString findManifest(const QString& folder) {
  const QString direct = QDir(folder).filePath(QStringLiteral("plugin.json"));
  if (QFileInfo::exists(direct)) {
    return direct;
  }
  const QFileInfoList children = QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
  if (children.size() == 1) {
    const QString nested = QDir(children.first().absoluteFilePath()).filePath(QStringLiteral("plugin.json"));
    if (QFileInfo::exists(nested)) {
      return nested;
    }
  }
  return {};
}

bool copyTree(const QString& from, const QString& to, QString* error) {
  QDir().mkpath(to);
  QDirIterator it(from, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  const QDir source(from);
  while (it.hasNext()) {
    it.next();
    const QString relative = source.relativeFilePath(it.filePath());
    if (relative.startsWith(QLatin1String(".."))) {
      if (error != nullptr) {
        *error = QStringLiteral("plugin path escapes its folder");
      }
      return false;
    }
    const QString target = QDir(to).filePath(relative);
    if (it.fileInfo().isDir()) {
      QDir().mkpath(target);
      continue;
    }
    QDir().mkpath(QFileInfo(target).absolutePath());
    QFile::remove(target);
    if (!QFile::copy(it.filePath(), target)) {
      if (error != nullptr) {
        *error = QStringLiteral("could not copy %1").arg(relative);
      }
      return false;
    }
  }
  return true;
}

bool extractZip(const QString& zip, const QString& dest, QString* error) {
  QProcess process;
  process.start(QStringLiteral("tar"), {QStringLiteral("-xf"), zip, QStringLiteral("-C"), dest});
  if (!process.waitForFinished(120000) || process.exitCode() != 0) {
    if (error != nullptr) {
      *error = QString::fromUtf8(process.readAllStandardError()).trimmed();
      if (error->isEmpty()) {
        *error = QStringLiteral("could not unpack %1").arg(zip);
      }
    }
    return false;
  }
  return true;
}

PluginInfo readManifest(const QString& manifestPath, QString* error) {
  PluginInfo plugin;
  QFile file(manifestPath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error != nullptr) {
      *error = file.errorString();
    }
    return plugin;
  }
  const QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
  plugin.folder = QFileInfo(manifestPath).absolutePath();
  plugin.id = object.value(QStringLiteral("id")).toString();
  plugin.name = object.value(QStringLiteral("name")).toString();
  plugin.nameRu = object.value(QStringLiteral("name_ru")).toString();
  plugin.version = object.value(QStringLiteral("version")).toString();
  plugin.author = object.value(QStringLiteral("author")).toString();
  plugin.description = object.value(QStringLiteral("description")).toString();
  plugin.descriptionRu = object.value(QStringLiteral("description_ru")).toString();
  plugin.minAppVersion = object.value(QStringLiteral("min_app_version")).toString();
  plugin.builtin = object.value(QStringLiteral("builtin")).toString();
  const QJsonObject ribbon = object.value(QStringLiteral("ribbon")).toObject();
  plugin.ribbonTab = ribbon.value(QStringLiteral("tab")).toString();
  plugin.ribbonTabName = ribbon.value(QStringLiteral("tab_name")).toString(plugin.name);
  plugin.ribbonTabNameRu = ribbon.value(QStringLiteral("tab_name_ru")).toString(plugin.nameRu);
  for (const QJsonValue& groupValue : ribbon.value(QStringLiteral("groups")).toArray()) {
    const QJsonObject groupObject = groupValue.toObject();
    PluginRibbonGroup group;
    group.key = groupObject.value(QStringLiteral("name")).toString();
    for (const QJsonValue& command : groupObject.value(QStringLiteral("commands")).toArray()) {
      group.commands.append(command.toString());
    }
    if (!group.key.isEmpty()) {
      plugin.ribbonGroups.append(group);
    }
  }
  for (const QJsonValue& commandValue : object.value(QStringLiteral("commands")).toArray()) {
    const QJsonObject commandObject = commandValue.toObject();
    PluginCommand command;
    command.id = commandObject.value(QStringLiteral("id")).toString();
    command.name = commandObject.value(QStringLiteral("name")).toString();
    command.nameRu = commandObject.value(QStringLiteral("name_ru")).toString();
    command.tooltip = commandObject.value(QStringLiteral("tooltip")).toString();
    command.tooltipRu = commandObject.value(QStringLiteral("tooltip_ru")).toString();
    command.shortcut = commandObject.value(QStringLiteral("shortcut")).toString();
    command.native = commandObject.value(QStringLiteral("native")).toString();
    command.steps = commandObject.value(QStringLiteral("steps")).toArray();
    command.params = commandObject.value(QStringLiteral("params")).toArray();
    if (!command.id.isEmpty() && !command.name.isEmpty() &&
        (!command.steps.isEmpty() || !command.native.isEmpty())) {
      plugin.commands.append(command);
    }
  }
  if (plugin.id.isEmpty() || plugin.name.isEmpty() || plugin.version.isEmpty()) {
    if (error != nullptr) {
      *error = QStringLiteral("plugin.json needs id, name and version");
    }
    plugin.id.clear();
  }
  return plugin;
}

} // namespace

QString pluginsRoot() {
  const QString override = qEnvironmentVariable("MITCAD_PLUGIN_DIR");
  if (!override.isEmpty()) {
    return override;
  }
#ifdef Q_OS_WIN
  const QString appData = qEnvironmentVariable("APPDATA");
  if (!appData.isEmpty()) {
    return QDir(appData).filePath(QStringLiteral("MitCad Plus/plugins"));
  }
#endif
  return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
      .filePath(QStringLiteral("MitCad Plus/plugins"));
}

QVector<PluginInfo> loadPlugins(QString* error) {
  QVector<PluginInfo> plugins;
  const QString root = pluginsRoot();
  QDir dir(root);
  if (!dir.exists()) {
    return plugins;
  }
  const QStringList disabled = disabledIds();
  const QFileInfoList folders = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo& folder : folders) {
    const QString manifest = QDir(folder.absoluteFilePath()).filePath(QStringLiteral("plugin.json"));
    if (!QFileInfo::exists(manifest)) {
      continue;
    }
    QString problem;
    PluginInfo plugin = readManifest(manifest, &problem);
    if (plugin.id.isEmpty()) {
      if (error != nullptr && error->isEmpty()) {
        *error = problem;
      }
      continue;
    }
    plugin.enabled = !disabled.contains(plugin.id);
    plugins.append(plugin);
  }
  return plugins;
}

bool pluginEnabled(const QString& builtin) {
  QString error;
  for (const PluginInfo& plugin : loadPlugins(&error)) {
    if (plugin.enabled && plugin.builtin == builtin) {
      return true;
    }
  }
  return false;
}

bool installPlugin(const QString& source, QString* id, QString* error) {
  QTemporaryDir temp;
  QString folder = source;
  if (QFileInfo(source).isFile()) {
    if (!temp.isValid() || !extractZip(source, temp.path(), error)) {
      return false;
    }
    folder = temp.path();
  }
  const QString manifest = findManifest(folder);
  if (manifest.isEmpty()) {
    if (error != nullptr) {
      *error = QStringLiteral("no plugin.json in %1").arg(source);
    }
    return false;
  }
  QString problem;
  const PluginInfo plugin = readManifest(manifest, &problem);
  if (plugin.id.isEmpty() || !safeId(plugin.id)) {
    if (error != nullptr) {
      *error = problem.isEmpty() ? QStringLiteral("plugin id is not usable") : problem;
    }
    return false;
  }
  const QString appVersion = QStringLiteral("0.99.0");
  if (!versionAtLeast(appVersion, plugin.minAppVersion)) {
    if (error != nullptr) {
      *error = QStringLiteral("%1 needs MitCad Plus %2").arg(plugin.name, plugin.minAppVersion);
    }
    return false;
  }
  const QString target = QDir(pluginsRoot()).filePath(plugin.id);
  if (QDir(target).exists()) {
    QDir(target).removeRecursively();
  }
  if (!copyTree(QFileInfo(manifest).absolutePath(), target, error)) {
    return false;
  }
  if (id != nullptr) {
    *id = plugin.id;
  }
  return true;
}

bool setPluginEnabled(const QString& id, bool enabled, QString* error) {
  QStringList disabled = disabledIds();
  disabled.removeAll(id);
  if (!enabled) {
    disabled.append(id);
  }
  return writeDisabled(disabled, error);
}

bool uninstallPlugin(const QString& id, QString* error) {
  if (!safeId(id)) {
    if (error != nullptr) {
      *error = QStringLiteral("plugin id is not usable");
    }
    return false;
  }
  const QString target = QDir(pluginsRoot()).filePath(id);
  if (QDir(target).exists() && !QDir(target).removeRecursively()) {
    if (error != nullptr) {
      *error = QStringLiteral("could not remove %1").arg(target);
    }
    return false;
  }
  QStringList disabled = disabledIds();
  disabled.removeAll(id);
  return writeDisabled(disabled, error);
}

QJsonArray pluginLayoutTabs() {
  QJsonArray tabs;
  QString error;
  for (const PluginInfo& plugin : loadPlugins(&error)) {
    if (!plugin.enabled) {
      continue;
    }
    if (plugin.builtin == QLatin1String("mesh2solid")) {
      const QJsonObject entry{{QStringLiteral("command"), QStringLiteral("plugin.mesh2solid.convert")},
                              {QStringLiteral("button"), true}};
      const QJsonObject group{{QStringLiteral("group"), QStringLiteral("CONVERT")},
                              {QStringLiteral("entries"), QJsonArray{entry}}};
      tabs.append(QJsonObject{{QStringLiteral("tab"), QStringLiteral("MESH2SOLID")},
                              {QStringLiteral("groups"), QJsonArray{group}}});
      continue;
    }
    if (plugin.builtin == QLatin1String("fpv")) {
      tabs.append(QJsonObject{
          {QStringLiteral("tab"), QStringLiteral("FPV")},
          {QStringLiteral("groups"),
           QJsonArray{
               QJsonObject{{QStringLiteral("group"), QStringLiteral("MOUNTS")},
                           {QStringLiteral("entries"),
                            QJsonArray{QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.mount")},
                                                   {QStringLiteral("button"), true}},
                                       QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.copy_align")},
                                                   {QStringLiteral("button"), true}},
                                       QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.clearance")},
                                                   {QStringLiteral("button"), true}}}}},
               QJsonObject{{QStringLiteral("group"), QStringLiteral("FRAME")},
                           {QStringLiteral("entries"),
                            QJsonArray{QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.face_edit")},
                                                   {QStringLiteral("button"), true}},
                                       QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.symmetric")},
                                                   {QStringLiteral("button"), true}},
                                       QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.dressup")},
                                                   {QStringLiteral("button"), true}},
                                       QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.pad")},
                                                   {QStringLiteral("button"), true}},
                                       QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.channel")},
                                                   {QStringLiteral("button"), true}},
                                       QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.fairing")},
                                                   {QStringLiteral("button"), true}}}}},
               QJsonObject{{QStringLiteral("group"), QStringLiteral("PRINT PREP")},
                           {QStringLiteral("entries"),
                            QJsonArray{QJsonObject{{QStringLiteral("command"), QStringLiteral("fpv.print")},
                                                   {QStringLiteral("button"), true}}}}}}}}});
      continue;
    }
    if (plugin.ribbonTab.isEmpty() || plugin.ribbonGroups.isEmpty()) {
      continue;
    }
    QJsonArray groups;
    for (const PluginRibbonGroup& group : plugin.ribbonGroups) {
      QJsonArray entries;
      for (const QString& command : group.commands) {
        entries.append(QJsonObject{{QStringLiteral("command"), command}, {QStringLiteral("button"), true}});
      }
      groups.append(QJsonObject{{QStringLiteral("group"), group.key}, {QStringLiteral("entries"), entries}});
    }
    tabs.append(QJsonObject{{QStringLiteral("tab"), plugin.ribbonTab}, {QStringLiteral("groups"), groups}});
  }
  return tabs;
}

} // namespace mitcad
