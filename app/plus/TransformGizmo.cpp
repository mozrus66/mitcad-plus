// SPDX-License-Identifier: MIT
#include "TransformGizmo.hpp"

#include <algorithm>
#include <cmath>

#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>

#include <gp_Pnt.hxx>

#include "../MainWindow.hpp"
#include "../OcctViewer.hpp"
#include "../framework/DocumentSession.hpp"
#include "../framework/Selection.hpp"

namespace mitcad {
namespace {

constexpr double kPi = 3.14159265358979323846;

std::array<double, 3> vec(const QJsonValue& value) {
  const QJsonArray a = value.toArray();
  if (a.size() < 3) {
    return {{0, 0, 0}};
  }
  return {{a.at(0).toDouble(), a.at(1).toDouble(), a.at(2).toDouble()}};
}

std::array<double, 3> cross(const std::array<double, 3>& a, const std::array<double, 3>& b) {
  return {{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}};
}

double dot(const std::array<double, 3>& a, const std::array<double, 3>& b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

std::array<double, 3> unit(std::array<double, 3> v) {
  const double n = std::sqrt(dot(v, v));
  if (n < 1e-12) {
    return {{0, 0, 1}};
  }
  return {{v[0] / n, v[1] / n, v[2] / n}};
}

QJsonArray json3(const std::array<double, 3>& v) {
  return QJsonArray{v[0], v[1], v[2]};
}

double segmentDistance(const QPointF& p, const QPointF& a, const QPointF& b) {
  const QPointF d = b - a;
  const double len2 = QPointF::dotProduct(d, d);
  if (len2 < 1e-6) {
    return QLineF(p, a).length();
  }
  const double t = std::clamp(QPointF::dotProduct(p - a, d) / len2, 0.0, 1.0);
  return QLineF(p, a + d * t).length();
}

} // namespace

TransformGizmo::TransformGizmo(MainWindow* window, OcctViewer* viewer)
    : QWidget(viewer), m_window(window), m_viewer(viewer) {
  setObjectName(QStringLiteral("transformGizmo"));
  // Clicks that miss a handle go through to the view.
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_NoSystemBackground, true);
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  hide();
  if (m_viewer != nullptr) {
    m_viewer->installEventFilter(this);
    followViewer();
  }
}

void TransformGizmo::followViewer() {
  if (m_viewer != nullptr) {
    setGeometry(m_viewer->rect());
    raise();
  }
}

bool TransformGizmo::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_viewer && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
    followViewer();
    update();
  }
  // The overlay lets clicks through, so the handles are hit-tested here.
  if (watched == m_viewer && m_active &&
      (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove ||
       event->type() == QEvent::MouseButtonRelease)) {
    auto* mouse = static_cast<QMouseEvent*>(event);
    const bool busy = m_drag != Handle::None || m_pickingPivot;
    const bool onHandle = hit(mouse->pos()) != Handle::None;
    if (busy || onHandle || (event->type() == QEvent::MouseButtonPress && m_pickingPivot)) {
      if (event->type() == QEvent::MouseButtonPress) {
        mousePressEvent(mouse);
      } else if (event->type() == QEvent::MouseMove) {
        mouseMoveEvent(mouse);
      } else {
        mouseReleaseEvent(mouse);
      }
      return mouse->isAccepted();
    }
  }
  return QWidget::eventFilter(watched, event);
}

void TransformGizmo::setWorldAxes(bool on) {
  m_worldAxes = on;
  rebuildFrame();
  update();
}

void TransformGizmo::toggleWorldAxes() { setWorldAxes(!m_worldAxes); }

void TransformGizmo::beginPivotPick() {
  if (!m_active) {
    return;
  }
  m_pickingPivot = true;
  setCursor(Qt::CrossCursor);
  raise();
  show();
}

void TransformGizmo::refresh() {
  if (m_window == nullptr || m_viewer == nullptr) {
    return;
  }
  // Handles belong to the idle model view, not to a sketch or a command panel.
  if (m_window->documentMode() != DocumentSession::Mode::Idle) {
    m_active = false;
    hide();
    return;
  }
  readTarget();
  if (!m_active) {
    hide();
    return;
  }
  followViewer();
  show();
  raise();
  update();
}

