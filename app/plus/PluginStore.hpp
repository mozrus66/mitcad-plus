// SPDX-License-Identifier: MIT
#pragma once

// MitCad Plus plugins: a folder or zip with plugin.json, installed under
// the per-user plugins folder. Commands are macro steps, the same shape as
// user commands. The optional FPV plugin sets "builtin": "fpv" and turns
// the helper commands on; those helpers are not registered otherwise.

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace mitcad {

struct PluginCommand {
  QString id;
  QString name;
  QString nameRu;
  QString tooltip;
  QString tooltipRu;
  QString shortcut;
  QString native;
  QJsonArray steps;
  QJsonArray params;
};

struct PluginRibbonGroup {
  QString key;
  QStringList commands;
};

struct PluginInfo {
  QString id;
  QString name;
  QString nameRu;
  QString version;
  QString author;
  QString description;
  QString descriptionRu;
  QString minAppVersion;
  QString builtin;
  QString folder;
  bool enabled = true;
  QString ribbonTab;
  QString ribbonTabName;
  QString ribbonTabNameRu;
  QVector<PluginRibbonGroup> ribbonGroups;
  QVector<PluginCommand> commands;
};

// %APPDATA%/MitCad Plus/plugins on Windows, or MITCAD_PLUGIN_DIR.
QString pluginsRoot();

QVector<PluginInfo> loadPlugins(QString* error);
bool pluginEnabled(const QString& builtin);

// Installs a plugin folder or a .zip. Returns the installed id.
bool installPlugin(const QString& source, QString* id, QString* error);
bool setPluginEnabled(const QString& id, bool enabled, QString* error);
bool uninstallPlugin(const QString& id, QString* error);

// Layout tabs contributed by enabled plugins, including the FPV tab.
QJsonArray pluginLayoutTabs();

} // namespace mitcad
