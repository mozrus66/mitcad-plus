// SPDX-License-Identifier: MIT
#include "MeshToSolid.hpp"

#include <algorithm>

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <cmath>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QVector>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "../MainWindow.hpp"
#include "../framework/Command.hpp"
#include "../framework/CommandRegistry.hpp"
#include "../framework/Language.hpp"
#include "../framework/Selection.hpp"

namespace mitcad {
namespace {

QString selectedMesh(const MainWindow& window) {
  for (const SelectionItem& item : window.selection()) {
    if (item.kind == SelectKind::Body || item.kind == SelectKind::Face) {
      const QJsonValue stats = window.query(
          {{QStringLiteral("query"), QStringLiteral("mesh_stats")}, {QStringLiteral("body"), item.owner}});
      if (stats.isObject() && !stats.toObject().contains(QStringLiteral("error"))) {
        return item.owner;
      }
    }
  }
  return {};
}

QJsonObject addFeature(const QJsonObject& def) {
  return QJsonObject{{QStringLiteral("cmd"), QStringLiteral("add_feature")}, {QStringLiteral("def"), def}};
}

struct Point {
  double x = 0;
  double y = 0;
  double z = 0;
};

QVector<Point> meshPoints(MainWindow* window, const QString& body, int triangles) {
  QJsonArray numbers;
  for (int i = 0; i < triangles; ++i) {
    numbers.append(i);
  }
  QJsonValue answer = window->query({{QStringLiteral("query"), QStringLiteral("mesh_triangles")},
                                     {QStringLiteral("body"), body},
                                     {QStringLiteral("triangles"), numbers}});
  QJsonArray list = answer.toObject().value(QStringLiteral("triangles")).toArray();
  if (list.isEmpty() && triangles > 0) {
    numbers = QJsonArray();
    for (int i = 1; i <= triangles; ++i) {
      numbers.append(i);
    }
    answer = window->query({{QStringLiteral("query"), QStringLiteral("mesh_triangles")},
                            {QStringLiteral("body"), body},
                            {QStringLiteral("triangles"), numbers}});
    list = answer.toObject().value(QStringLiteral("triangles")).toArray();
  }
  QVector<Point> points;
  for (const QJsonValue& item : list) {
    for (const QJsonValue& corner : item.toObject().value(QStringLiteral("corners")).toArray()) {
      const QJsonArray xyz = corner.toArray();
      if (xyz.size() >= 3) {
        points.append(Point{xyz.at(0).toDouble(), xyz.at(1).toDouble(), xyz.at(2).toDouble()});
      }
    }
  }
  return points;
}

bool fitSphere(const QVector<Point>& points, double tolerance, Point* center, double* radius) {
  if (points.size() < 12) {
    return false;
  }
  Point sum;
  for (const Point& point : points) {
    sum.x += point.x;
    sum.y += point.y;
    sum.z += point.z;
  }
  center->x = sum.x / points.size();
  center->y = sum.y / points.size();
  center->z = sum.z / points.size();
  double total = 0;
  for (const Point& point : points) {
    total += std::hypot(point.x - center->x, point.y - center->y, point.z - center->z);
  }
  *radius = total / points.size();
  if (*radius <= tolerance) {
    return false;
  }
  for (const Point& point : points) {
    const double distance = std::hypot(point.x - center->x, point.y - center->y, point.z - center->z);
    if (std::abs(distance - *radius) > tolerance) {
      return false;
    }
  }
  return true;
}

bool fitCylinderOrCone(const QVector<Point>& points, double tolerance, bool cone, Point* origin, double* radius,
                       double* topRadius, double* height) {
  if (points.size() < 12) {
    return false;
  }
  double zMin = points.first().z;
  double zMax = points.first().z;
  for (const Point& point : points) {
    zMin = std::min(zMin, point.z);
    zMax = std::max(zMax, point.z);
  }
  *height = zMax - zMin;
  if (*height <= tolerance) {
    return false;
  }
  double cx = 0;
  double cy = 0;
  for (const Point& point : points) {
    cx += point.x;
    cy += point.y;
  }
  cx /= points.size();
  cy /= points.size();
  origin->x = cx;
  origin->y = cy;
  origin->z = zMin;
  auto radiusAt = [&](double z) {
    double total = 0;
    int count = 0;
    for (const Point& point : points) {
      if (std::abs(point.z - z) <= std::max(tolerance, *height * 0.02)) {
        total += std::hypot(point.x - cx, point.y - cy);
        ++count;
      }
    }
    return count == 0 ? -1.0 : total / count;
  };
  const double bottom = radiusAt(zMin);
  const double top = radiusAt(zMax);
  if (bottom <= tolerance || top < 0) {
    return false;
  }
  if (!cone && std::abs(bottom - top) > tolerance) {
    return false;
  }
  if (cone && std::abs(bottom - top) <= tolerance) {
    return false;
  }
  *radius = bottom;
  *topRadius = cone ? top : bottom;
  for (const Point& point : points) {
    const double t = (point.z - zMin) / *height;
    const double expected = *radius + (*topRadius - *radius) * t;
    const double radial = std::hypot(point.x - cx, point.y - cy);
    const bool onCap = std::abs(point.z - zMin) <= tolerance || std::abs(point.z - zMax) <= tolerance;
    if (onCap) {
      if (radial > expected + tolerance) {
        return false;
      }
    } else if (std::abs(radial - expected) > tolerance) {
      return false;
    }
  }
  return true;
}

bool createRecognizedSolid(MainWindow* window, const QString& meshBody, double tolerance) {
  const QJsonObject stats = window->query({{QStringLiteral("query"), QStringLiteral("mesh_stats")},
                                           {QStringLiteral("body"), meshBody}})
                                .toObject();
  const QVector<Point> points = meshPoints(window, meshBody, stats.value(QStringLiteral("triangles")).toInt());
  QJsonObject def;
  Point center;
  double radius = 0;
  double topRadius = 0;
  double height = 0;
  if (fitSphere(points, tolerance, &center, &radius)) {
    def = QJsonObject{{QStringLiteral("type"), QStringLiteral("sphere")},
                      {QStringLiteral("plane"),
                       QJsonObject{{QStringLiteral("origin"), QJsonArray{center.x, center.y, center.z - radius}},
                                   {QStringLiteral("normal"), QJsonArray{0, 0, 1}},
                                   {QStringLiteral("x_axis"), QJsonArray{1, 0, 0}}}},
                      {QStringLiteral("center"), QJsonArray{0, 0}},
                      {QStringLiteral("diameter"), radius * 2},
                      {QStringLiteral("operation"), QStringLiteral("new_body")}};
  } else if (fitCylinderOrCone(points, tolerance, false, &center, &radius, &topRadius, &height)) {
    def = QJsonObject{{QStringLiteral("type"), QStringLiteral("cylinder")},
                      {QStringLiteral("plane"),
                       QJsonObject{{QStringLiteral("origin"), QJsonArray{center.x, center.y, center.z}},
                                   {QStringLiteral("normal"), QJsonArray{0, 0, 1}},
                                   {QStringLiteral("x_axis"), QJsonArray{1, 0, 0}}}},
                      {QStringLiteral("center"), QJsonArray{0, 0}},
                      {QStringLiteral("diameter"), radius * 2},
                      {QStringLiteral("height"), height},
                      {QStringLiteral("operation"), QStringLiteral("new_body")}};
  } else if (fitCylinderOrCone(points, tolerance, true, &center, &radius, &topRadius, &height)) {
    def = QJsonObject{{QStringLiteral("type"), QStringLiteral("cone")},
                      {QStringLiteral("plane"),
                       QJsonObject{{QStringLiteral("origin"), QJsonArray{center.x, center.y, center.z}},
                                   {QStringLiteral("normal"), QJsonArray{0, 0, 1}},
                                   {QStringLiteral("x_axis"), QJsonArray{1, 0, 0}}}},
                      {QStringLiteral("center"), QJsonArray{0, 0}},
                      {QStringLiteral("radius"), radius},
                      {QStringLiteral("top_radius"), topRadius},
                      {QStringLiteral("height"), height},
                      {QStringLiteral("operation"), QStringLiteral("new_body")}};
  } else {
    return false;
  }
  QJsonObject result;
  if (!window->runModelCommand(addFeature(def), &result)) {
    return false;
  }
  window->runModelCommand({{QStringLiteral("cmd"), QStringLiteral("set_body_visible")},
                           {QStringLiteral("uid"), meshBody},
                           {QStringLiteral("visible"), false}});
  return true;
}

} // namespace

void registerMeshToSolid(MainWindow* window) {
  CommandDef def;
  def.id = QStringLiteral("plugin.mesh2solid.convert");
  def.name = QObject::tr("Mesh to Solid");
  def.icon = QStringLiteral("convert-mesh");
  def.tooltip = QObject::tr("Repairs a mesh and converts it to a solid body");
  def.kind = CommandDef::Kind::Action;
  def.mode = CommandDef::Mode::Model;
  def.keywords = {QStringLiteral("mesh"), QStringLiteral("solid"), QStringLiteral("stl"), QStringLiteral("plugin")};
  def.run = [window] { runMeshToSolid(window); };
  window->commands()->add(def);
}

void runMeshToSolid(MainWindow* window) {
  const QString body = selectedMesh(*window);
  if (body.isEmpty()) {
    window->showHint(QObject::tr("Select a mesh body to convert."));
    return;
  }
  const QJsonObject stats = window->query({{QStringLiteral("query"), QStringLiteral("mesh_stats")},
                                           {QStringLiteral("body"), body}})
                                .toObject();
  const int triangles = stats.value(QStringLiteral("triangles")).toInt();

  QDialog dialog(window);
  dialog.setWindowTitle(QObject::tr("Mesh to Solid"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* form = new QFormLayout();
  auto* tolerance = new QDoubleSpinBox(&dialog);
  tolerance->setRange(0.000001, 1.0);
  tolerance->setDecimals(4);
  tolerance->setValue(0.01);
  tolerance->setSuffix(QObject::tr(" mm"));
  auto* angle = new QDoubleSpinBox(&dialog);
  angle->setRange(0.1, 30.0);
  angle->setDecimals(2);
  angle->setValue(0.5);
  angle->setSuffix(QObject::tr(" deg"));
  auto* analytic = new QCheckBox(QObject::tr("Recognize cylinders, cones and spheres"), &dialog);
  analytic->setChecked(true);
  auto* faceLimit = new QSpinBox(&dialog);
  faceLimit->setRange(100, 500000);
  faceLimit->setValue(20000);
  auto* report = new QLabel(&dialog);
  report->setWordWrap(true);
  report->setText(QObject::tr("Mesh: %1 triangles, %2 open edges, %3 non-manifold edges, %4 holes.")
                      .arg(triangles)
                      .arg(stats.value(QStringLiteral("open_edges")).toInt())
                      .arg(stats.value(QStringLiteral("non_manifold_edges")).toInt())
                      .arg(stats.value(QStringLiteral("holes")).toInt()));
  form->addRow(QObject::tr("Tolerance"), tolerance);
  form->addRow(QObject::tr("Merge angle"), angle);
  form->addRow(QString(), analytic);
  form->addRow(QObject::tr("Warn above triangle count"), faceLimit);
  layout->addLayout(form);
  layout->addWidget(report);
  auto* preview = new QPushButton(QObject::tr("Preview"), &dialog);
  layout->addWidget(preview);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

  bool previewed = false;
  const auto commandsFor = [&](const QString& meshBody) {
    QJsonArray commands;
    commands.append(addFeature({{QStringLiteral("type"), QStringLiteral("mesh_repair")},
                                {QStringLiteral("body"), meshBody},
                                {QStringLiteral("tolerance"), tolerance->value()},
                                {QStringLiteral("max_hole"), std::max(1.0, tolerance->value() * 100.0)}}));
    return commands;
  };

  const auto convert = [&](bool commit) {
    if (triangles > faceLimit->value()) {
      const auto answer = QMessageBox::warning(
          &dialog, QObject::tr("Mesh to Solid"),
          QObject::tr("This mesh has %1 triangles, more than the warning limit %2. Convert it anyway?")
              .arg(triangles)
              .arg(faceLimit->value()),
          QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
      if (answer != QMessageBox::Yes) {
        return false;
      }
    }
    QProgressDialog progress(QObject::tr("Converting mesh…"), QObject::tr("Cancel"), 0, 3, &dialog);
    progress.setWindowModality(Qt::WindowModal);
    progress.setValue(0);
    if (previewed) {
      window->undoLastChange();
      previewed = false;
    }
    progress.setValue(1);
    QJsonArray commands = commandsFor(body);
    QJsonObject repaired;
    if (!window->runModelCommand(commands.at(0).toObject(), &repaired)) {
      window->showError(QObject::tr("Mesh repair failed."));
      return false;
    }
    previewed = true;
    progress.setValue(2);
    // The repair adds one feature; its body is the next body of that feature.
    QString repairedBody = body;
    const QJsonValue bodies = window->query({{QStringLiteral("query"), QStringLiteral("bodies")}});
    const QJsonArray list = bodies.isArray() ? bodies.toArray() : bodies.toObject().value(QStringLiteral("bodies")).toArray();
    for (const QJsonValue& item : list) {
      const QString uid = item.toObject().value(QStringLiteral("uid")).toString();
      if (uid.isEmpty() || uid == body) {
        continue;
      }
      const QJsonValue stats = window->query(
          {{QStringLiteral("query"), QStringLiteral("mesh_stats")}, {QStringLiteral("body"), uid}});
      if (stats.isObject() && stats.toObject().contains(QStringLiteral("triangles"))) {
        repairedBody = uid;
      }
    }
    QJsonObject convertDef{{QStringLiteral("type"), QStringLiteral("mesh_convert")},
                           {QStringLiteral("body"), repairedBody},
                           {QStringLiteral("tolerance"), tolerance->value()}};
    bool converted = false;
    if (analytic->isChecked() && createRecognizedSolid(window, repairedBody, tolerance->value())) {
      converted = true;
    }
    if (!converted && analytic->isChecked()) {
      QJsonObject analyticResult;
      if (window->runModelCommand(addFeature(convertDef), &analyticResult)) {
        converted = true;
      } else {
        window->undoLastChange();
      }
    }
    if (!converted) {
      convertDef.insert(QStringLiteral("mode"), QStringLiteral("faceted"));
      convertDef.insert(QStringLiteral("angle"), QStringLiteral("%1 deg").arg(angle->value()));
      QJsonObject facetedResult;
      if (!window->runModelCommand(addFeature(convertDef), &facetedResult)) {
        window->undoLastChange();
        previewed = false;
        window->showError(QObject::tr("The mesh could not be converted to a solid."));
        return false;
      }
    }
    progress.setValue(3);
    window->runModelCommand({{QStringLiteral("cmd"), QStringLiteral("merge_undo")},
                             {QStringLiteral("label"), QObject::tr("Mesh to Solid")}});
    if (!commit) {
      report->setText(QObject::tr("Preview shows the converted solid. OK keeps it; Cancel takes it back."));
    }
    return true;
  };

  QObject::connect(preview, &QPushButton::clicked, &dialog, [&] { convert(false); });
  const int answer = dialog.exec();
  if (answer != QDialog::Accepted) {
    if (previewed) {
      window->undoLastChange();
    }
    window->clearModelPreview();
    return;
  }
  if (!previewed && !convert(true)) {
    return;
  }
  window->showHint(QObject::tr("Converted the mesh to a solid. Undo takes the repair and the conversion back."));
}

} // namespace mitcad
