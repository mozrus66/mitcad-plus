// SPDX-License-Identifier: MIT
#pragma once

// Unified transform gizmo (MitCad Plus): move, rotate and scale handles on
// the selected body, face or edge. A completed drag becomes a move,
// move_face or scale feature.

#include <array>
#include <functional>

#include <QJsonObject>
#include <QPoint>
#include <QString>
#include <QWidget>

class QEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;

namespace mitcad {

class MainWindow;
class OcctViewer;

class TransformGizmo : public QWidget {
  Q_OBJECT

public:
  explicit TransformGizmo(MainWindow* window, OcctViewer* viewer);

  // Reads the selection and shows or hides the handles.
  void refresh();
  // Follows the viewer when the window is resized.
  void followViewer();

  void setWorldAxes(bool on);
  bool worldAxes() const { return m_worldAxes; }
  void toggleWorldAxes();
  // The next click in the view sets the pivot.
  void beginPivotPick();
  // Asks for distances, angles and a scale, then commits.
  void editValues();
  bool active() const { return m_active; }

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  enum class Handle { None, MoveX, MoveY, MoveZ, RotateX, RotateY, RotateZ, Scale, Pivot };

  void readTarget();
  void rebuildFrame();
  QPointF project(const std::array<double, 3>& point) const;
  Handle hit(const QPoint& pos) const;
  void preview();
  void commit();
  void cancelDrag();
  QJsonObject featureCommand() const;

  MainWindow* m_window = nullptr;
  OcctViewer* m_viewer = nullptr;
  bool m_active = false;
  bool m_worldAxes = false;
  bool m_pickingPivot = false;
  bool m_face = false;
  QString m_body;
  QString m_faceName;
  std::array<double, 3> m_pivot{{0, 0, 0}};
  std::array<double, 3> m_axisX{{1, 0, 0}};
  std::array<double, 3> m_axisY{{0, 1, 0}};
  std::array<double, 3> m_axisZ{{0, 0, 1}};
  double m_size = 20.0;
  Handle m_drag = Handle::None;
  QPoint m_press;
  double m_dx = 0;
  double m_dy = 0;
  double m_dz = 0;
  double m_rx = 0;
  double m_ry = 0;
  double m_rz = 0;
  double m_scale = 1.0;
  bool m_previewed = false;
};

} // namespace mitcad