void TransformGizmo::readTarget() {
  m_active = false;
  m_face = false;
  m_body.clear();
  m_faceName.clear();
  const Selection& items = m_window->selection();
  if (items.isEmpty()) {
    return;
  }
  const SelectionItem& first = items.first();
  if (first.kind != SelectKind::Body && first.kind != SelectKind::Face && first.kind != SelectKind::Edge) {
    return;
  }
  for (const SelectionItem& item : items) {
    if (item.owner != first.owner) {
      return;
    }
  }
  m_body = first.owner;
  if (first.kind == SelectKind::Face) {
    m_face = true;
    m_faceName = first.name;
  }

  const QJsonValue bodies = m_window->query(
      {{QStringLiteral("query"), QStringLiteral("bodies")}, {QStringLiteral("properties"), true}});
  std::array<double, 3> lo{{0, 0, 0}};
  std::array<double, 3> hi{{0, 0, 0}};
  bool haveBox = false;
  const auto takeBox = [&](const QJsonObject& body) {
    if (body.value(QStringLiteral("uid")).toString() != m_body) {
      return;
    }
    const QJsonObject box = body.value(QStringLiteral("bbox")).toObject();
    lo = vec(box.value(QStringLiteral("min")));
    hi = vec(box.value(QStringLiteral("max")));
    haveBox = box.contains(QStringLiteral("min"));
  };
  if (bodies.isArray()) {
    for (const QJsonValue& item : bodies.toArray()) {
      takeBox(item.toObject());
    }
  }
  if (haveBox) {
    m_pivot = {{0.5 * (lo[0] + hi[0]), 0.5 * (lo[1] + hi[1]), 0.5 * (lo[2] + hi[2])}};
    const double dx = hi[0] - lo[0];
    const double dy = hi[1] - lo[1];
    const double dz = hi[2] - lo[2];
    m_size = std::max(8.0, 0.35 * std::sqrt(dx * dx + dy * dy + dz * dz));
  }

  m_axisX = {{1, 0, 0}};
  m_axisY = {{0, 1, 0}};
  m_axisZ = {{0, 0, 1}};
  if (m_face && !m_worldAxes) {
    const QJsonValue faces = m_window->query({{QStringLiteral("query"), QStringLiteral("faces")},
                                             {QStringLiteral("body"), m_body},
                                             {QStringLiteral("geometry"), true}});
    const auto consider = [&](const QJsonObject& face) {
      const QJsonArray names = face.value(QStringLiteral("names")).toArray();
      bool match = false;
      for (const QJsonValue& name : names) {
        if (name.toString() == m_faceName) {
          match = true;
        }
      }
      if (!match) {
        return;
      }
      if (face.value(QStringLiteral("surface")).toString() == QLatin1String("plane") &&
          face.contains(QStringLiteral("normal"))) {
        m_axisZ = unit(vec(face.value(QStringLiteral("normal"))));
        const QJsonObject box = face.value(QStringLiteral("bbox")).toObject();
        if (box.contains(QStringLiteral("min"))) {
          const auto a = vec(box.value(QStringLiteral("min")));
          const auto b = vec(box.value(QStringLiteral("max")));
          m_pivot = {{0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1]), 0.5 * (a[2] + b[2])}};
        }
      }
    };
    if (faces.isArray()) {
      for (const QJsonValue& item : faces.toArray()) {
        consider(item.toObject());
      }
    } else {
      for (const QJsonValue& item : faces.toObject().value(QStringLiteral("faces")).toArray()) {
        consider(item.toObject());
      }
    }
    std::array<double, 3> helper{{0, 0, 1}};
    if (std::abs(dot(helper, m_axisZ)) > 0.9) {
      helper = {{0, 1, 0}};
    }
    m_axisX = unit(cross(helper, m_axisZ));
    m_axisY = unit(cross(m_axisZ, m_axisX));
  }
  m_active = true;
}

void TransformGizmo::rebuildFrame() { readTarget(); }

QPointF TransformGizmo::project(const std::array<double, 3>& point) const {
  return m_viewer->toWidgetF(gp_Pnt(point[0], point[1], point[2]));
}

