// SPDX-License-Identifier: MIT
#include "UserCommands.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeySequence>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "../MainWindow.hpp"
#include "../framework/Command.hpp"
#include "../framework/CommandRegistry.hpp"
#include "../framework/MacroRecorder.hpp"
#include "../framework/Selection.hpp"

namespace mitcad {
namespace {

QVector<UserCommand> g_commands;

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

QString replaceToken(const QString& text, const QJsonObject& selection, const QJsonObject& params) {
  if (text == QLatin1String("$selection")) {
    return QString::fromUtf8(QJsonDocument(selection).toJson(QJsonDocument::Compact));
  }
  if (text == QLatin1String("$selection.body")) {
    return selection.value(QStringLiteral("body")).toString();
  }
  if (text == QLatin1String("$selection.sketch")) {
    return selection.value(QStringLiteral("sketch")).toString();
  }
  if (text.startsWith(QLatin1String("$param."))) {
    const QString name = text.mid(7);
    const QJsonValue value = params.value(name);
    if (value.isString()) {
      return value.toString();
    }
    if (value.isDouble()) {
      return QString::number(value.toDouble());
    }
  }
  return text;
}

const UserCommand* findCommand(const QString& id) {
  for (const UserCommand& command : g_commands) {
    if (command.id == id) {
      return &command;
    }
  }
  return nullptr;
}

QJsonArray stepsFor(const UserCommand& command, const QJsonObject& selection, const QJsonObject& params) {
  QJsonArray steps;
  for (const QJsonValue& step : command.steps) {
    steps.append(substituteUserCommand(step, selection, params));
  }
  return steps;
}

bool askParams(MainWindow* window, const UserCommand& command, QJsonObject* params, bool* previewKept) {
  *previewKept = false;
  if (command.params.isEmpty()) {
    return true;
  }
  QDialog dialog(window);
  dialog.setWindowTitle(command.name);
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
  bool previewed = false;
  const auto preview = [&] {
    QJsonObject values;
    for (QLineEdit* edit : fields) {
      values.insert(edit->objectName(), edit->text());
    }
    if (previewed) {
      window->undoLastChange();
      previewed = false;
    }
    QJsonObject result;
    const QJsonObject commandJson{{QStringLiteral("cmd"), QStringLiteral("run_script")},
                                  {QStringLiteral("steps"), stepsFor(command, selectionJson(*window), values)},
                                  {QStringLiteral("label"), command.name}};
    if (window->runModelCommand(commandJson, &result)) {
      previewed = true;
    }
  };
  for (QLineEdit* edit : fields) {
    QObject::connect(edit, &QLineEdit::editingFinished, &dialog, preview);
  }
  preview();
  const int answer = dialog.exec();
  if (answer != QDialog::Accepted) {
    if (previewed) {
      window->undoLastChange();
    }
    return false;
  }
  for (QLineEdit* edit : fields) {
    params->insert(edit->objectName(), edit->text());
  }
  // The preview is the result only when it ran. Otherwise the caller runs the script.
  *previewKept = previewed;
  return true;
}

CommandDef commandDef(MainWindow* window, const UserCommand& command) {
  CommandDef def;
  def.id = command.id;
  def.name = command.name;
  def.icon = QStringLiteral("run-script");
  def.tooltip = QObject::tr("Runs the user command %1 on the current selection").arg(command.name);
  def.kind = CommandDef::Kind::Action;
  def.mode = CommandDef::Mode::Any;
  def.keywords = {QStringLiteral("user"), QStringLiteral("macro"), QStringLiteral("command")};
  if (!command.shortcut.isEmpty()) {
    def.shortcut = QKeySequence(command.shortcut);
  }
  const QString id = command.id;
  def.run = [window, id] { runUserCommand(window, id); };
  return def;
}

} // namespace

QJsonValue substituteUserCommand(const QJsonValue& value, const QJsonObject& selection,
                                 const QJsonObject& params) {
  if (value.isString()) {
    const QString text = value.toString();
    if (text == QLatin1String("$selection.faces")) {
      return selection.value(QStringLiteral("faces"));
    }
    if (text == QLatin1String("$selection.edges")) {
      return selection.value(QStringLiteral("edges"));
    }
    if (text == QLatin1String("$selection.bodies")) {
      return selection.value(QStringLiteral("bodies"));
    }
    if (text.startsWith(QLatin1String("$param."))) {
      const QJsonValue param = params.value(text.mid(7));
      if (!param.isUndefined()) {
        // A numeric default stays a number when the field holds one.
        bool ok = false;
        const double number = param.toString().toDouble(&ok);
        if (param.isString() && ok && !param.toString().isEmpty()) {
          return number;
        }
        return param;
      }
    }
    return replaceToken(text, selection, params);
  }
  if (value.isArray()) {
    QJsonArray out;
    for (const QJsonValue& item : value.toArray()) {
      out.append(substituteUserCommand(item, selection, params));
    }
    return out;
  }
  if (value.isObject()) {
    QJsonObject out;
    const QJsonObject object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it) {
      out.insert(it.key(), substituteUserCommand(it.value(), selection, params));
    }
    return out;
  }
  return value;
}

