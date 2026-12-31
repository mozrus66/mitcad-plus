// SPDX-License-Identifier: MIT
#pragma once

// Cleanup of imported or split bodies (MitCad Plus): merge faces that lie
// on the same surface, and list the fillet faces a radius and convexity
// filter picks so they can be removed.

#include <string>
#include <vector>

#include "mitcad/geometry/shape.hpp"

namespace mitcad::geometry {

// Faces of one surface joined, and the edges and vertices that then bound
// nothing dropped (OCCT's ShapeUpgrade_UnifySameDomain). Face names follow
// the merge: a joined face keeps the names of the faces it came from.
// The body is left as it is. A body the merge cannot rebuild is an error.
ShapePtr unify_same_domain(const Shape& body);

// One fillet face: a cylinder, torus or sphere that meets its neighbours
// along smooth edges, with its radius (mm) and whether it is convex
// (material outside the rounding) or concave.
struct FilletFace {
  std::string face;
  double radius = 0.0;
  bool convex = true;
};

// The fillet faces of `body`, in face order. A full cylinder wall, a hole
// wall and a face that meets its neighbours sharply are not fillets.
std::vector<FilletFace> fillet_faces(const Shape& body);

} // namespace mitcad::geometry
