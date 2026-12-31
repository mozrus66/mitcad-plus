// SPDX-License-Identifier: MIT
// Cleanup of imported or split bodies (MitCad Plus): faces on one surface
// merged, and fillet faces listed by radius so they can be removed.

#include <cmath>

#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include "check.hpp"
#include "mitcad/geometry/cleanup.hpp"
#include "mitcad/geometry/dressup.hpp"
#include "mitcad/geometry/faceops.hpp"
#include "mitcad/geometry/query.hpp"
#include "mitcad/geometry/split.hpp"
#include "mitcad/geometry/tool.hpp"

namespace test {
namespace {

using namespace mitcad::geometry;

ShapePtr block() { return extrude("F2", {rectangle(1, 0, 0, 60, 40)}, 0, 20); }

} // namespace

void cleanup_tests() {
  const ShapePtr plain = block();
  const std::string top = end_cap("F2", 1);
  const Tool at20 = Tool::of_plane(gp_Pln(gp_Pnt(20, 0, 0), gp_Dir(1, 0, 0)));
  const ShapePtr split = split_faces("F7", *plain, {top}, at20);
  CHECK(split->face_count() > plain->face_count());
  const ShapePtr cleaned = unify_same_domain(*split);
  CHECK(cleaned->face_count() < split->face_count());
  CHECK_NEAR(volume(*cleaned), volume(*plain));

  const ShapePtr rounded =
      fillet("F3", *plain, {edge(side("F2", 1, 0), side("F2", 1, 1))}, 3);
  const std::vector<FilletFace> fillets = fillet_faces(*rounded);
  CHECK(!fillets.empty());
  bool found = false;
  for (const FilletFace& face : fillets) {
    if (std::abs(face.radius - 3.0) < 1e-4) {
      found = true;
      CHECK(face.convex);
    }
  }
  CHECK(found);
  std::vector<std::string> names;
  for (const FilletFace& face : fillets) {
    names.push_back(face.face);
  }
  const ShapePtr healed = delete_faces("F4", *rounded, names);
  CHECK(healed->face_count() < rounded->face_count());
  CHECK_NEAR_TOL(volume(*healed), volume(*plain), 1e-4);
}

} // namespace test
