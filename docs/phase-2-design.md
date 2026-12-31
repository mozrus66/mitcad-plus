# Phase 2 design

Phase 1 is in this fork. The items below are the next direct-modeling
work. None of them is implemented yet.

## Control-vertex editing of a B-spline surface

MitCad already rebuilds a B-spline face (`rebuild_surface`) and stores
Form cages. Phase 2 would show the control net of any B-spline face, not
only a Form body.

- Move a control point, with proportional falloff to neighbours.
- Slide a point along U or V.
- Raise the degree and insert a knot without changing the shape.
- Keep G1 or G2 to neighbouring faces by tying the rows of control points
  that meet on the shared edge.

This needs a kernel read of poles, knots and degree, a write that
replaces the surface and refits the edges, and a timeline feature so the
edit can be changed later. The hard part is continuity: moving one pole
must not open a gap or break tangency that the neighbouring face still
expects.

## Deform, twist and taper

- Deform a body onto a surface or along a curve: map points by the
  closest point on the target, then rebuild faces.
- Twist about an axis by an angle that varies along the axis.
- Taper along an axis by a scale that varies along the axis.

OCCT has shape modification tools for some of these. The feature must
keep face names where the topology does not change, and fail in words
when the result is not a solid.

## Mesh to a smooth NURBS solid

STL and OBJ import already make mesh bodies. A smooth solid needs:

- segmentation of the mesh into regions,
- a NURBS fit per region within a tolerance,
- sewing the patches into a closed shell,
- naming the new faces so later features can pick them.

Convert Mesh today makes a faceted body. This would be a separate
feature with a tolerance and a maximum face count.

## FBX import and export

FBX is a mesh and scene format. Import would follow the OBJ path: read
meshes, units and placements, and make mesh bodies. Export would write
the displayed meshes, appearances and the component tree. It needs a
reader and writer (for example the Autodesk FBX SDK, or a smaller
library) and a license check before it is added. The design file stays
`.mitcad`; FBX is an exchange format only.

## What this takes

Each item is a kernel operation, a timeline feature, a command panel, a
model-API reference entry and tests on real geometry. Control-vertex
editing and mesh-to-NURBS are the largest. FBX is mostly file I/O once a
library is chosen. None of these should change the `.mitcad` format for
designs that do not use them.