TransformGizmo::Handle TransformGizmo::hit(const QPoint& pos) const {
  const QPointF p(pos);
  const QPointF origin = project(m_pivot);
  if (QLineF(p, origin).length() <= 8.0) {
    return Handle::Pivot;
  }
  const auto tip = [&](const std::array<double, 3>& axis, double scale) {
    return project({{m_pivot[0] + axis[0] * m_size * scale, m_pivot[1] + axis[1] * m_size * scale,
                     m_pivot[2] + axis[2] * m_size * scale}});
  };
  if (segmentDistance(p, origin, tip(m_axisX, 1.0)) <= 7.0) {
    return Handle::MoveX;
  }
  if (segmentDistance(p, origin, tip(m_axisY, 1.0)) <= 7.0) {
    return Handle::MoveY;
  }
  if (segmentDistance(p, origin, tip(m_axisZ, 1.0)) <= 7.0) {
    return Handle::MoveZ;
  }
  if (QLineF(p, tip(m_axisX, 1.25)).length() <= 8.0) {
    return Handle::RotateX;
  }
  if (QLineF(p, tip(m_axisY, 1.25)).length() <= 8.0) {
    return Handle::RotateY;
  }
  if (QLineF(p, tip(m_axisZ, 1.25)).length() <= 8.0) {
    return Handle::RotateZ;
  }
  if (QLineF(p, tip(m_axisZ, 0.55)).length() <= 8.0) {
    return Handle::Scale;
  }
  return Handle::None;
}

void TransformGizmo::paintEvent(QPaintEvent*) {
  if (!m_active) {
    return;
  }
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QPointF origin = project(m_pivot);
  const auto tip = [&](const std::array<double, 3>& axis, double scale) {
    return project({{m_pivot[0] + axis[0] * m_size * scale, m_pivot[1] + axis[1] * m_size * scale,
                     m_pivot[2] + axis[2] * m_size * scale}});
  };
  const auto arrow = [&](const std::array<double, 3>& axis, const QColor& color) {
    painter.setPen(QPen(color, 2.4));
    painter.drawLine(origin, tip(axis, 1.0));
    painter.setBrush(color);
    painter.drawEllipse(tip(axis, 1.0), 4.0, 4.0);
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(tip(axis, 1.25), 6.0, 6.0);
  };
  arrow(m_axisX, QColor(200, 48, 48));
  arrow(m_axisY, QColor(36, 140, 64));
  arrow(m_axisZ, QColor(36, 84, 196));
  painter.setPen(QPen(QColor(220, 140, 20), 2.0));
  painter.setBrush(QColor(255, 220, 120));
  painter.drawRect(QRectF(tip(m_axisZ, 0.55) - QPointF(5, 5), QSizeF(10, 10)));
  painter.setBrush(QColor(255, 255, 255));
  painter.setPen(QPen(QColor(40, 40, 40), 1.4));
  painter.drawEllipse(origin, 5.0, 5.0);
  if (m_worldAxes) {
    painter.setPen(QColor(40, 40, 40));
    painter.drawText(origin + QPointF(8, -8), QStringLiteral("World"));
  }
}

void TransformGizmo::mousePressEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) {
    event->ignore();
    return;
  }
  if (m_pickingPivot) {
    // The click's model point is the ray under the cursor; the pivot moves
    // in the view plane through the current pivot, along the drag later.
    const QPointF now = event->position();
    const QPointF origin = project(m_pivot);
    const double perPixel = std::max(1e-6, m_viewer->modelPerPixel(gp_Pnt(m_pivot[0], m_pivot[1], m_pivot[2])));
    const QPointF delta = now - origin;
    // Screen X follows the view; a precise placement uses typed values.
    m_pivot[0] += delta.x() * perPixel;
    m_pivot[1] -= delta.y() * perPixel;
    m_pickingPivot = false;
    unsetCursor();
    update();
    event->accept();
    return;
  }
  m_drag = hit(event->pos());
  if (m_drag == Handle::None) {
    // Let the view take the click: hide the grab for this press by ignoring.
    event->ignore();
    return;
  }
  m_press = event->pos();
  m_dx = m_dy = m_dz = 0;
  m_rx = m_ry = m_rz = 0;
  m_scale = 1.0;
  event->accept();
}

