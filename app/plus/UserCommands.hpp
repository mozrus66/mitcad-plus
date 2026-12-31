// SPDX-License-Identifier: MIT
#pragma once

// User commands (MitCad Plus): named scripts that appear in Command Search
// and the menus, take a shortcut, run on the current selection and can ask
// for parameters with a preview.

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

namespace mitcad {

class MainWindow;

struct UserCommand {
  QString id;
  QString name;
  QString shortcut;
  QJsonArray steps;
  // Each parameter: name, label, default.
  QJsonArray params;
};

// Replaces "$selection", "$selection.body", "$selection.faces",
// "$selection.edges", "$selection.sketch" and "$param.<name>" in strings.
QJsonValue substituteUserCommand(const QJsonValue& value, const QJsonObject& selection,
                                 const QJsonObject& params);

QString userCommandsPath();
QVector<UserCommand> loadUserCommands(QString* error);
bool saveUserCommands(const QVector<UserCommand>& commands, QString* error);

// Registers the saved commands. Called before the window creates actions.
void registerUserCommands(MainWindow* window);
// Adds one command saved after the window is up, with its action and key.
void installUserCommand(MainWindow* window, const UserCommand& command);
void runUserCommand(MainWindow* window, const QString& id);
void manageUserCommands(MainWindow* window);
void saveUserCommandFromMacro(MainWindow* window);
// Puts the saved user commands on Tools › Macro, and again when that menu opens.
void fillUserCommandMenus(MainWindow* window);

} // namespace mitcad
