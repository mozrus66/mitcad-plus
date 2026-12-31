// SPDX-License-Identifier: MIT
#include "mitcad/geometry/cleanup.hpp"

#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

#include <BRepAdaptor_Surface.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <GeomAbs_Shape.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include "history.hpp"
#include "util.hpp"

namespace mitcad::geometry {
namespace {

constexpr double kPi = 3.14159265358979323846;

// A cylinder whose face spans more than this is a wall, not a fillet.
constexpr double kFilletSpan = 3.6;

gp_Vec face_normal(const TopoDS_Face& face, const gp_Pnt& at, double u, double v) {
  BRepAdaptor_Surface surface(face, true);
  gp_Pnt point;
  gp_Vec du;
  gp_Vec dv;
  surface.D1(u, v, point, du, dv);
  (void)at;
  gp_Vec normal = du.Crossed(dv);
  if (normal.SquareMagnitude() < 1e-24) {
    return gp_Vec(0.0, 0.0, 1.0);
  }
  normal.Normalize();
  if (face.Orientation() == TopAbs_REVERSED) {
    normal.Reverse();
  }
  return normal;
}

} // namespace

ShapePtr unify_same_domain(const Shape& body) {
  detail::require_surfaces(body.occt(), "delete redundant topology");
  try {
    ShapeUpgrade_UnifySameDomain unify(body.occt(), true, true, false);
    unify.SetSafeInputMode(true);
    unify.AllowInternalEdges(false);
    unify.Build();
    const TopoDS_Shape merged = unify.Shape();
    const occ::handle<BRepTools_History> history = unify.History();
    if (merged.IsNull() || history.IsNull()) {
      throw std::runtime_error("the redundant faces and edges could not be merged");
    }
    detail::FaceNamer namer(merged);
    namer.carry(*history, body);
    namer.carry_by_surface(body, "delete redundant topology");
    namer.finish();
    ShapePtr result = namer.shape();
    if (!result) {
      throw std::runtime_error("the redundant faces and edges could not be merged");
    }
    result->set_unified(true);
    return result;
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string("delete redundant topology: ") + error.what());
  }
}

std::vector<FilletFace> fillet_faces(const Shape& body) {
  detail::require_surfaces(body.occt(), "remove fillets");
  TopTools_IndexedDataMapOfShapeListOfShape edge_faces;
  TopExp::MapShapesAndAncestors(body.occt(), TopAbs_EDGE, TopAbs_FACE, edge_faces);

  std::vector<FilletFace> found;
  for (int i = 0; i < body.face_count(); ++i) {
    const TopoDS_Face& face = body.face(i);
    BRepAdaptor_Surface surface(face, true);
    const GeomAbs_SurfaceType kind = surface.GetType();
    double radius = 0.0;
    gp_Pnt axis_point;
    gp_Dir axis_dir(0.0, 0.0, 1.0);
    bool axial = false;
    if (kind == GeomAbs_Cylinder) {
      radius = surface.Cylinder().Radius();
      axis_point = surface.Cylinder().Location();
      axis_dir = surface.Cylinder().Axis().Direction();
      axial = true;
    } else if (kind == GeomAbs_Torus) {
      radius = surface.Torus().MinorRadius();
      axis_point = surface.Torus().Location();
      axis_dir = surface.Torus().Axis().Direction();
      axial = true;
    } else if (kind == GeomAbs_Sphere) {
      radius = surface.Sphere().Radius();
      axis_point = surface.Sphere().Location();
    } else {
      continue;
    }
    if (!(radius > 1e-6) || !std::isfinite(radius)) {
      continue;
    }
    double u1 = 0.0;
    double u2 = 0.0;
    double v1 = 0.0;
    double v2 = 0.0;
    BRepTools::UVBounds(face, u1, u2, v1, v2);
    if (kind == GeomAbs_Cylinder && (u2 - u1) > kFilletSpan) {
      continue;
    }
    if (kind == GeomAbs_Sphere) {
      const double span_u = u2 - u1;
      const double span_v = v2 - v1;
      if (span_u > kPi && span_v > kPi) {
        continue;
      }
    }

    int smooth = 0;
    for (int e = 0; e < body.edge_count(); ++e) {
      const TopoDS_Edge& edge = body.edge(e);
      const std::array<int, 2> sides = body.edge_faces(e);
      int other = -1;
      if (sides[0] == i) {
        other = sides[1];
      } else if (sides[1] == i) {
        other = sides[0];
      } else {
        continue;
      }
      if (other < 0 || other == i) {
        continue;
      }
      const GeomAbs_Shape continuity = BRep_Tool::Continuity(edge, face, body.face(other));
      if (continuity >= GeomAbs_G1) {
        ++smooth;
      }
    }
    if (smooth < 2) {
      continue;
    }

    const double u = 0.5 * (u1 + u2);
    const double v = 0.5 * (v1 + v2);
    gp_Pnt point;
    gp_Vec du;
    gp_Vec dv;
    surface.D1(u, v, point, du, dv);
    const gp_Vec normal = face_normal(face, point, u, v);
    bool convex = true;
    if (kind == GeomAbs_Sphere) {
      const gp_Vec from_centre(axis_point, point);
      convex = from_centre.Dot(normal) > 0.0;
    } else if (axial) {
      gp_Vec along(axis_dir);
      const gp_Vec from_axis_point(axis_point, point);
      const gp_Vec radial = from_axis_point - along * from_axis_point.Dot(along);
      if (kind == GeomAbs_Torus) {
        // The minor radius runs from the major circle, not from the axis.
        const gp_Pnt major = axis_point.Translated(radial.Normalized() * surface.Torus().MajorRadius());
        const gp_Vec from_major(major, point);
        convex = from_major.Dot(normal) > 0.0;
      } else {
        convex = radial.Dot(normal) > 0.0;
      }
    }

    const NameList& names = body.face_names(i);
    if (names.empty()) {
      continue;
    }
    FilletFace fillet;
    fillet.face = names.front();
    fillet.radius = radius;
    fillet.convex = convex;
    found.push_back(std::move(fillet));
  }
  (void)edge_faces;
  return found;
}

} // namespace mitcad::geometry