void TransformGizmo::mouseMoveEvent(QMouseEvent* event) {
  if (m_drag == Handle::None) {
    const Handle over = hit(event->pos());
    setCursor(over == Handle::None ? Qt::ArrowCursor : Qt::SizeAllCursor);
    if (over == Handle::None) {
      event->ignore();
    }
    return;
  }
  const QPointF delta = event->position() - QPointF(m_press);
  const double perPixel =
      std::max(1e-6, m_viewer->modelPerPixel(gp_Pnt(m_pivot[0], m_pivot[1], m_pivot[2])));
  const double along = (delta.x() - delta.y()) * perPixel;
  m_dx = m_dy = m_dz = 0;
  m_rx = m_ry = m_rz = 0;
  m_scale = 1.0;
  switch (m_drag) {
    case Handle::MoveX:
      m_dx = along;
      break;
    case Handle::MoveY:
      m_dy = along;
      break;
    case Handle::MoveZ:
      m_dz = along;
      break;
    case Handle::RotateX:
      m_rx = delta.x() * 0.01;
      break;
    case Handle::RotateY:
      m_ry = delta.x() * 0.01;
      break;
    case Handle::RotateZ:
      m_rz = delta.x() * 0.01;
      break;
    case Handle::Scale:
      m_scale = std::max(0.05, 1.0 + delta.x() * 0.01);
      break;
    case Handle::Pivot:
      m_pivot[0] += delta.x() * perPixel;
      m_pivot[1] -= delta.y() * perPixel;
      m_press = event->pos();
      update();
      event->accept();
      return;
    case Handle::None:
      break;
  }
  preview();
  update();
  event->accept();
}

void TransformGizmo::mouseReleaseEvent(QMouseEvent* event) {
  if (m_drag == Handle::None) {
    event->ignore();
    return;
  }
  const bool moved = std::abs(m_dx) + std::abs(m_dy) + std::abs(m_dz) + std::abs(m_rx) + std::abs(m_ry) +
                         std::abs(m_rz) + std::abs(m_scale - 1.0) >
                     1e-6;
  if (m_previewed) {
    m_window->clearModelPreview();
    m_previewed = false;
  }
  if (moved && m_drag != Handle::Pivot) {
    commit();
  }
  m_drag = Handle::None;
  refresh();
  event->accept();
}