QString userCommandsPath() {
  const QString folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  QDir().mkpath(folder);
  return QDir(folder).filePath(QStringLiteral("user-commands.json"));
}

QVector<UserCommand> loadUserCommands(QString* error) {
  QVector<UserCommand> commands;
  QFile file(userCommandsPath());
  if (!file.exists()) {
    return commands;
  }
  if (!file.open(QIODevice::ReadOnly)) {
    if (error != nullptr) {
      *error = file.errorString();
    }
    return commands;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  const QJsonArray list = doc.object().value(QStringLiteral("commands")).toArray();
  for (const QJsonValue& item : list) {
    const QJsonObject object = item.toObject();
    UserCommand command;
    command.id = object.value(QStringLiteral("id")).toString();
    command.name = object.value(QStringLiteral("name")).toString();
    command.shortcut = object.value(QStringLiteral("shortcut")).toString();
    command.steps = object.value(QStringLiteral("steps")).toArray();
    command.params = object.value(QStringLiteral("params")).toArray();
    if (command.id.isEmpty() || command.name.isEmpty() || command.steps.isEmpty()) {
      continue;
    }
    if (!command.id.startsWith(QLatin1String("user."))) {
      command.id.prepend(QStringLiteral("user."));
    }
    commands.append(command);
  }
  return commands;
}

bool saveUserCommands(const QVector<UserCommand>& commands, QString* error) {
  QJsonArray list;
  for (const UserCommand& command : commands) {
    list.append(QJsonObject{{QStringLiteral("id"), command.id},
                            {QStringLiteral("name"), command.name},
                            {QStringLiteral("shortcut"), command.shortcut},
                            {QStringLiteral("steps"), command.steps},
                            {QStringLiteral("params"), command.params}});
  }
  QFile file(userCommandsPath());
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error != nullptr) {
      *error = file.errorString();
    }
    return false;
  }
  file.write(QJsonDocument(QJsonObject{{QStringLiteral("commands"), list}}).toJson());
  return true;
}

void registerUserCommands(MainWindow* window) {
  QString error;
  g_commands = loadUserCommands(&error);
  if (!error.isEmpty()) {
    window->showError(QObject::tr("User commands: %1").arg(error));
  }
  for (const UserCommand& command : g_commands) {
    window->commands()->add(commandDef(window, command));
  }
}

void installUserCommand(MainWindow* window, const UserCommand& command) {
  g_commands.append(command);
  window->commands()->add(commandDef(window, command));
  window->commands()->ensureAction(command.id);
}

void runUserCommand(MainWindow* window, const QString& id) {
  const UserCommand* command = findCommand(id);
  if (command == nullptr) {
    window->showError(QObject::tr("User command %1 is not saved.").arg(id));
    return;
  }
  QJsonObject params;
  for (const QJsonValue& item : command->params) {
    const QJsonObject param = item.toObject();
    params.insert(param.value(QStringLiteral("name")).toString(), param.value(QStringLiteral("default")));
  }
  bool previewKept = false;
  if (!askParams(window, *command, &params, &previewKept)) {
    return;
  }
  if (previewKept) {
    window->showHint(QObject::tr("Ran %1.").arg(command->name));
    return;
  }
  QJsonObject result;
  const QJsonObject commandJson{{QStringLiteral("cmd"), QStringLiteral("run_script")},
                                {QStringLiteral("steps"), stepsFor(*command, selectionJson(*window), params)},
                                {QStringLiteral("label"), command->name}};
  if (window->runModelCommand(commandJson, &result)) {
    window->showHint(QObject::tr("Ran %1: one undo step takes it back.").arg(command->name));
  }
}

