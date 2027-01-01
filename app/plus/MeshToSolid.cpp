// SPDX-License-Identifier: MIT
#include "MeshToSolid.hpp"

#include <algorithm>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "../MainWindow.hpp"
#include "../framework/Command.hpp"
#include "../framework/CommandRegistry.hpp"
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

QString newestMesh(MainWindow* window, const QString& except) {
  QString found = except;
  const QJsonValue bodies = window->query({{QStringLiteral("query"), QStringLiteral("bodies")}});
  const QJsonArray list =
      bodies.isArray() ? bodies.toArray() : bodies.toObject().value(QStringLiteral("bodies")).toArray();
  for (const QJsonValue& item : list) {
    const QString uid = item.toObject().value(QStringLiteral("uid")).toString();
    if (uid.isEmpty() || uid == except) {
      continue;
    }
    const QJsonValue stats =
        window->query({{QStringLiteral("query"), QStringLiteral("mesh_stats")}, {QStringLiteral("body"), uid}});
    if (stats.isObject() && stats.toObject().contains(QStringLiteral("triangles"))) {
      found = uid;
    }
  }
  return found;
}

}  // namespace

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
  const QJsonObject stats =
      window->query({{QStringLiteral("query"), QStringLiteral("mesh_stats")}, {QStringLiteral("body"), body}})
          .toObject();
  const int triangles = stats.value(QStringLiteral("triangles")).toInt();

  QDialog dialog(window);
  dialog.setWindowTitle(QObject::tr("Mesh to Solid"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* form = new QFormLayout();
  auto* method = new QComboBox(&dialog);
  method->addItem(QObject::tr("Standard"), QStringLiteral("standard"));
  method->addItem(QObject::tr("Reconstruct"), QStringLiteral("reconstruct"));
  method->setCurrentIndex(1);
  auto* tolerance = new QDoubleSpinBox(&dialog);
  tolerance->setRange(0.000001, 1.0);
  tolerance->setDecimals(4);
  tolerance->setValue(0.05);
  tolerance->setSuffix(QObject::tr(" mm"));
  auto* angle = new QDoubleSpinBox(&dialog);
  angle->setRange(0.1, 30.0);
  angle->setDecimals(2);
  angle->setValue(0.5);
  angle->setSuffix(QObject::tr(" deg"));
  auto* repair = new QCheckBox(QObject::tr("Repair mesh first"), &dialog);
  repair->setChecked(true);
  auto* replace = new QCheckBox(QObject::tr("Replace source mesh"), &dialog);
  replace->setChecked(true);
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
  form->addRow(QObject::tr("Method"), method);
  form->addRow(QObject::tr("Tolerance"), tolerance);
  form->addRow(QObject::tr("Merge angle"), angle);
  form->addRow(QString(), repair);
  form->addRow(QString(), replace);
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
    QProgressDialog progress(QObject::tr("Converting mesh…"), QObject::tr("Cancel"), 0, 4, &dialog);
    progress.setWindowModality(Qt::WindowModal);
    progress.setValue(0);
    if (previewed) {
      window->undoLastChange();
      previewed = false;
    }

    QString source = body;
    if (repair->isChecked()) {
      progress.setLabelText(QObject::tr("Repairing mesh…"));
      progress.setValue(1);
      QJsonObject repaired;
      if (!window->runModelCommand(addFeature({{QStringLiteral("type"), QStringLiteral("mesh_repair")},
                                               {QStringLiteral("body"), body},
                                               {QStringLiteral("tolerance"), tolerance->value()},
                                               {QStringLiteral("max_hole"), std::max(1.0, tolerance->value() * 100.0)}}),
                                   &repaired)) {
        window->showError(QObject::tr("Mesh repair failed."));
        return false;
      }
      previewed = true;
      source = newestMesh(window, body);
    }

    progress.setLabelText(QObject::tr("Fitting surfaces…"));
    progress.setValue(2);
    const bool reconstruct = method->currentData().toString() == QLatin1String("reconstruct");
    bool converted = false;
    if (reconstruct) {
      QJsonObject result;
      if (window->runModelCommand(addFeature({{QStringLiteral("type"), QStringLiteral("mesh_convert")},
                                              {QStringLiteral("body"), source},
                                              {QStringLiteral("mode"), QStringLiteral("reconstruct")},
                                              {QStringLiteral("tolerance"), tolerance->value()},
                                              {QStringLiteral("angle"), QStringLiteral("%1 deg").arg(angle->value())}}),
                                  &result)) {
        converted = true;
      }
    } else {
      QJsonObject analytic;
      if (window->runModelCommand(addFeature({{QStringLiteral("type"), QStringLiteral("mesh_convert")},
                                              {QStringLiteral("body"), source},
                                              {QStringLiteral("tolerance"), tolerance->value()}}),
                                  &analytic)) {
        converted = true;
      }
    }
    if (!converted) {
      progress.setLabelText(QObject::tr("Building faceted solid…"));
      QJsonObject faceted;
      if (!window->runModelCommand(
              addFeature({{QStringLiteral("type"), QStringLiteral("mesh_convert")},
                          {QStringLiteral("body"), source},
                          {QStringLiteral("mode"), QStringLiteral("faceted")},
                          {QStringLiteral("tolerance"), tolerance->value()},
                          {QStringLiteral("angle"), QStringLiteral("%1 deg").arg(angle->value())}}),
              &faceted)) {
        if (previewed) {
          window->undoLastChange();
        }
        previewed = false;
        window->showError(QObject::tr("The mesh could not be converted to a solid."));
        return false;
      }
      if (reconstruct) {
        report->setText(QObject::tr("Reconstruct could not close the solid, so the mesh was kept as planar facets."));
      }
    }
    previewed = true;
    progress.setValue(3);
    if (!replace->isChecked()) {
      window->runModelCommand({{QStringLiteral("cmd"), QStringLiteral("set_body_visible")},
                               {QStringLiteral("uid"), body},
                               {QStringLiteral("visible"), true}});
    }
    window->runModelCommand(
        {{QStringLiteral("cmd"), QStringLiteral("merge_undo")}, {QStringLiteral("label"), QObject::tr("Mesh to Solid")}});
    progress.setValue(4);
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

}  // namespace mitcad