void TransformGizmo::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape) {
    cancelDrag();
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void TransformGizmo::cancelDrag() {
  if (m_previewed) {
    m_window->clearModelPreview();
    m_previewed = false;
  }
  m_drag = Handle::None;
  m_pickingPivot = false;
  unsetCursor();
  update();
}

QJsonObject TransformGizmo::featureCommand() const {
  QJsonObject def;
  if (m_scale != 1.0 && std::abs(m_dx) + std::abs(m_dy) + std::abs(m_dz) + std::abs(m_rx) + std::abs(m_ry) +
                                std::abs(m_rz) <
                            1e-9) {
    def.insert(QStringLiteral("type"), QStringLiteral("scale"));
    def.insert(QStringLiteral("bodies"), QJsonArray{m_body});
    def.insert(QStringLiteral("point"), QJsonObject{{QStringLiteral("point"), json3(m_pivot)}});
    def.insert(QStringLiteral("scale"),
               QJsonObject{{QStringLiteral("type"), QStringLiteral("uniform")},
                           {QStringLiteral("factor"), m_scale}});
  } else {
    QJsonObject transform{{QStringLiteral("type"), QStringLiteral("free_values")},
                          {QStringLiteral("x"), m_dx},
                          {QStringLiteral("y"), m_dy},
                          {QStringLiteral("z"), m_dz},
                          {QStringLiteral("x_angle"), m_rx},
                          {QStringLiteral("y_angle"), m_ry},
                          {QStringLiteral("z_angle"), m_rz},
                          {QStringLiteral("pivot"), json3(m_pivot)}};
    // Face axes: the distances above are along the gizmo axes. A world-axis
    // move uses them directly. A face-oriented move turns those distances
    // into world components.
    if (m_face && !m_worldAxes) {
      const double wx = m_axisX[0] * m_dx + m_axisY[0] * m_dy + m_axisZ[0] * m_dz;
      const double wy = m_axisX[1] * m_dx + m_axisY[1] * m_dy + m_axisZ[1] * m_dz;
      const double wz = m_axisX[2] * m_dx + m_axisY[2] * m_dy + m_axisZ[2] * m_dz;
      transform.insert(QStringLiteral("x"), wx);
      transform.insert(QStringLiteral("y"), wy);
      transform.insert(QStringLiteral("z"), wz);
    }
    if (m_face) {
      def.insert(QStringLiteral("type"), QStringLiteral("move_face"));
      def.insert(QStringLiteral("body"), m_body);
      def.insert(QStringLiteral("faces"), QJsonArray{m_faceName});
      def.insert(QStringLiteral("transform"), transform);
    } else {
      def.insert(QStringLiteral("type"), QStringLiteral("move"));
      def.insert(QStringLiteral("bodies"), QJsonArray{m_body});
      def.insert(QStringLiteral("transform"), transform);
    }
  }
  return QJsonObject{{QStringLiteral("cmd"), QStringLiteral("add_feature")}, {QStringLiteral("def"), def}};
}

void TransformGizmo::preview() {
  const QJsonObject command = featureCommand();
  const QJsonObject report =
      m_window->modelPreview(QJsonDocument(command).toJson(QJsonDocument::Compact), tr("Transform"));
  m_previewed = true;
  if (report.contains(QStringLiteral("error"))) {
    m_window->showHint(report.value(QStringLiteral("error")).toString());
  }
}

void TransformGizmo::commit() {
  QJsonObject result;
  if (!m_window->runModelCommand(featureCommand(), &result)) {
    m_window->showError(tr("Transform: the move could not be applied."));
  }
}

void TransformGizmo::editValues() {
  if (!m_active) {
    m_window->showHint(tr("Select a body, a face or an edge to transform."));
    return;
  }
  QDialog dialog(m_window);
  dialog.setWindowTitle(tr("Transform"));
  auto* form = new QFormLayout(&dialog);
  const auto spin = [&](double value, double step, const QString& suffix) {
    auto* box = new QDoubleSpinBox(&dialog);
    box->setRange(-1e6, 1e6);
    box->setDecimals(3);
    box->setSingleStep(step);
    box->setValue(value);
    box->setSuffix(suffix);
    return box;
  };
  QDoubleSpinBox* x = spin(0, 1, tr(" mm"));
  QDoubleSpinBox* y = spin(0, 1, tr(" mm"));
  QDoubleSpinBox* z = spin(0, 1, tr(" mm"));
  QDoubleSpinBox* ax = spin(0, 1, tr(" deg"));
  QDoubleSpinBox* ay = spin(0, 1, tr(" deg"));
  QDoubleSpinBox* az = spin(0, 1, tr(" deg"));
  QDoubleSpinBox* scale = spin(1, 0.1, QString());
  scale->setRange(0.001, 1e6);
  form->addRow(tr("Move X"), x);
  form->addRow(tr("Move Y"), y);
  form->addRow(tr("Move Z"), z);
  form->addRow(tr("Rotate X"), ax);
  form->addRow(tr("Rotate Y"), ay);
  form->addRow(tr("Rotate Z"), az);
  form->addRow(tr("Scale"), scale);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  form->addRow(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  const auto apply = [&] {
    m_dx = x->value();
    m_dy = y->value();
    m_dz = z->value();
    m_rx = ax->value() * kPi / 180.0;
    m_ry = ay->value() * kPi / 180.0;
    m_rz = az->value() * kPi / 180.0;
    m_scale = scale->value();
    preview();
  };
  for (QDoubleSpinBox* box : {x, y, z, ax, ay, az, scale}) {
    connect(box, &QDoubleSpinBox::valueChanged, &dialog, apply);
  }
  const int answer = dialog.exec();
  if (m_previewed) {
    m_window->clearModelPreview();
    m_previewed = false;
  }
  if (answer == QDialog::Accepted) {
    m_dx = x->value();
    m_dy = y->value();
    m_dz = z->value();
    m_rx = ax->value() * kPi / 180.0;
    m_ry = ay->value() * kPi / 180.0;
    m_rz = az->value() * kPi / 180.0;
    m_scale = scale->value();
    commit();
    refresh();
  }
}

} // namespace mitcad