void manageUserCommands(MainWindow* window) {
  QDialog dialog(window);
  dialog.setWindowTitle(QObject::tr("User Commands"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* list = new QListWidget(&dialog);
  for (const UserCommand& command : g_commands) {
    list->addItem(command.name + QStringLiteral("  (") + command.id + QLatin1Char(')'));
  }
  layout->addWidget(list);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(list, &QListWidget::itemActivated, &dialog, [&](QListWidgetItem* item) {
    const int row = list->row(item);
    if (row >= 0 && row < g_commands.size()) {
      dialog.accept();
      runUserCommand(window, g_commands.at(row).id);
    }
  });
  dialog.exec();
}

QJsonValue rewriteSelection(const QJsonValue& value, const QJsonObject& selection);

void saveUserCommandFromMacro(MainWindow* window) {
  bool ok = false;
  const QString name = QInputDialog::getText(window, QObject::tr("Save User Command"),
                                             QObject::tr("Name"), QLineEdit::Normal, QString(), &ok);
  if (!ok || name.trimmed().isEmpty()) {
    return;
  }
  const QString shortcut =
      QInputDialog::getText(window, QObject::tr("Save User Command"), QObject::tr("Shortcut (optional)"),
                            QLineEdit::Normal, QString(), &ok);
  if (!ok) {
    return;
  }
  QJsonArray steps;
  const MacroRecorder& macro = window->documentSession().macro();
  if (macro.count() > 0) {
    steps = macro.steps();
  } else {
    window->showHint(QObject::tr("Record a macro first, then save it as a user command."));
    return;
  }
  UserCommand command;
  command.name = name.trimmed();
  command.id = QStringLiteral("user.") + command.name.toLower().replace(QLatin1Char(' '), QLatin1Char('_'));
  command.shortcut = shortcut.trimmed();
  command.steps = rewriteSelection(steps, selectionJson(*window)).toArray();
  const QString paramName =
      QInputDialog::getText(window, QObject::tr("Save User Command"),
                            QObject::tr("Parameter name (optional; use $param.<name> in the steps)"),
                            QLineEdit::Normal, QString(), &ok);
  if (!ok) {
    return;
  }
  if (!paramName.trimmed().isEmpty()) {
    const QString fallback =
        QInputDialog::getText(window, QObject::tr("Save User Command"), QObject::tr("Parameter default"),
                              QLineEdit::Normal, QString(), &ok);
    if (!ok) {
      return;
    }
    command.params.append(QJsonObject{{QStringLiteral("name"), paramName.trimmed()},
                                      {QStringLiteral("label"), paramName.trimmed()},
                                      {QStringLiteral("default"), fallback}});
  }
  QString error;
  QVector<UserCommand> all = g_commands;
  all.append(command);
  if (!saveUserCommands(all, &error)) {
    window->showError(QObject::tr("User commands: %1").arg(error));
    return;
  }
  installUserCommand(window, command);
  fillUserCommandMenus(window);
  window->showHint(QObject::tr("Saved user command %1.").arg(command.name));
}

QJsonValue rewriteSelection(const QJsonValue& value, const QJsonObject& selection) {
  if (value.isString()) {
    const QString text = value.toString();
    if (!selection.value(QStringLiteral("body")).toString().isEmpty() &&
        text == selection.value(QStringLiteral("body")).toString()) {
      return QStringLiteral("$selection.body");
    }
    if (!selection.value(QStringLiteral("sketch")).toString().isEmpty() &&
        text == selection.value(QStringLiteral("sketch")).toString()) {
      return QStringLiteral("$selection.sketch");
    }
    return text;
  }
  if (value.isArray()) {
    const QJsonArray array = value.toArray();
    if (!array.isEmpty() && array == selection.value(QStringLiteral("faces")).toArray()) {
      return QStringLiteral("$selection.faces");
    }
    if (!array.isEmpty() && array == selection.value(QStringLiteral("edges")).toArray()) {
      return QStringLiteral("$selection.edges");
    }
    if (!array.isEmpty() && array == selection.value(QStringLiteral("bodies")).toArray()) {
      return QStringLiteral("$selection.bodies");
    }
    QJsonArray out;
    for (const QJsonValue& item : array) {
      out.append(rewriteSelection(item, selection));
    }
    return out;
  }
  if (value.isObject()) {
    QJsonObject out;
    const QJsonObject object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it) {
      out.insert(it.key(), rewriteSelection(it.value(), selection));
    }
    return out;
  }
  return value;
}

void fillUserCommandMenus(MainWindow* window) {
  if (window == nullptr || window->commands() == nullptr) {
    return;
  }
  QMenu* tools = window->findChild<QMenu*>(QStringLiteral("toolsMenu"));
  if (tools == nullptr) {
    return;
  }
  QMenu* macro = tools->findChild<QMenu*>(QStringLiteral("layoutMenu_MACRO"));
  if (macro == nullptr) {
    return;
  }
  const auto refill = [window, macro] {
    const QList<QAction*> existing = macro->actions();
    for (QAction* action : existing) {
      if (action->property("mitcadUserCommand").toBool()) {
        macro->removeAction(action);
      }
    }
    bool any = false;
    for (const UserCommand& command : g_commands) {
      QAction* action = window->commands()->action(command.id);
      if (action == nullptr) {
        continue;
      }
      if (!any) {
        QAction* separator = macro->addSeparator();
        separator->setProperty("mitcadUserCommand", true);
        any = true;
      }
      action->setProperty("mitcadUserCommand", true);
      macro->addAction(action);
    }
  };
  if (!macro->property("mitcadUserCommandMenu").toBool()) {
    macro->setProperty("mitcadUserCommandMenu", true);
    QObject::connect(macro, &QMenu::aboutToShow, window, refill);
  }
  refill();
}

} // namespace mitcad
