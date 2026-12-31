// SPDX-License-Identifier: MIT
#include "bridge/cleanup.hpp"

#include "mitcad/geometry/cleanup.hpp"
#include "mitcad_bridge/kernel/cleanup.h"

namespace mitcad::bridge {

std::shared_ptr<geometry::Shape> unify_same_domain(const geometry::Shape& body) {
  return geometry::unify_same_domain(body);
}

rust::Vec<FilletFaceData> fillet_faces(const geometry::Shape& body) {
  rust::Vec<FilletFaceData> rows;
  for (const geometry::FilletFace& face : geometry::fillet_faces(body)) {
    FilletFaceData row;
    row.face = rust::String(face.face);
    row.radius = face.radius;
    row.convex = face.convex;
    rows.push_back(std::move(row));
  }
  return rows;
}

} // namespace mitcad::bridge
