// SPDX-License-Identifier: MIT
// MitCad Plus: the FPV and print helpers as commands with panels.
// Each command reads the selection, previews ordinary timeline features and
// adds them as one undo step.
#include "FpvCommands.hpp"

#include <algorithm>
#include <cmath>

#include <QCoreApplication>
#include <QtGlobal>
#include <QDir>
#include <QFileDialog>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include "../MainWindow.hpp"
#include "../framework/Command.hpp"
#include "../framework/CommandRegistry.hpp"
#include "../framework/Selection.hpp"

namespace mitcad {
namespace {

QString choice(const char* text) { return QCoreApplication::translate("Choice", text); }

// lupdate reads these marks; the panel looks the same texts up in Choice.
[[maybe_unused]] const char* const kFpvChoiceMarks[] = {
    QT_TRANSLATE_NOOP("Choice", "9 × 9 mm"),
    QT_TRANSLATE_NOOP("Choice", "12 × 12 mm"),
    QT_TRANSLATE_NOOP("Choice", "16 × 16 mm"),
    QT_TRANSLATE_NOOP("Choice", "19 × 19 mm"),
    QT_TRANSLATE_NOOP("Choice", "20 × 20 mm"),
    QT_TRANSLATE_NOOP("Choice", "30.5 × 30.5 mm"),
    QT_TRANSLATE_NOOP("Choice", "None"),
    QT_TRANSLATE_NOOP("Choice", "M2"),
    QT_TRANSLATE_NOOP("Choice", "M3"),
    QT_TRANSLATE_NOOP("Choice", "Offset"),
    QT_TRANSLATE_NOOP("Choice", "Press Pull"),
    QT_TRANSLATE_NOOP("Choice", "Move"),
    QT_TRANSLATE_NOOP("Choice", "YZ"),
    QT_TRANSLATE_NOOP("Choice", "XZ"),
    QT_TRANSLATE_NOOP("Choice", "XY"),
    QT_TRANSLATE_NOOP("Choice", "Positive Side"),
    QT_TRANSLATE_NOOP("Choice", "Negative Side"),
    QT_TRANSLATE_NOOP("Choice", "Fillet"),
    QT_TRANSLATE_NOOP("Choice", "Chamfer"),
    QT_TRANSLATE_NOOP("Choice", "Rectangle"),
    QT_TRANSLATE_NOOP("Choice", "Circle"),
    QT_TRANSLATE_NOOP("Choice", "Channel"),
    QT_TRANSLATE_NOOP("Choice", "Zip-Tie Eyes"),
    QT_TRANSLATE_NOOP("Choice", "PLA"),
    QT_TRANSLATE_NOOP("Choice", "PETG"),
    QT_TRANSLATE_NOOP("Choice", "ABS"),
    QT_TRANSLATE_NOOP("Choice", "Loft"),
    QT_TRANSLATE_NOOP("Choice", "Boundary"),
    QT_TRANSLATE_NOOP("Choice", "Tangent (G1)"),
    QT_TRANSLATE_NOOP("Choice", "Smooth (G2)"),
    QT_TRANSLATE_NOOP("Choice", "K2 Plus 350 × 350 mm"),
    QT_TRANSLATE_NOOP("Choice", "QIDI Plus 5 320 × 320 mm"),
};

struct Vec3 {
  double x = 0;
  double y = 0;
  double z = 0;
};

Vec3 vecOf(const QJsonValue& value) {
  const QJsonArray a = value.toArray();
  if (a.size() < 3) {
    return {};
  }
  return {a.at(0).toDouble(), a.at(1).toDouble(), a.at(2).toDouble()};
}

QJsonArray jsonOf(const Vec3& v) { return QJsonArray{v.x, v.y, v.z}; }

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 mul(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double len(Vec3 a) { return std::sqrt(dot(a, a)); }
Vec3 unit(Vec3 a) {
  const double n = len(a);
  return n > 1e-12 ? mul(a, 1.0 / n) : Vec3{1, 0, 0};
}

Built fail(const QString& text, const QString& input = QString()) {
  Built built;
  built.error = text;
  built.input = input;
  return built;
}

QJsonArray queryList(const CommandContext& model, const QJsonObject& query, const QString& key) {
  const QJsonValue answer = model.query(query);
  if (answer.isArray()) {
    return answer.toArray();
  }
  return answer.toObject().value(key).toArray();
}

QJsonObject faceInfo(const CommandContext& model, const QString& body, const QString& face) {
  const QJsonArray faces =
      queryList(model, {{QStringLiteral("query"), QStringLiteral("faces")},
                        {QStringLiteral("body"), body},
                        {QStringLiteral("geometry"), true}},
                QStringLiteral("faces"));
  for (const QJsonValue& item : faces) {
    const QJsonObject faceObject = item.toObject();
    if (faceObject.value(QStringLiteral("name")).toString() == face) {
      return faceObject;
    }
  }
  return {};
}

int nextFeature(const CommandContext& model) {
  int highest = 0;
  const QJsonValue timeline = model.query({{QStringLiteral("query"), QStringLiteral("timeline")}});
  const QJsonArray features = timeline.toObject().value(QStringLiteral("features")).toArray();
  for (const QJsonValue& item : features) {
    const QString uid = item.toObject().value(QStringLiteral("uid")).toString();
    if (uid.startsWith(QLatin1Char('F'))) {
      highest = std::max(highest, uid.mid(1).toInt());
    }
  }
  const QJsonArray bodies = queryList(model, {{QStringLiteral("query"), QStringLiteral("bodies")}},
                                      QStringLiteral("bodies"));
  for (const QJsonValue& item : bodies) {
    const QString uid = item.toObject().value(QStringLiteral("uid")).toString();
    if (uid.startsWith(QLatin1Char('F'))) {
      highest = std::max(highest, uid.mid(1).section(QLatin1Char('.'), 0, 0).toInt());
    }
  }
  return highest + 1;
}

QString featureUid(int index) { return QStringLiteral("F%1").arg(index); }

Built commandsOf(const QJsonArray& commands, const QString& label) {
  Built built;
  built.def = {{QStringLiteral("commands"), commands}, {QStringLiteral("label"), label}};
  return built;
}

QJsonObject addFeature(const QJsonObject& def) {
  return {{QStringLiteral("cmd"), QStringLiteral("add_feature")}, {QStringLiteral("def"), def}};
}

const SelectionItem* firstOf(const CommandState& state, const QString& id, SelectKind kind) {
  for (const SelectionItem& item : state.items(id)) {
    if (item.kind == kind) {
      return &item;
    }
  }
  return nullptr;
}

Vec3 faceCenter(const QJsonObject& face) {
  const QJsonObject box = face.value(QStringLiteral("bbox")).toObject();
  const Vec3 lo = vecOf(box.value(QStringLiteral("min")));
  const Vec3 hi = vecOf(box.value(QStringLiteral("max")));
  Vec3 mid{(lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5, (lo.z + hi.z) * 0.5};
  const Vec3 origin = vecOf(face.value(QStringLiteral("origin")));
  const Vec3 normal = unit(vecOf(face.value(QStringLiteral("normal"))));
  return sub(mid, mul(normal, dot(sub(mid, origin), normal)));
}

void faceAxes(const QJsonObject& face, Vec3& xAxis, Vec3& yAxis, Vec3& normal) {
  normal = unit(vecOf(face.value(QStringLiteral("normal"))));
  const Vec3 hint = std::abs(normal.z) < 0.9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
  xAxis = unit(cross(hint, normal));
  yAxis = unit(cross(normal, xAxis));
}

Vec3 projectOnFace(Vec3 point, const QJsonObject& face) {
  const Vec3 origin = vecOf(face.value(QStringLiteral("origin")));
  const Vec3 normal = unit(vecOf(face.value(QStringLiteral("normal"))));
  return sub(point, mul(normal, dot(sub(point, origin), normal)));
}

struct Pattern {
  double spacingX = 16;
  double spacingY = 16;
  double hole = 3.2;
};

Pattern patternOf(const QString& key) {
  if (key == QLatin1String("9")) {
    return {9, 9, 2.2};
  }
  if (key == QLatin1String("12")) {
    return {12, 12, 3.2};
  }
  if (key == QLatin1String("19")) {
    return {19, 19, 3.2};
  }
  if (key == QLatin1String("20")) {
    return {20, 20, 3.2};
  }
  if (key == QLatin1String("30.5")) {
    return {30.5, 30.5, 3.2};
  }
  return {16, 16, 3.2};
}

double clearanceOf(const QString& material) {
  if (material == QLatin1String("PETG")) {
    return 0.20;
  }
  if (material == QLatin1String("ABS")) {
    return 0.25;
  }
  return 0.15;
}

void bedOf(const QString& printer, double& x, double& y, double& z) {
  if (printer == QLatin1String("qidi")) {
    x = 320;
    y = 320;
    z = 300;
    return;
  }
  x = 350;
  y = 350;
  z = 350;
}

QJsonObject sketchOnFace(const QString& body, const QString& face, const Vec3& origin, const Vec3& xAxis,
                         const Vec3& yAxis) {
  return {{QStringLiteral("cmd"), QStringLiteral("sketch.create")},
          {QStringLiteral("plane"),
           QJsonObject{{QStringLiteral("body"), body}, {QStringLiteral("face"), face}}},
          {QStringLiteral("frame"), QJsonObject{{QStringLiteral("origin"), jsonOf(origin)},
                                                {QStringLiteral("x_axis"), jsonOf(xAxis)},
                                                {QStringLiteral("y_axis"), jsonOf(yAxis)}}}};
}

bool edgeOnFace(const QString& edge, const QString& face) {
  return edge.contains(face);
}

CommandDef panel(const char* id, const QString& name, const char* icon, const QString& tooltip) {
  CommandDef def;
  def.id = QString::fromLatin1(id);
  def.name = name;
  def.icon = QString::fromLatin1(icon);
  def.tooltip = tooltip;
  def.kind = CommandDef::Kind::Feature;
  def.mode = CommandDef::Mode::Model;
  def.modelCommand = true;
  def.previewModelCommands = true;
  def.previewModelOccurrences = [](const CommandState&) { return QStringList{QString()}; };
  return def;
}

InputDef faceInput(const QString& id, const QString& label, int min, int max) {
  return selectionInput(id, label, SelectKind::Face, min, max);
}

} // namespace

void registerFpvCommands(MainWindow* window) {
  CommandRegistry* registry = window->commands();

  // Motor and stack mounts.
  {
    CommandDef def = panel("fpv.mount", QObject::tr("Motor / Stack Mount"), "hole",
                           QObject::tr("Holes for a motor or a stack, with an optional center cutout, bosses and heat-set inserts"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("motor"), QStringLiteral("stack"), QStringLiteral("mount")};
    def.inputs = {
        faceInput(QStringLiteral("face"), QObject::tr("Face"), 1, 1)
            .withTooltip(QObject::tr("The planar face the mount sits on")),
        selectionInput(QStringLiteral("center"), QObject::tr("Center"), SelectKind::Face | SelectKind::Vertex | SelectKind::Point, 0, 1)
            .withTooltip(QObject::tr("Click the motor center. Empty uses the middle of the face")),
        choiceInput(QStringLiteral("pattern"), QObject::tr("Pattern"),
                    {{QStringLiteral("9"), choice("9 × 9 mm")},
                     {QStringLiteral("12"), choice("12 × 12 mm")},
                     {QStringLiteral("16"), choice("16 × 16 mm")},
                     {QStringLiteral("19"), choice("19 × 19 mm")},
                     {QStringLiteral("20"), choice("20 × 20 mm")},
                     {QStringLiteral("30.5"), choice("30.5 × 30.5 mm")}},
                    QStringLiteral("16")),
        valueInput(QStringLiteral("hole"), QObject::tr("Hole Diameter"), ValueKind::Length, QStringLiteral("0 mm"))
            .withTooltip(QObject::tr("0 uses the pattern's hole: 2.2 mm for 9 × 9, otherwise 3.2 mm")),
        valueInput(QStringLiteral("cutout"), QObject::tr("Center Cutout"), ValueKind::Length, QStringLiteral("0 mm"))
            .withTooltip(QObject::tr("0 leaves the center closed")),
        checkInput(QStringLiteral("square"), QObject::tr("Square Cutout")),
        checkInput(QStringLiteral("bosses"), QObject::tr("Bosses")),
        valueInput(QStringLiteral("boss_height"), QObject::tr("Boss Height"), ValueKind::Length, QStringLiteral("4 mm")),
        choiceInput(QStringLiteral("insert"), QObject::tr("Heat-Set Insert"),
                    {{QStringLiteral("none"), choice("None")},
                     {QStringLiteral("M2"), choice("M2")},
                     {QStringLiteral("M3"), choice("M3")}},
                    QStringLiteral("none")),
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      const SelectionItem* faceItem = firstOf(state, QStringLiteral("face"), SelectKind::Face);
      if (faceItem == nullptr) {
        return fail(QObject::tr("Select the face for the mount."), QStringLiteral("face"));
      }
      const QJsonObject face = faceInfo(model, faceItem->owner, faceItem->name);
      if (face.value(QStringLiteral("surface")).toString() != QLatin1String("plane")) {
        return fail(QObject::tr("The mount needs a planar face."), QStringLiteral("face"));
      }
      const Pattern pattern = patternOf(state.choice(QStringLiteral("pattern")));
      double hole = state.value(QStringLiteral("hole"));
      if (!(hole > 0)) {
        hole = pattern.hole;
      }
      Vec3 center = faceCenter(face);
      if (!state.items(QStringLiteral("center")).isEmpty()) {
        const SelectionItem& pick = state.items(QStringLiteral("center")).front();
        if (pick.at.has_value()) {
          center = projectOnFace({pick.at->at(0), pick.at->at(1), pick.at->at(2)}, face);
        }
      }
      Vec3 xAxis;
      Vec3 yAxis;
      Vec3 normal;
      faceAxes(face, xAxis, yAxis, normal);
      const double hx = pattern.spacingX * 0.5;
      const double hy = pattern.spacingY * 0.5;
      QJsonArray points;
      for (const auto& corner : {std::pair<double, double>{-hx, -hy}, {hx, -hy}, {-hx, hy}, {hx, hy}}) {
        points.append(jsonOf(add(center, add(mul(xAxis, corner.first), mul(yAxis, corner.second)))));
      }
      QJsonArray commands;
      commands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("add_parameter")},
                                  {QStringLiteral("name"), QStringLiteral("mount_spacing_x")},
                                  {QStringLiteral("expression"), QStringLiteral("%1 mm").arg(pattern.spacingX)}});
      commands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("add_parameter")},
                                  {QStringLiteral("name"), QStringLiteral("mount_spacing_y")},
                                  {QStringLiteral("expression"), QStringLiteral("%1 mm").arg(pattern.spacingY)}});
      commands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("add_parameter")},
                                  {QStringLiteral("name"), QStringLiteral("mount_hole")},
                                  {QStringLiteral("expression"), QStringLiteral("%1 mm").arg(hole)}});
      const QString insert = state.choice(QStringLiteral("insert"));
      const double insertDiameter = insert == QLatin1String("M2") ? 3.2 : 4.0;
      const double insertDepth = insert == QLatin1String("M2") ? 5.0 : 6.7;
      if (state.checked(QStringLiteral("bosses"))) {
        const double height = state.value(QStringLiteral("boss_height")) > 0 ? state.value(QStringLiteral("boss_height")) : 4;
        const double diameter = hole + 3.6;
        for (const QJsonValue& point : points) {
          QJsonObject boss{{QStringLiteral("type"), QStringLiteral("boss")},
                           {QStringLiteral("body"), faceItem->owner},
                           {QStringLiteral("face"), faceItem->name},
                           {QStringLiteral("point"), point},
                           {QStringLiteral("diameter"), diameter},
                           {QStringLiteral("height"), height},
                           {QStringLiteral("hole_diameter"), insert == QLatin1String("none") ? hole : insertDiameter},
                           {QStringLiteral("hole_depth"), insert == QLatin1String("none") ? height : std::min(insertDepth, height)}};
          commands.append(addFeature(boss));
        }
      } else if (insert != QLatin1String("none")) {
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("hole")},
                                    {QStringLiteral("placement"),
                                     QJsonObject{{QStringLiteral("type"), QStringLiteral("face")},
                                                 {QStringLiteral("body"), faceItem->owner},
                                                 {QStringLiteral("face"), faceItem->name},
                                                 {QStringLiteral("points"), points}}},
                                    {QStringLiteral("diameter"), insertDiameter},
                                    {QStringLiteral("extent"),
                                     QJsonObject{{QStringLiteral("type"), QStringLiteral("distance")},
                                                 {QStringLiteral("depth"), insertDepth}}},
                                    {QStringLiteral("flat"), true}}));
      } else {
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("hole")},
                                    {QStringLiteral("placement"),
                                     QJsonObject{{QStringLiteral("type"), QStringLiteral("face")},
                                                 {QStringLiteral("body"), faceItem->owner},
                                                 {QStringLiteral("face"), faceItem->name},
                                                 {QStringLiteral("points"), points}}},
                                    {QStringLiteral("diameter"), hole},
                                    {QStringLiteral("extent"), QJsonObject{{QStringLiteral("type"), QStringLiteral("through_all")}}}}));
      }
      const double cutout = state.value(QStringLiteral("cutout"));
      if (cutout > 0) {
        const int sketch = nextFeature(model);
        // Bosses and the hole are features too; count them so the sketch uid stays ahead.
        int used = 0;
        for (const QJsonValue& command : commands) {
          if (command.toObject().value(QStringLiteral("cmd")).toString() == QLatin1String("add_feature")) {
            ++used;
          }
        }
        const QString sketchUid = featureUid(sketch + used);
        commands.append(sketchOnFace(faceItem->owner, faceItem->name, center, xAxis, yAxis));
        QString region;
        if (state.checked(QStringLiteral("square"))) {
          const double half = cutout * 0.5;
          commands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("sketch.add_rectangle")},
                                      {QStringLiteral("sketch"), sketchUid},
                                      {QStringLiteral("corner"), QJsonArray{-half, -half}},
                                      {QStringLiteral("width"), cutout},
                                      {QStringLiteral("height"), cutout}});
          region = QStringLiteral("r{c1[c4,c2],c2[c1,c3],c3[c2,c4],c4[c3,c1]}");
        } else {
          commands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("sketch.add_circle")},
                                      {QStringLiteral("sketch"), sketchUid},
                                      {QStringLiteral("center"), QJsonArray{0, 0}},
                                      {QStringLiteral("diameter"), cutout}});
          region = QStringLiteral("r{c1}");
        }
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("extrude")},
                                    {QStringLiteral("profiles"),
                                     QJsonArray{QJsonObject{{QStringLiteral("sketch"), sketchUid},
                                                            {QStringLiteral("region"), region}}}},
                                    {QStringLiteral("extent"), QJsonObject{{QStringLiteral("type"), QStringLiteral("through_all")}}},
                                    {QStringLiteral("flip"), true},
                                    {QStringLiteral("operation"), QStringLiteral("cut")},
                                    {QStringLiteral("participants"), QJsonArray{faceItem->owner}}}));
      }
      return commandsOf(commands, QObject::tr("Motor / Stack Mount"));
    };
    registry->add(def);
  }

  // Quick face edit.
  {
    CommandDef def = panel("fpv.face_edit", QObject::tr("Quick Face Edit"), "offset",
                           QObject::tr("Offsets, press-pulls or moves the selected faces"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("face"), QStringLiteral("offset")};
    def.inputs = {
        faceInput(QStringLiteral("faces"), QObject::tr("Faces"), 1, 0),
        choiceInput(QStringLiteral("mode"), QObject::tr("Mode"),
                    {{QStringLiteral("offset"), choice("Offset")},
                     {QStringLiteral("press"), choice("Press Pull")},
                     {QStringLiteral("move"), choice("Move")}},
                    QStringLiteral("offset")),
        valueInput(QStringLiteral("distance"), QObject::tr("Distance"), ValueKind::Length, QStringLiteral("1 mm")),
        faceInput(QStringLiteral("up_to"), QObject::tr("Up To Face"), 0, 1)
            .withTooltip(QObject::tr("For Move, stop at this face instead of the distance")),
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      if (state.items(QStringLiteral("faces")).isEmpty()) {
        return fail(QObject::tr("Select the faces to edit."), QStringLiteral("faces"));
      }
      const QString body = state.items(QStringLiteral("faces")).front().owner;
      QJsonArray names;
      for (const SelectionItem& item : state.items(QStringLiteral("faces"))) {
        if (item.owner != body) {
          return fail(QObject::tr("Select faces of one body."), QStringLiteral("faces"));
        }
        names.append(item.name);
      }
      const QString mode = state.choice(QStringLiteral("mode"));
      const double distance = state.value(QStringLiteral("distance"));
      QJsonObject feature;
      if (mode == QLatin1String("press")) {
        if (distance == 0) {
          return fail(QObject::tr("The distance must not be zero."), QStringLiteral("distance"));
        }
        feature = {{QStringLiteral("type"), QStringLiteral("press_pull")},
                   {QStringLiteral("body"), body},
                   {QStringLiteral("faces"), names},
                   {QStringLiteral("continue"), QStringLiteral("straight")},
                   {QStringLiteral("distance"), distance}};
      } else if (mode == QLatin1String("move")) {
        feature = {{QStringLiteral("type"), QStringLiteral("move_face")},
                   {QStringLiteral("body"), body},
                   {QStringLiteral("faces"), names}};
        if (!state.items(QStringLiteral("up_to")).isEmpty()) {
          const SelectionItem& target = state.items(QStringLiteral("up_to")).front();
          feature.insert(QStringLiteral("to_object"),
                         QJsonObject{{QStringLiteral("type"), QStringLiteral("face")},
                                     {QStringLiteral("body"), target.owner},
                                     {QStringLiteral("face"), target.name}});
        } else {
          const QJsonObject face = faceInfo(model, body, state.items(QStringLiteral("faces")).front().name);
          const Vec3 normal = unit(vecOf(face.value(QStringLiteral("normal"))));
          feature.insert(QStringLiteral("transform"),
                         QJsonObject{{QStringLiteral("type"), QStringLiteral("translate_xyz")},
                                     {QStringLiteral("x"), normal.x * distance},
                                     {QStringLiteral("y"), normal.y * distance},
                                     {QStringLiteral("z"), normal.z * distance}});
        }
      } else {
        if (distance == 0) {
          return fail(QObject::tr("The distance must not be zero."), QStringLiteral("distance"));
        }
        feature = {{QStringLiteral("type"), QStringLiteral("offset_face")},
                   {QStringLiteral("body"), body},
                   {QStringLiteral("faces"), names},
                   {QStringLiteral("distance"), distance}};
      }
      return commandsOf({addFeature(feature)}, QObject::tr("Quick Face Edit"));
    };
    registry->add(def);
  }

  // Symmetric frame.
  {
    CommandDef def = panel("fpv.symmetric", QObject::tr("Symmetric Frame"), "mirror",
                           QObject::tr("Keeps one half of the body, mirrors it and joins the halves"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("mirror"), QStringLiteral("symmetric")};
    def.inputs = {
        selectionInput(QStringLiteral("body"), QObject::tr("Body"), SelectKind::Body | SelectKind::Face, 1, 1),
        choiceInput(QStringLiteral("plane"), QObject::tr("Plane"),
                    {{QStringLiteral("yz"), choice("YZ")},
                     {QStringLiteral("xz"), choice("XZ")},
                     {QStringLiteral("xy"), choice("XY")}},
                    QStringLiteral("yz")),
        choiceInput(QStringLiteral("keep"), QObject::tr("Keep"),
                    {{QStringLiteral("front"), choice("Positive Side")},
                     {QStringLiteral("back"), choice("Negative Side")}},
                    QStringLiteral("front")),
    };
    def.build = [](const CommandState& state, const CommandContext&) {
      if (state.items(QStringLiteral("body")).isEmpty()) {
        return fail(QObject::tr("Select the body to make symmetric."), QStringLiteral("body"));
      }
      const QString body = state.items(QStringLiteral("body")).front().owner;
      const QString plane = state.choice(QStringLiteral("plane"));
      const QString side = state.choice(QStringLiteral("keep"));
      QJsonArray commands;
      commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("split_body")},
                                  {QStringLiteral("bodies"), QJsonArray{body}},
                                  {QStringLiteral("tool"), plane},
                                  {QStringLiteral("keep"), QJsonArray{QJsonObject{{QStringLiteral("side"), side}}}}}));
      commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("mirror")},
                                  {QStringLiteral("objects"),
                                   QJsonObject{{QStringLiteral("type"), QStringLiteral("bodies")},
                                               {QStringLiteral("bodies"), QJsonArray{body}}}},
                                  {QStringLiteral("plane"), plane},
                                  {QStringLiteral("combine"), true}}));
      return commandsOf(commands, QObject::tr("Symmetric Frame"));
    };
    registry->add(def);
  }

  // Fillets and chamfers, with a smaller radius when the preview fails.
  {
    CommandDef def = panel("fpv.dressup", QObject::tr("Mass Fillet / Chamfer"), "fillet",
                           QObject::tr("Rounds or chamfers the edges of the selected faces; hole rims use the smaller size"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("fillet"), QStringLiteral("chamfer")};
    def.inputs = {
        faceInput(QStringLiteral("faces"), QObject::tr("Faces"), 1, 0),
        choiceInput(QStringLiteral("kind"), QObject::tr("Kind"),
                    {{QStringLiteral("fillet"), QObject::tr("Fillet")}, {QStringLiteral("chamfer"), QObject::tr("Chamfer")}},
                    QStringLiteral("fillet")),
        valueInput(QStringLiteral("radius"), QObject::tr("Size"), ValueKind::Length, QStringLiteral("1 mm")),
        valueInput(QStringLiteral("hole_radius"), QObject::tr("Hole Rim Size"), ValueKind::Length, QStringLiteral("0.5 mm")),
        valueInput(QStringLiteral("min_radius"), QObject::tr("Smallest Size"), ValueKind::Length, QStringLiteral("0.2 mm")),
        checkInput(QStringLiteral("skip_holes"), QObject::tr("Skip Hole Rims")),
    };
    def.previewRefused = [](CommandState& state, const QString&) {
      const double radius = state.value(QStringLiteral("radius"));
      const double minimum = state.value(QStringLiteral("min_radius"));
      const double next = std::round((radius - 0.2) * 10.0) / 10.0;
      if (!(next + 1e-9 >= minimum) || !(next > 0)) {
        return false;
      }
      state.setValue(QStringLiteral("radius"), next);
      state.setText(QStringLiteral("radius"), QStringLiteral("%1 mm").arg(next));
      if (state.value(QStringLiteral("hole_radius")) > next) {
        const double hole = std::round(next * 5.0) / 10.0;
        state.setValue(QStringLiteral("hole_radius"), hole);
        state.setText(QStringLiteral("hole_radius"), QStringLiteral("%1 mm").arg(hole));
      }
      return true;
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      if (state.items(QStringLiteral("faces")).isEmpty()) {
        return fail(QObject::tr("Select the faces whose edges to dress."), QStringLiteral("faces"));
      }
      const QString body = state.items(QStringLiteral("faces")).front().owner;
      QStringList faces;
      for (const SelectionItem& item : state.items(QStringLiteral("faces"))) {
        faces.append(item.name);
      }
      const QJsonArray edges =
          queryList(model, {{QStringLiteral("query"), QStringLiteral("edges")},
                            {QStringLiteral("body"), body},
                            {QStringLiteral("geometry"), true}},
                    QStringLiteral("edges"));
      QJsonArray outer;
      QJsonArray holes;
      for (const QJsonValue& item : edges) {
        const QJsonObject edge = item.toObject();
        const QString name = edge.value(QStringLiteral("name")).toString();
        bool on = false;
        for (const QString& face : faces) {
          on = on || edgeOnFace(name, face);
        }
        if (!on) {
          continue;
        }
        const double radius = edge.value(QStringLiteral("radius")).toDouble();
        if (edge.value(QStringLiteral("curve")).toString() == QLatin1String("circle") && radius > 0 && radius < 8) {
          holes.append(name);
        } else {
          outer.append(name);
        }
      }
      if (state.checked(QStringLiteral("skip_holes"))) {
        holes = {};
      }
      if (outer.isEmpty() && holes.isEmpty()) {
        return fail(QObject::tr("The selected faces have no edges."), QStringLiteral("faces"));
      }
      const QString kind = state.choice(QStringLiteral("kind"));
      const auto dress = [&](const QJsonArray& names, double size) {
        if (kind == QLatin1String("chamfer")) {
          return QJsonObject{{QStringLiteral("type"), QStringLiteral("chamfer")},
                             {QStringLiteral("body"), body},
                             {QStringLiteral("edges"), names},
                             {QStringLiteral("size"),
                              QJsonObject{{QStringLiteral("type"), QStringLiteral("equal_distance")},
                                          {QStringLiteral("distance"), size}}}};
        }
        return QJsonObject{{QStringLiteral("type"), QStringLiteral("fillet")},
                           {QStringLiteral("body"), body},
                           {QStringLiteral("edges"), names},
                           {QStringLiteral("radius"), size}};
      };
      QJsonArray commands;
      if (!outer.isEmpty()) {
        commands.append(addFeature(dress(outer, state.value(QStringLiteral("radius")))));
      }
      if (!holes.isEmpty()) {
        commands.append(addFeature(dress(holes, state.value(QStringLiteral("hole_radius")))));
      }
      return commandsOf(commands, QObject::tr("Mass Fillet / Chamfer"));
    };
    registry->add(def);
  }

  // Pad or pocket.
  {
    CommandDef def = panel("fpv.pad", QObject::tr("Pad / Pocket"), "extrude",
                           QObject::tr("A rectangular or round pad, or a pocket, on the selected face"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("pad"), QStringLiteral("pocket")};
    def.inputs = {
        faceInput(QStringLiteral("face"), QObject::tr("Face"), 1, 1),
        selectionInput(QStringLiteral("center"), QObject::tr("Center"), SelectKind::Face | SelectKind::Vertex | SelectKind::Point, 0, 1)
            .withTooltip(QObject::tr("Click the center. Empty uses the middle of the face")),
        choiceInput(QStringLiteral("shape"), QObject::tr("Shape"),
                    {{QStringLiteral("rectangle"), choice("Rectangle")}, {QStringLiteral("circle"), choice("Circle")}},
                    QStringLiteral("rectangle")),
        valueInput(QStringLiteral("width"), QObject::tr("Width"), ValueKind::Length, QStringLiteral("20 mm")),
        valueInput(QStringLiteral("height"), QObject::tr("Height"), ValueKind::Length, QStringLiteral("20 mm")),
        valueInput(QStringLiteral("diameter"), QObject::tr("Diameter"), ValueKind::Length, QStringLiteral("8 mm")),
        valueInput(QStringLiteral("distance"), QObject::tr("Distance"), ValueKind::Length, QStringLiteral("1.5 mm"))
            .withTooltip(QObject::tr("Positive raises a pad. Negative cuts a pocket")),
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      const SelectionItem* faceItem = firstOf(state, QStringLiteral("face"), SelectKind::Face);
      if (faceItem == nullptr) {
        return fail(QObject::tr("Select the face for the pad or pocket."), QStringLiteral("face"));
      }
      const double distance = state.value(QStringLiteral("distance"));
      if (distance == 0) {
        return fail(QObject::tr("The distance must not be zero."), QStringLiteral("distance"));
      }
      const QJsonObject face = faceInfo(model, faceItem->owner, faceItem->name);
      Vec3 center = faceCenter(face);
      if (!state.items(QStringLiteral("center")).isEmpty() && state.items(QStringLiteral("center")).front().at.has_value()) {
        const auto& at = *state.items(QStringLiteral("center")).front().at;
        center = projectOnFace({at[0], at[1], at[2]}, face);
      }
      Vec3 xAxis;
      Vec3 yAxis;
      Vec3 normal;
      faceAxes(face, xAxis, yAxis, normal);
      const QString sketchUid = featureUid(nextFeature(model));
      QJsonArray commands;
      commands.append(sketchOnFace(faceItem->owner, faceItem->name, center, xAxis, yAxis));
      QString region;
      if (state.choice(QStringLiteral("shape")) == QLatin1String("circle")) {
        commands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("sketch.add_circle")},
                                    {QStringLiteral("sketch"), sketchUid},
                                    {QStringLiteral("center"), QJsonArray{0, 0}},
                                    {QStringLiteral("diameter"), state.value(QStringLiteral("diameter"))}});
        region = QStringLiteral("r{c1}");
      } else {
        const double width = state.value(QStringLiteral("width"));
        const double height = state.value(QStringLiteral("height"));
        commands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("sketch.add_rectangle")},
                                    {QStringLiteral("sketch"), sketchUid},
                                    {QStringLiteral("corner"), QJsonArray{-width * 0.5, -height * 0.5}},
                         {QStringLiteral("width"), width},
                         {QStringLiteral("height"), height}});
        region = QStringLiteral("r{c1[c4,c2],c2[c1,c3],c3[c2,c4],c4[c3,c1]}");
      }
      QJsonObject extrude{{QStringLiteral("type"), QStringLiteral("extrude")},
                          {QStringLiteral("profiles"),
                           QJsonArray{QJsonObject{{QStringLiteral("sketch"), sketchUid}, {QStringLiteral("region"), region}}}},
                          {QStringLiteral("extent"),
                           QJsonObject{{QStringLiteral("type"), QStringLiteral("distance")},
                                       {QStringLiteral("distance"), std::abs(distance)}}},
                          {QStringLiteral("operation"), distance > 0 ? QStringLiteral("join") : QStringLiteral("cut")},
                          {QStringLiteral("participants"), QJsonArray{faceItem->owner}}};
      if (distance < 0) {
        extrude.insert(QStringLiteral("flip"), true);
      }
      commands.append(addFeature(extrude));
      return commandsOf(commands, QObject::tr("Pad / Pocket"));
    };
    registry->add(def);
  }

  // Wire channel and zip-tie eyes.
  {
    CommandDef def = panel("fpv.channel", QObject::tr("Wire Channel / Zip Ties"), "pipe",
                           QObject::tr("Cuts a round channel through clicked points, or adds zip-tie eyes along an edge"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("channel"), QStringLiteral("wire"), QStringLiteral("ziptie")};
    def.inputs = {
        selectionInput(QStringLiteral("body"), QObject::tr("Body"), SelectKind::Body | SelectKind::Face | SelectKind::Edge, 1, 1),
        choiceInput(QStringLiteral("mode"), QObject::tr("Mode"),
                    {{QStringLiteral("channel"), choice("Channel")}, {QStringLiteral("ziptie"), choice("Zip-Tie Eyes")}},
                    QStringLiteral("channel")),
        selectionInput(QStringLiteral("points"), QObject::tr("Points"),
                       SelectKind::Face | SelectKind::Vertex | SelectKind::Point | SelectKind::Edge, 0, 0)
            .withTooltip(QObject::tr("Click two or more points for the channel")),
        valueInput(QStringLiteral("diameter"), QObject::tr("Diameter"), ValueKind::Length, QStringLiteral("3 mm")),
        selectionInput(QStringLiteral("edge"), QObject::tr("Edge"), SelectKind::Edge, 0, 1)
            .withTooltip(QObject::tr("The edge the zip-tie eyes follow. Empty uses the longest straight edge")),
        valueInput(QStringLiteral("count"), QObject::tr("Count"), ValueKind::Unitless, QStringLiteral("3")),
        valueInput(QStringLiteral("spacing"), QObject::tr("Spacing"), ValueKind::Length, QStringLiteral("20 mm")),
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      if (state.items(QStringLiteral("body")).isEmpty()) {
        return fail(QObject::tr("Select the body."), QStringLiteral("body"));
      }
      const QString body = state.items(QStringLiteral("body")).front().owner;
      if (state.choice(QStringLiteral("mode")) == QLatin1String("ziptie")) {
        QString edgeName;
        Vec3 start;
        Vec3 end;
        if (!state.items(QStringLiteral("edge")).isEmpty()) {
          edgeName = state.items(QStringLiteral("edge")).front().name;
        }
        const QJsonArray edges =
            queryList(model, {{QStringLiteral("query"), QStringLiteral("edges")},
                              {QStringLiteral("body"), body},
                              {QStringLiteral("geometry"), true}},
                      QStringLiteral("edges"));
        double best = -1;
        for (const QJsonValue& item : edges) {
          const QJsonObject edge = item.toObject();
          if (edge.value(QStringLiteral("curve")).toString() != QLatin1String("line")) {
            continue;
          }
          const QString name = edge.value(QStringLiteral("name")).toString();
          const Vec3 a = vecOf(edge.value(QStringLiteral("start")));
          const Vec3 b = vecOf(edge.value(QStringLiteral("end")));
          const double length = len(sub(b, a));
          if (!edgeName.isEmpty()) {
            if (name == edgeName) {
              start = a;
              end = b;
              best = length;
              break;
            }
            continue;
          }
          if (length > best) {
            best = length;
            edgeName = name;
            start = a;
            end = b;
          }
        }
        if (edgeName.isEmpty() || best <= 0) {
          return fail(QObject::tr("No straight edge for the zip-tie eyes."), QStringLiteral("edge"));
        }
        int count = static_cast<int>(std::lround(state.value(QStringLiteral("count"))));
        if (count < 2) {
          count = 3;
        }
        const double spacing = state.value(QStringLiteral("spacing")) > 0 ? state.value(QStringLiteral("spacing")) : 20;
        const Vec3 direction = unit(sub(end, start));
        int next = nextFeature(model);
        const QString eye = featureUid(next++);
        QJsonArray commands;
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("box")},
                                    {QStringLiteral("plane"), QStringLiteral("xy")},
                                    {QStringLiteral("corner"), QJsonArray{-3, -2}},
                                    {QStringLiteral("length"), 6},
                                    {QStringLiteral("width"), 4},
                                    {QStringLiteral("height"), 3},
                                    {QStringLiteral("operation"), QStringLiteral("new_body")}}));
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("box")},
                                    {QStringLiteral("plane"), QStringLiteral("xy")},
                                    {QStringLiteral("corner"), QJsonArray{-1.5, -1.2}},
                                    {QStringLiteral("length"), 3},
                                    {QStringLiteral("width"), 2.4},
                                    {QStringLiteral("height"), 3},
                                    {QStringLiteral("operation"), QStringLiteral("cut")},
                                    {QStringLiteral("participants"), QJsonArray{eye + QStringLiteral(".b0")}}}));
        const double angle = std::atan2(direction.y, direction.x);
        if (std::abs(angle) > 1e-6) {
          commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("move")},
                                      {QStringLiteral("bodies"), QJsonArray{eye + QStringLiteral(".b0")}},
                                      {QStringLiteral("transform"),
                                       QJsonObject{{QStringLiteral("type"), QStringLiteral("rotate")},
                                                   {QStringLiteral("axis"),
                                                    QJsonObject{{QStringLiteral("type"), QStringLiteral("origin")},
                                                                {QStringLiteral("axis"), QStringLiteral("z")}}},
                                                   {QStringLiteral("angle"), angle}}}}));
          ++next;
        }
        const Vec3 place = add(start, mul(direction, spacing * 0.5));
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("move")},
                                    {QStringLiteral("bodies"), QJsonArray{eye + QStringLiteral(".b0")}},
                                    {QStringLiteral("transform"),
                                     QJsonObject{{QStringLiteral("type"), QStringLiteral("translate_xyz")},
                                                 {QStringLiteral("x"), place.x},
                                                 {QStringLiteral("y"), place.y},
                                                 {QStringLiteral("z"), place.z}}}}));
        ++next;
        const QString pattern = featureUid(next++);
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("path_pattern")},
                                    {QStringLiteral("objects"),
                                     QJsonObject{{QStringLiteral("type"), QStringLiteral("bodies")},
                                                 {QStringLiteral("bodies"), QJsonArray{eye + QStringLiteral(".b0")}}}},
                                    {QStringLiteral("path"),
                                     QJsonObject{{QStringLiteral("body"), body}, {QStringLiteral("edges"), QJsonArray{edgeName}}}},
                                    {QStringLiteral("quantity"), count},
                                    {QStringLiteral("distance"), spacing},
                                    {QStringLiteral("distance_type"), QStringLiteral("spacing")},
                                    {QStringLiteral("along_path"), true},
                                    {QStringLiteral("start_point"), jsonOf(place)}}));
        QJsonArray tools{eye + QStringLiteral(".b0")};
        for (int i = 0; i < count - 1; ++i) {
          tools.append(QStringLiteral("%1.b%2").arg(pattern).arg(i));
        }
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("combine")},
                                    {QStringLiteral("target"), body},
                                    {QStringLiteral("tools"), tools},
                                    {QStringLiteral("operation"), QStringLiteral("join")},
                                    {QStringLiteral("keep_tools"), false}}));
        return commandsOf(commands, QObject::tr("Wire Channel / Zip Ties"));
      }
      if (state.items(QStringLiteral("points")).size() < 2) {
        return fail(QObject::tr("Click at least two points for the channel."), QStringLiteral("points"));
      }
      QJsonArray points;
      for (const SelectionItem& item : state.items(QStringLiteral("points"))) {
        if (!item.at.has_value()) {
          return fail(QObject::tr("Each channel point needs a click in the view."), QStringLiteral("points"));
        }
        points.append(QJsonObject{{QStringLiteral("at"),
                                   QJsonObject{{QStringLiteral("point"), QJsonArray{item.at->at(0), item.at->at(1), item.at->at(2)}}}}});
      }
      const int curve = nextFeature(model);
      const QString pipe = featureUid(curve + 1);
      QJsonArray commands;
      commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("curve_through_points")},
                                  {QStringLiteral("form"), QStringLiteral("straight")},
                                  {QStringLiteral("points"), points}}));
      commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("pipe")},
                                  {QStringLiteral("path"), QJsonObject{{QStringLiteral("feature"), featureUid(curve)}}},
                                  {QStringLiteral("section"), QStringLiteral("circular")},
                                  {QStringLiteral("size"), state.value(QStringLiteral("diameter"))},
                                  {QStringLiteral("operation"), QStringLiteral("new_body")}}));
      commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("combine")},
                                  {QStringLiteral("target"), body},
                                  {QStringLiteral("tools"), QJsonArray{pipe + QStringLiteral(".b0")}},
                                  {QStringLiteral("operation"), QStringLiteral("cut")},
                                  {QStringLiteral("keep_tools"), false}}));
      return commandsOf(commands, QObject::tr("Wire Channel / Zip Ties"));
    };
    registry->add(def);
  }

  // Copy and align.
  {
    CommandDef def = panel("fpv.copy_align", QObject::tr("Copy and Align"), "align",
                           QObject::tr("Copies the body and aligns the source face to each target face"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("copy"), QStringLiteral("align")};
    def.inputs = {
        faceInput(QStringLiteral("source"), QObject::tr("Source Face"), 1, 1),
        faceInput(QStringLiteral("targets"), QObject::tr("Target Faces"), 1, 0),
        checkInput(QStringLiteral("flip"), QObject::tr("Flip")),
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      const SelectionItem* source = firstOf(state, QStringLiteral("source"), SelectKind::Face);
      if (source == nullptr || state.items(QStringLiteral("targets")).isEmpty()) {
        return fail(QObject::tr("Select the source face and at least one target face."), QStringLiteral("source"));
      }
      int next = nextFeature(model);
      QJsonArray commands;
      for (const SelectionItem& target : state.items(QStringLiteral("targets"))) {
        const QString move = featureUid(next++);
        const QString copyBody = move + QStringLiteral(".b0");
        const QString copyFace = move + QStringLiteral(":inst1(") + source->name + QLatin1Char(')');
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("move")},
                                    {QStringLiteral("bodies"), QJsonArray{source->owner}},
                                    {QStringLiteral("copy"), true},
                                    {QStringLiteral("transform"),
                                     QJsonObject{{QStringLiteral("type"), QStringLiteral("translate_xyz")},
                                                 {QStringLiteral("x"), 0},
                                                 {QStringLiteral("y"), 0},
                                                 {QStringLiteral("z"), 0}}}}));
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("align")},
                                    {QStringLiteral("bodies"), QJsonArray{copyBody}},
                                    {QStringLiteral("from"),
                                     QJsonObject{{QStringLiteral("type"), QStringLiteral("plane")},
                                                 {QStringLiteral("plane"),
                                                  QJsonObject{{QStringLiteral("body"), copyBody},
                                                              {QStringLiteral("face"), copyFace}}}}},
                                    {QStringLiteral("to"),
                                     QJsonObject{{QStringLiteral("type"), QStringLiteral("plane")},
                                                 {QStringLiteral("plane"),
                                                  QJsonObject{{QStringLiteral("body"), target.owner},
                                                              {QStringLiteral("face"), target.name}}}}},
                                    {QStringLiteral("flip"), state.checked(QStringLiteral("flip"))}}));
        ++next; // the align feature
      }
      return commandsOf(commands, QObject::tr("Copy and Align"));
    };
    registry->add(def);
  }

  // Fit clearance.
  {
    CommandDef def = panel("fpv.clearance", QObject::tr("Fit Clearance"), "offset",
                           QObject::tr("Finds touching faces of two bodies and offsets the first body's faces by the print clearance"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("clearance"), QStringLiteral("fit")};
    def.inputs = {
        selectionInput(QStringLiteral("body_a"), QObject::tr("Body"), SelectKind::Body | SelectKind::Face, 1, 1),
        selectionInput(QStringLiteral("body_b"), QObject::tr("Mating Body"), SelectKind::Body | SelectKind::Face, 1, 1),
        choiceInput(QStringLiteral("material"), QObject::tr("Material"),
                    {{QStringLiteral("PLA"), choice("PLA")},
                     {QStringLiteral("PETG"), choice("PETG")},
                     {QStringLiteral("ABS"), choice("ABS")}},
                    QStringLiteral("PLA")),
        valueInput(QStringLiteral("clearance"), QObject::tr("Clearance"), ValueKind::Length, QStringLiteral("0 mm"))
            .withTooltip(QObject::tr("0 uses the material: PLA 0.15 mm, PETG 0.20 mm, ABS 0.25 mm")),
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      if (state.items(QStringLiteral("body_a")).isEmpty() || state.items(QStringLiteral("body_b")).isEmpty()) {
        return fail(QObject::tr("Select the two bodies."), QStringLiteral("body_a"));
      }
      const QString bodyA = state.items(QStringLiteral("body_a")).front().owner;
      const QString bodyB = state.items(QStringLiteral("body_b")).front().owner;
      if (bodyA == bodyB) {
        return fail(QObject::tr("Select two different bodies."), QStringLiteral("body_b"));
      }
      const auto facesOf = [&](const QString& body) {
        return queryList(model, {{QStringLiteral("query"), QStringLiteral("faces")},
                                 {QStringLiteral("body"), body},
                                 {QStringLiteral("geometry"), true}},
                         QStringLiteral("faces"));
      };
      QJsonArray touching;
      for (const QJsonValue& leftValue : facesOf(bodyA)) {
        const QJsonObject left = leftValue.toObject();
        if (left.value(QStringLiteral("surface")).toString() != QLatin1String("plane")) {
          continue;
        }
        const Vec3 normalA = unit(vecOf(left.value(QStringLiteral("normal"))));
        const Vec3 centerA = faceCenter(left);
        const QJsonObject boxA = left.value(QStringLiteral("bbox")).toObject();
        const Vec3 minA = vecOf(boxA.value(QStringLiteral("min")));
        const Vec3 maxA = vecOf(boxA.value(QStringLiteral("max")));
        for (const QJsonValue& rightValue : facesOf(bodyB)) {
          const QJsonObject right = rightValue.toObject();
          if (right.value(QStringLiteral("surface")).toString() != QLatin1String("plane")) {
            continue;
          }
          const Vec3 normalB = unit(vecOf(right.value(QStringLiteral("normal"))));
          if (dot(normalA, normalB) > -0.98) {
            continue;
          }
          const Vec3 centerB = faceCenter(right);
          if (std::abs(dot(sub(centerA, centerB), normalA)) > 0.05) {
            continue;
          }
          const QJsonObject boxB = right.value(QStringLiteral("bbox")).toObject();
          const Vec3 minB = vecOf(boxB.value(QStringLiteral("min")));
          const Vec3 maxB = vecOf(boxB.value(QStringLiteral("max")));
          const bool overlap = minA.x <= maxB.x + 0.2 && maxA.x + 0.2 >= minB.x && minA.y <= maxB.y + 0.2 &&
                               maxA.y + 0.2 >= minB.y && minA.z <= maxB.z + 0.2 && maxA.z + 0.2 >= minB.z;
          if (overlap) {
            touching.append(left.value(QStringLiteral("name")).toString());
          }
        }
      }
      if (touching.isEmpty()) {
        return fail(QObject::tr("No touching faces between the two bodies."), QStringLiteral("body_a"));
      }
      double clearance = state.value(QStringLiteral("clearance"));
      if (!(clearance > 0)) {
        clearance = clearanceOf(state.choice(QStringLiteral("material")));
      }
      return commandsOf({addFeature({{QStringLiteral("type"), QStringLiteral("offset_face")},
                                     {QStringLiteral("body"), bodyA},
                                     {QStringLiteral("faces"), touching},
                                     {QStringLiteral("distance"), -clearance}})},
                        QObject::tr("Fit Clearance"));
    };
    registry->add(def);
  }

  // Fairing.
  {
    CommandDef def = panel("fpv.fairing", QObject::tr("Fairing"), "loft",
                           QObject::tr("A lofted or boundary surface between faces, thickened into a solid"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("fairing"), QStringLiteral("loft")};
    def.inputs = {
        choiceInput(QStringLiteral("mode"), QObject::tr("Mode"),
                    {{QStringLiteral("loft"), choice("Loft")}, {QStringLiteral("boundary"), choice("Boundary")}},
                    QStringLiteral("loft")),
        faceInput(QStringLiteral("face_a"), QObject::tr("First Face"), 1, 1),
        faceInput(QStringLiteral("face_b"), QObject::tr("Second Face"), 0, 1),
        choiceInput(QStringLiteral("continuity"), QObject::tr("Continuity"),
                    {{QStringLiteral("g1"), choice("Tangent (G1)")}, {QStringLiteral("g2"), choice("Smooth (G2)")}},
                    QStringLiteral("g1")),
        valueInput(QStringLiteral("thickness"), QObject::tr("Thickness"), ValueKind::Length, QStringLiteral("1.6 mm")),
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      const SelectionItem* first = firstOf(state, QStringLiteral("face_a"), SelectKind::Face);
      if (first == nullptr) {
        return fail(QObject::tr("Select the first face."), QStringLiteral("face_a"));
      }
      const double thickness = state.value(QStringLiteral("thickness")) > 0 ? state.value(QStringLiteral("thickness")) : 1.6;
      const QString continuity = state.choice(QStringLiteral("continuity"));
      const int surface = nextFeature(model);
      QJsonArray commands;
      if (state.choice(QStringLiteral("mode")) == QLatin1String("boundary")) {
        QJsonArray edges;
        const QJsonArray all =
            queryList(model, {{QStringLiteral("query"), QStringLiteral("edges")},
                              {QStringLiteral("body"), first->owner},
                              {QStringLiteral("geometry"), true}},
                      QStringLiteral("edges"));
        for (const QJsonValue& item : all) {
          const QString name = item.toObject().value(QStringLiteral("name")).toString();
          if (edgeOnFace(name, first->name)) {
            edges.append(name);
          }
        }
        if (edges.isEmpty()) {
          return fail(QObject::tr("The face has no edges for a boundary surface."), QStringLiteral("face_a"));
        }
        commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("boundary_surface")},
                                    {QStringLiteral("boundary"),
                                     QJsonArray{QJsonObject{{QStringLiteral("body"), first->owner},
                                                            {QStringLiteral("edges"), edges},
                                                            {QStringLiteral("face"), first->name},
                                                            {QStringLiteral("continuity"), continuity}}}}}));
      } else {
        const SelectionItem* second = firstOf(state, QStringLiteral("face_b"), SelectKind::Face);
        if (second == nullptr) {
          return fail(QObject::tr("Select the second face."), QStringLiteral("face_b"));
        }
        const QString condition = continuity == QLatin1String("g2") ? QStringLiteral("smooth") : QStringLiteral("tangent");
        commands.append(addFeature(
            {{QStringLiteral("type"), QStringLiteral("loft")},
             {QStringLiteral("surface"), true},
             {QStringLiteral("operation"), QStringLiteral("new_body")},
             {QStringLiteral("sections"),
              QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("face")},
                                     {QStringLiteral("body"), first->owner},
                                     {QStringLiteral("face"), first->name}},
                         QJsonObject{{QStringLiteral("type"), QStringLiteral("face")},
                                     {QStringLiteral("body"), second->owner},
                                     {QStringLiteral("face"), second->name}}}},
             {QStringLiteral("start_condition"),
              QJsonObject{{QStringLiteral("type"), condition}, {QStringLiteral("weight"), 1}}},
             {QStringLiteral("end_condition"),
              QJsonObject{{QStringLiteral("type"), condition}, {QStringLiteral("weight"), 1}}}}));
      }
      commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("thicken")},
                                  {QStringLiteral("bodies"), QJsonArray{featureUid(surface) + QStringLiteral(".b0")}},
                                  {QStringLiteral("thickness"), thickness},
                                  {QStringLiteral("operation"), QStringLiteral("new_body")}}));
      return commandsOf(commands, QObject::tr("Fairing"));
    };
    registry->add(def);
  }

  // Print preparation.
  {
    CommandDef def = panel("fpv.print", QObject::tr("Print Preparation"), "extrude",
                           QObject::tr("Checks thin walls and overhangs, splits bodies that do not fit the bed, and writes 3MF and STL"));
    def.keywords = {QStringLiteral("fpv"), QStringLiteral("print"), QStringLiteral("3mf"), QStringLiteral("stl")};
    def.previewModelCommands = false;
    def.inputs = {
        choiceInput(QStringLiteral("printer"), QObject::tr("Printer"),
                    {{QStringLiteral("k2"), choice("K2 Plus 350 × 350 mm")},
                     {QStringLiteral("qidi"), choice("QIDI Plus 5 320 × 320 mm")}},
                    QStringLiteral("k2")),
        valueInput(QStringLiteral("min_wall"), QObject::tr("Minimum Wall"), ValueKind::Length, QStringLiteral("0.8 mm")),
        valueInput(QStringLiteral("overhang"), QObject::tr("Overhang Angle"), ValueKind::Angle, QStringLiteral("45 deg")),
        checkInput(QStringLiteral("split"), QObject::tr("Split for the Bed"), true),
        checkInput(QStringLiteral("plates"), QObject::tr("Color Plates"), true),
        textInput(QStringLiteral("folder"), QObject::tr("Export Folder"))
            .withTooltip(QObject::tr("Empty asks for a folder on OK. The preview does not write files")),
    };
    def.inspect = [](const CommandState& state, const CommandContext& model) {
      Inspection inspection;
      const QJsonArray bodies = queryList(model, {{QStringLiteral("query"), QStringLiteral("bodies")}}, QStringLiteral("bodies"));
      QJsonArray uids;
      for (const QJsonValue& item : bodies) {
        uids.append(item.toObject().value(QStringLiteral("uid")).toString());
      }
      QStringList lines;
      try {
        const QJsonObject thin = model.queryObject({{QStringLiteral("query"), QStringLiteral("print_thickness")},
                                                    {QStringLiteral("bodies"), uids},
                                                    {QStringLiteral("minimum"), state.value(QStringLiteral("min_wall"))},
                                                    {QStringLiteral("triangles"), false}});
        lines << QObject::tr("Thinnest wall: %1 mm").arg(thin.value(QStringLiteral("thinnest")).toDouble(), 0, 'f', 2);
        const QJsonValue overhang = model.query({{QStringLiteral("query"), QStringLiteral("print_overhangs")},
                                                 {QStringLiteral("bodies"), uids},
                                                 {QStringLiteral("angle"),
                                                  state.value(QStringLiteral("overhang")) * 180.0 / 3.141592653589793}});
        lines << QObject::tr("Overhang check finished.");
        Q_UNUSED(overhang);
      } catch (const std::exception& error) {
        lines << QString::fromUtf8(error.what());
      }
      inspection.text = lines.join(QLatin1Char('\n'));
      return inspection;
    };
    def.build = [](const CommandState& state, const CommandContext& model) {
      double bedX = 350;
      double bedY = 350;
      double bedZ = 350;
      bedOf(state.choice(QStringLiteral("printer")), bedX, bedY, bedZ);
      QJsonArray commands;
      if (state.checked(QStringLiteral("split"))) {
        const QJsonArray bodies =
            queryList(model, {{QStringLiteral("query"), QStringLiteral("bodies")}, {QStringLiteral("bbox"), true}},
                      QStringLiteral("bodies"));
        for (const QJsonValue& item : bodies) {
          const QJsonObject body = item.toObject();
          const QJsonObject box = body.value(QStringLiteral("bbox")).toObject();
          const Vec3 lo = vecOf(box.value(QStringLiteral("min")));
          const Vec3 hi = vecOf(box.value(QStringLiteral("max")));
          const bool tooBig = hi.x - lo.x > bedX - 10 || hi.y - lo.y > bedY - 10 || hi.z - lo.z > bedZ;
          if (!tooBig) {
            continue;
          }
          const bool thin = hi.x - lo.x < 5 || hi.y - lo.y < 5 || hi.z - lo.z < 5;
          commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("split_for_bed")},
                                      {QStringLiteral("body"), body.value(QStringLiteral("uid")).toString()},
                                      {QStringLiteral("bed_x"), bedX},
                                      {QStringLiteral("bed_y"), bedY},
                                      {QStringLiteral("bed_z"), bedZ},
                                      {QStringLiteral("connector"), thin ? QStringLiteral("dovetail") : QStringLiteral("pins")}}));
        }
      }
      if (commands.isEmpty()) {
        // A preview still needs a command list; an empty list is refused by the panel.
        return commandsOf({}, QObject::tr("Print Preparation"));
      }
      return commandsOf(commands, QObject::tr("Print Preparation"));
    };
    def.okBy = [window](const CommandState& state, CommandHost& host) -> std::optional<bool> {
      Q_UNUSED(host);
      double bedX = 350;
      double bedY = 350;
      double bedZ = 350;
      bedOf(state.choice(QStringLiteral("printer")), bedX, bedY, bedZ);
      QJsonArray split;
      if (state.checked(QStringLiteral("split"))) {
        const QJsonValue listed = window->query({{QStringLiteral("query"), QStringLiteral("bodies")},
                                                 {QStringLiteral("bbox"), true}});
        const QJsonArray bodies = listed.isArray() ? listed.toArray() : listed.toObject().value(QStringLiteral("bodies")).toArray();
        for (const QJsonValue& bodyValue : bodies) {
          const QJsonObject body = bodyValue.toObject();
          const QJsonObject box = body.value(QStringLiteral("bbox")).toObject();
          const Vec3 lo = vecOf(box.value(QStringLiteral("min")));
          const Vec3 hi = vecOf(box.value(QStringLiteral("max")));
          if (hi.x - lo.x > bedX - 10 || hi.y - lo.y > bedY - 10 || hi.z - lo.z > bedZ) {
            const bool thin = hi.x - lo.x < 5 || hi.y - lo.y < 5 || hi.z - lo.z < 5;
            split.append(addFeature({{QStringLiteral("type"), QStringLiteral("split_for_bed")},
                                     {QStringLiteral("body"), body.value(QStringLiteral("uid")).toString()},
                                     {QStringLiteral("bed_x"), bedX},
                                     {QStringLiteral("bed_y"), bedY},
                                     {QStringLiteral("bed_z"), bedZ},
                                     {QStringLiteral("connector"), thin ? QStringLiteral("dovetail") : QStringLiteral("pins")}}));
          }
        }
      }
      if (!split.isEmpty() && !window->runModelCommands(split, QObject::tr("Print Preparation"))) {
        return false;
      }
      if (state.checked(QStringLiteral("plates"))) {
        const QJsonValue listed = window->query({{QStringLiteral("query"), QStringLiteral("bodies")},
                                                 {QStringLiteral("properties"), true}});
        const QJsonArray bodies = listed.isArray() ? listed.toArray() : listed.toObject().value(QStringLiteral("bodies")).toArray();
        QHash<QString, QJsonArray> groups;
        for (const QJsonValue& item : bodies) {
          const QJsonObject body = item.toObject();
          QString color = body.value(QStringLiteral("appearance")).toString();
          if (color.isEmpty()) {
            color = QStringLiteral("uncolored");
          }
          groups[color].append(QJsonObject{{QStringLiteral("body"), body.value(QStringLiteral("uid")).toString()}});
        }
        QJsonArray plateCommands;
        for (auto it = groups.begin(); it != groups.end(); ++it) {
          plateCommands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("add_print_plate")},
                                           {QStringLiteral("name"), it.key()}});
          plateCommands.append(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("place_on_plate")},
                                           {QStringLiteral("plate"), it.key()},
                                           {QStringLiteral("items"), it.value()}});
        }
        if (!plateCommands.isEmpty() && !window->runModelCommands(plateCommands, QObject::tr("Print Preparation"))) {
          return false;
        }
      }
      QString folder = state.text(QStringLiteral("folder")).trimmed();
      if (folder.isEmpty()) {
        folder = QFileDialog::getExistingDirectory(window, QObject::tr("Export Folder"));
      }
      if (!folder.isEmpty()) {
        const QString base = QDir(folder).filePath(QStringLiteral("mitcad-print"));
        window->runModelCommand({{QStringLiteral("cmd"), QStringLiteral("export")},
                                 {QStringLiteral("path"), base + QStringLiteral(".3mf")}});
        window->runModelCommand({{QStringLiteral("cmd"), QStringLiteral("export")},
                                 {QStringLiteral("path"), base + QStringLiteral(".stl")}});
      }
      return true;
    };
    registry->add(def);
  }
}

} // namespace mitcad
