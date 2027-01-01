// SPDX-License-Identifier: MIT
#include "Plugins.hpp"

#include "MeshToSolid.hpp"
#include "PluginStore.hpp"
#include "UserCommands.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include "../MainWindow.hpp"
#include "../framework/Command.hpp"
#include "../framework/CommandRegistry.hpp"
#include "../framework/Language.hpp"
#include "../framework/Selection.hpp"

namespace mitcad {
namespace {

QString shown(const QString& english, const QString& russian) {
  if (interfaceLanguage() == QLatin1String("ru") && !russian.isEmpty()) {
    return russian;
  }
  return english;
}

QJsonObject selectionJson(const MainWindow& window) {
  QJsonArray faces;
  QJsonArray edges;
  QJsonArray bodies;
  QString sketch;
  QString body;
  for (const SelectionItem& item : window.selection()) {
    if (item.kind == SelectKind::Face) {
      faces.append(item.name);
      body = item.owner;
    } else if (item.kind == SelectKind::Edge) {
      edges.append(item.name);
      body = item.owner;
    } else if (item.kind == SelectKind::Body) {
      bodies.append(item.owner);
      body = item.owner;
    } else if (item.kind == SelectKind::Sketch || item.kind == SelectKind::SketchCurve) {
      sketch = item.owner;
    }
  }
  return QJsonObject{{QStringLiteral("body"), body},
                     {QStringLiteral("bodies"), bodies},
                     {QStringLiteral("faces"), faces},
                     {QStringLiteral("edges"), edges},
                     {QStringLiteral("sketch"), sketch}};
}

void runPluginCommand(MainWindow* window, const PluginCommand& command) {
  QJsonObject params;
  if (!command.params.isEmpty()) {
    QDialog dialog(window);
    dialog.setWindowTitle(shown(command.name, command.nameRu));
    auto* form = new QFormLayout(&dialog);
    QVector<QLineEdit*> fields;
    for (const QJsonValue& item : command.params) {
      const QJsonObject param = item.toObject();
      auto* edit = new QLineEdit(&dialog);
      const QJsonValue fallback = param.value(QStringLiteral("default"));
      edit->setText(fallback.isDouble() ? QString::number(fallback.toDouble()) : fallback.toString());
      edit->setObjectName(param.value(QStringLiteral("name")).toString());
      form->addRow(param.value(QStringLiteral("label")).toString(edit->objectName()), edit);
      fields.append(edit);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) {
      return;
    }
    for (QLineEdit* edit : fields) {
      params.insert(edit->objectName(), edit->text());
    }
  }
  QJsonArray steps;
  const QJsonObject selection = selectionJson(*window);
  for (const QJsonValue& step : command.steps) {
    steps.append(substituteUserCommand(step, selection, params));
  }
  QJsonObject result;
  const QString name = shown(command.name, command.nameRu);
  const QJsonObject commandJson{{QStringLiteral("cmd"), QStringLiteral("run_script")},
                                {QStringLiteral("steps"), steps},
                                {QStringLiteral("label"), name}};
  if (window->runModelCommand(commandJson, &result)) {
    window->showHint(QObject::tr("Ran %1: one undo step takes it back.").arg(name));
  }
}

} // namespace

void registerPluginCommands(MainWindow* window) {
  QString error;
  const QVector<PluginInfo> plugins = loadPlugins(&error);
  if (!error.isEmpty()) {
    window->showError(QObject::tr("Plugins: %1").arg(error));
  }
  for (const PluginInfo& plugin : plugins) {
    if (!plugin.enabled) {
      continue;
    }
    if (plugin.builtin == QLatin1String("mesh2solid")) {
      registerMeshToSolid(window);
    }
    for (const PluginCommand& command : plugin.commands) {
      if (command.native == QLatin1String("mesh_to_solid")) {
        continue;
      }
      CommandDef def;
      def.id = command.id;
      def.name = shown(command.name, command.nameRu);
      def.icon = QStringLiteral("run-script");
      def.tooltip = shown(command.tooltip.isEmpty() ? command.name : command.tooltip,
                          command.tooltipRu.isEmpty() ? command.nameRu : command.tooltipRu);
      def.kind = CommandDef::Kind::Action;
      def.mode = CommandDef::Mode::Any;
      def.keywords = {QStringLiteral("plugin"), plugin.id, plugin.name};
      if (!command.shortcut.isEmpty()) {
        def.shortcut = QKeySequence(command.shortcut);
      }
      const PluginCommand copy = command;
      def.run = [window, copy] { runPluginCommand(window, copy); };
      window->commands()->add(def);
    }
  }
}

void managePlugins(MainWindow* window) {
  QDialog dialog(window);
  dialog.setWindowTitle(QObject::tr("Plugins"));
  dialog.resize(520, 360);
  auto* layout = new QVBoxLayout(&dialog);
  auto* list = new QListWidget(&dialog);
  auto* detail = new QLabel(&dialog);
  detail->setWordWrap(true);
  layout->addWidget(list);
  layout->addWidget(detail);

  const auto reload = [&] {
    list->clear();
    QString error;
    for (const PluginInfo& plugin : loadPlugins(&error)) {
      const QString state = plugin.enabled ? QObject::tr("enabled") : QObject::tr("disabled");
      auto* item = new QListWidgetItem(
          QStringLiteral("%1 %2 (%3)").arg(shown(plugin.name, plugin.nameRu), plugin.version, state), list);
      item->setData(Qt::UserRole, plugin.id);
    }
    if (list->count() == 0) {
      detail->setText(QObject::tr("No plugins are installed. Install a plugin from a .zip or a folder."));
    }
  };
  reload();

  QObject::connect(list, &QListWidget::currentItemChanged, &dialog, [&](QListWidgetItem* item) {
    if (item == nullptr) {
      return;
    }
    QString error;
    for (const PluginInfo& plugin : loadPlugins(&error)) {
      if (plugin.id == item->data(Qt::UserRole).toString()) {
        detail->setText(QStringLiteral("%1\n%2\n%3")
                            .arg(plugin.author, shown(plugin.description, plugin.descriptionRu), plugin.folder));
      }
    }
  });

  auto* buttons = new QHBoxLayout();
  auto* installZip = new QPushButton(QObject::tr("Install from Zip…"), &dialog);
  auto* installFolder = new QPushButton(QObject::tr("Install from Folder…"), &dialog);
  auto* enable = new QPushButton(QObject::tr("Enable"), &dialog);
  auto* disable = new QPushButton(QObject::tr("Disable"), &dialog);
  auto* uninstall = new QPushButton(QObject::tr("Uninstall"), &dialog);
  buttons->addWidget(installZip);
  buttons->addWidget(installFolder);
  buttons->addWidget(enable);
  buttons->addWidget(disable);
  buttons->addWidget(uninstall);
  layout->addLayout(buttons);
  auto* close = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  layout->addWidget(close);
  QObject::connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

  const auto selectedId = [&]() -> QString {
    return list->currentItem() == nullptr ? QString() : list->currentItem()->data(Qt::UserRole).toString();
  };
  const auto noteRestart = [&] {
    QMessageBox::information(&dialog, QObject::tr("Plugins"),
                             QObject::tr("Restart MitCad Plus to apply the plugin change."));
  };
  QObject::connect(installZip, &QPushButton::clicked, &dialog, [&] {
    const QString path = QFileDialog::getOpenFileName(&dialog, QObject::tr("Install Plugin"), QString(),
                                                      QObject::tr("Plugin zip (*.zip)"));
    if (path.isEmpty()) {
      return;
    }
    QString id;
    QString error;
    if (!installPlugin(path, &id, &error)) {
      QMessageBox::warning(&dialog, QObject::tr("Plugins"), error);
      return;
    }
    reload();
    noteRestart();
  });
  QObject::connect(installFolder, &QPushButton::clicked, &dialog, [&] {
    const QString path = QFileDialog::getExistingDirectory(&dialog, QObject::tr("Install Plugin"));
    if (path.isEmpty()) {
      return;
    }
    QString id;
    QString error;
    if (!installPlugin(path, &id, &error)) {
      QMessageBox::warning(&dialog, QObject::tr("Plugins"), error);
      return;
    }
    reload();
    noteRestart();
  });
  QObject::connect(enable, &QPushButton::clicked, &dialog, [&] {
    const QString id = selectedId();
    if (id.isEmpty()) {
      return;
    }
    QString error;
    if (!setPluginEnabled(id, true, &error)) {
      QMessageBox::warning(&dialog, QObject::tr("Plugins"), error);
      return;
    }
    reload();
    noteRestart();
  });
  QObject::connect(disable, &QPushButton::clicked, &dialog, [&] {
    const QString id = selectedId();
    if (id.isEmpty()) {
      return;
    }
    QString error;
    if (!setPluginEnabled(id, false, &error)) {
      QMessageBox::warning(&dialog, QObject::tr("Plugins"), error);
      return;
    }
    reload();
    noteRestart();
  });
  QObject::connect(uninstall, &QPushButton::clicked, &dialog, [&] {
    const QString id = selectedId();
    if (id.isEmpty()) {
      return;
    }
    QString error;
    if (!uninstallPlugin(id, &error)) {
      QMessageBox::warning(&dialog, QObject::tr("Plugins"), error);
      return;
    }
    reload();
    noteRestart();
  });

  dialog.exec();
}

} // namespace mitcad
