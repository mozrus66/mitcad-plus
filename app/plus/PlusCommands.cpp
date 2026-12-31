// SPDX-License-Identifier: MIT
// MitCad Plus commands: the transform gizmo, quick sketch on a face, the
// knife, cleanup of imported bodies, SVG export of a sketch, and user
// commands saved from macros.
#include "../MainWindow.hpp"

#include <QFileDialog>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequence>

#include "../framework/Command.hpp"
#include "../framework/CommandRegistry.hpp"
#include "../framework/Dialogs.hpp"
#include "../framework/DocumentSession.hpp"
#include "../framework/Selection.hpp"
#include "FpvCommands.hpp"
#include "TransformGizmo.hpp"
#include "UserCommands.hpp"

namespace mitcad {
namespace {

CommandDef actionDef(const char* id, const QString& name, const char* icon, const QString& tooltip,
                     std::function<void()> run) {
  CommandDef def;
  def.id = QString::fromUtf8(id);
  def.name = name;
  def.icon = QString::fromLatin1(icon);
  def.tooltip = tooltip;
  def.kind = CommandDef::Kind::Action;
  def.mode = CommandDef::Mode::Model;
  def.run = std::move(run);
  return def;
}

QString selectedBody(const MainWindow& window) {
  for (const SelectionItem& item : window.selection()) {
    if (item.kind == SelectKind::Body || item.kind == SelectKind::Face || item.kind == SelectKind::Edge) {
      return item.owner;
    }
  }
  return {};
}

QString selectedSketch(const MainWindow& window) {
  for (const SelectionItem& item : window.selection()) {
    if (item.kind == SelectKind::Sketch || item.kind == SelectKind::SketchCurve ||
        item.kind == SelectKind::Profile) {
      return item.owner;
    }
  }
  return {};
}

} // namespace

void MainWindow::registerPlusCommands() {
  m_gizmo = new TransformGizmo(this, m_viewer);

  CommandDef gizmo = actionDef("solid.transform_gizmo", tr("Transform Gizmo"), "move",
                               tr("Shows move, rotate and scale handles on the selection"),
                               [this] { refreshTransformGizmo(); });
  gizmo.keywords = {QStringLiteral("gizmo"), QStringLiteral("move"), QStringLiteral("rotate"),
                    QStringLiteral("scale")};
  gizmo.shortLabel = tr("Gizmo");
  m_registry->add(gizmo);

  CommandDef world = actionDef("solid.transform_world_axes", tr("World Axes"), "move",
                               tr("Turns the transform gizmo between the face and the world axes"),
                               [this] {
                                 if (m_gizmo != nullptr) {
                                   m_gizmo->toggleWorldAxes();
                                 }
                               });
  world.shortLabel = tr("World Axes");
  m_registry->add(world);

  CommandDef pivot = actionDef("solid.transform_pivot", tr("Move Pivot"), "move",
                               tr("The next click places the transform pivot"), [this] {
                                 if (m_gizmo != nullptr) {
                                   m_gizmo->beginPivotPick();
                                 }
                               });
  pivot.shortLabel = tr("Pivot");
  m_registry->add(pivot);

  CommandDef values = actionDef("solid.transform_values", tr("Transform Values…"), "move",
                                tr("Types the move, rotation and scale"), [this] {
                                  if (m_gizmo != nullptr) {
                                    m_gizmo->editValues();
                                  }
                                });
  values.shortLabel = tr("Values");
  m_registry->add(values);

  CommandDef quick = actionDef("sketch.quick_on_face", tr("Sketch on Face"), "sketch",
                               tr("Makes the selected face the sketch plane and starts a line"), [this] {
                                 quickSketchOnFace();
                               });
  quick.shortcut = QKeySequence(QStringLiteral("Shift+S"));
  quick.keywords = {QStringLiteral("sketch"), QStringLiteral("face"), QStringLiteral("quick")};
  quick.shortLabel = tr("On Face");
  m_registry->add(quick);

  CommandDef knife = actionDef("solid.knife", tr("Knife"), "split-face",
                               tr("Splits the selected face or body along the sketch line"),
                               [this] { knifeSplit(); });
  knife.shortcut = QKeySequence(Qt::Key_K);
  // K finishes an open sketch and splits, so the key works in sketch mode too.
  knife.mode = CommandDef::Mode::Any;
  knife.keywords = {QStringLiteral("knife"), QStringLiteral("split"), QStringLiteral("cut")};
  knife.shortLabel = tr("Knife");
  m_registry->add(knife);

  CommandDef redundant =
      actionDef("solid.delete_redundant", tr("Delete Redundant Topology"), "delete",
                tr("Merges faces on the same surface and drops edges that bound nothing"), [this] {
                  const QString body = selectedBody(*this);
                  if (body.isEmpty()) {
                    showHint(tr("Select a body, a face or an edge."));
                    return;
                  }
                  runModelCommand({{QStringLiteral("cmd"), QStringLiteral("add_feature")},
                                   {QStringLiteral("def"),
                                    QJsonObject{{QStringLiteral("type"), QStringLiteral("delete_redundant")},
                                                {QStringLiteral("body"), body}}}});
                });
  redundant.keywords = {QStringLiteral("cleanup"), QStringLiteral("merge"), QStringLiteral("unify")};
  redundant.shortLabel = tr("Clean Up");
  m_registry->add(redundant);

  CommandDef fillets = actionDef("solid.remove_fillets", tr("Remove Fillets…"), "delete",
                                 tr("Removes fillets whose radius and convexity match"), [this] {
                                   const QString body = selectedBody(*this);
                                   if (body.isEmpty()) {
                                     showHint(tr("Select a body, a face or an edge."));
                                     return;
                                   }
                                   bool ok = false;
                                   const double radius =
                                       QInputDialog::getDouble(this, tr("Remove Fillets"), tr("Radius (mm), 0 for any"),
                                                               0, 0, 1e6, 3, &ok);
                                   if (!ok) {
                                     return;
                                   }
                                   QJsonObject def{{QStringLiteral("type"), QStringLiteral("remove_fillets")},
                                                   {QStringLiteral("body"), body},
                                                   {QStringLiteral("convexity"), QStringLiteral("any")}};
                                   if (radius > 0) {
                                     def.insert(QStringLiteral("radius_min"), radius * 0.95);
                                     def.insert(QStringLiteral("radius_max"), radius * 1.05);
                                   }
                                   runModelCommand({{QStringLiteral("cmd"), QStringLiteral("add_feature")},
                                                    {QStringLiteral("def"), def}});
                                 });
  fillets.keywords = {QStringLiteral("fillet"), QStringLiteral("cleanup"), QStringLiteral("defeature")};
  fillets.shortLabel = tr("Defeature");
  m_registry->add(fillets);

  CommandDef svg = actionDef("file.export_sketch_svg", tr("Export Sketch as SVG…"), "export",
                             tr("Writes the selected sketch to an SVG file at true millimetre scale"), [this] {
                               QString sketch = editingSketchUid();
                               if (sketch.isEmpty()) {
                                 sketch = selectedSketch(*this);
                               }
                               if (sketch.isEmpty()) {
                                 showHint(tr("Select a sketch to export."));
                                 return;
                               }
                               const QString path =
                                   dialogSaveFileName(this, tr("Export Sketch as SVG"), sketch + QStringLiteral(".svg"),
                                                      tr("SVG (*.svg)"));
                               if (path.isEmpty()) {
                                 return;
                               }
                               runModelCommand({{QStringLiteral("cmd"), QStringLiteral("export_sketch")},
                                                {QStringLiteral("sketch"), sketch},
                                                {QStringLiteral("path"), path}});
                             });
  svg.mode = CommandDef::Mode::Any;
  svg.keywords = {QStringLiteral("svg"), QStringLiteral("export"), QStringLiteral("sketch")};
  svg.shortLabel = tr("SVG");
  m_registry->add(svg);

  CommandDef users = actionDef("tools.user_commands", tr("User Commands…"), "run-script",
                               tr("Lists the saved user commands"), [this] { manageUserCommands(this); });
  users.mode = CommandDef::Mode::Any;
  users.shortLabel = tr("User Cmds");
  m_registry->add(users);

  CommandDef saveUser = actionDef("tools.save_user_command", tr("Save User Command…"), "run-script",
                                  tr("Saves the recorded macro as a named command"),
                                  [this] { saveUserCommandFromMacro(this); });
  saveUser.mode = CommandDef::Mode::Any;
  saveUser.shortLabel = tr("Save Cmd");
  m_registry->add(saveUser);

  registerUserCommands(this);
  registerFpvCommands(this);
}

void MainWindow::refreshTransformGizmo() {
  if (m_gizmo != nullptr) {
    m_gizmo->refresh();
  }
}

void MainWindow::quickSketchOnFace() {
  if (m_selection.size() != 1 || m_selection.first().kind != SelectKind::Face) {
    showHint(tr("Select one planar face."));
    return;
  }
  startSketch();
  if (m_mode == Mode::Sketch) {
    trigger(QStringLiteral("sketch.line"));
  }
}

void MainWindow::knifeSplit() {
  // Finish Sketch leaves sketch mode, so the sketch being edited is read first.
  QString sketch = editingSketchUid();
  if (m_mode == Mode::Sketch) {
    if (!finishSketch()) {
      return;
    }
  }
  if (sketch.isEmpty()) {
    sketch = selectedSketch(*this);
  }
  if (sketch.isEmpty()) {
    showHint(tr("Draw a line on the face, then use Knife."));
    return;
  }
  QString body = selectedBody(*this);
  QString face;
  for (const SelectionItem& item : m_selection) {
    if (item.kind == SelectKind::Face) {
      face = item.name;
      body = item.owner;
    }
  }
  if (body.isEmpty()) {
    // The sketch's plane face, when the sketch query names one.
    const QJsonValue info = query({{QStringLiteral("query"), QStringLiteral("sketch")},
                                   {QStringLiteral("uid"), sketch}});
    const QJsonObject plane = info.toObject().value(QStringLiteral("plane")).toObject();
    body = plane.value(QStringLiteral("body")).toString();
    face = plane.value(QStringLiteral("face")).toString();
  }
  if (body.isEmpty()) {
    showHint(tr("Select the face or the body to split."));
    return;
  }
  QJsonObject def;
  if (!face.isEmpty()) {
    def = QJsonObject{{QStringLiteral("type"), QStringLiteral("split_face")},
                      {QStringLiteral("body"), body},
                      {QStringLiteral("faces"), QJsonArray{face}},
                      {QStringLiteral("tool"), QJsonObject{{QStringLiteral("sketch"), sketch}}}};
  } else {
    def = QJsonObject{{QStringLiteral("type"), QStringLiteral("split_body")},
                      {QStringLiteral("bodies"), QJsonArray{body}},
                      {QStringLiteral("tool"), QJsonObject{{QStringLiteral("sketch"), sketch}}}};
  }
  runModelCommand({{QStringLiteral("cmd"), QStringLiteral("add_feature")}, {QStringLiteral("def"), def}});
}

} // namespace mitcad
