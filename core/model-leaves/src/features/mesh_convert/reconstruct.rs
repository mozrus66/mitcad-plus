// SPDX-License-Identifier: MIT
//! Convert Mesh's Reconstruct mode: a closed mesh rebuilt as a solid of
//! fitted planes, cylinders, cones, spheres and tori, with any region that
//! no such surface holds kept as planar facets.
//!
//! The approach follows SolidCraft's Reconstruct method (paint the mesh
//! into faces, fit each face, rebuild the solid on those surfaces) and is
//! reimplemented here on MitCad's mesh fitters and neutral boundary. No
//! SolidCraft source is copied. SolidCraft is MIT OR Apache-2.0; this file
//! is MitCad's own.
//!
//! 1. Vertices closer than a thousandth of the tolerance are welded, the
//!    triangles oriented, and an open or non-manifold mesh refused.
//! 2. Triangles grow into regions across edges whose normals differ by at
//!    most 25 degrees. Each region is fitted with a plane, cylinder,
//!    sphere, cone or torus. A fit within the tolerance is kept; a doubtful
//!    fit is kept when every vertex lies within twice the tolerance, or
//!    within a thousandth of the mesh diagonal when that is more.
//! 3. Neighbouring regions that together fit one of those surfaces are
//!    merged, so a coarsely faceted cylinder becomes one wall.
//! 4. Shared boundaries become lines or circles when the mesh edges lie on
//!    one, otherwise the mesh edges themselves. A full cylinder, cone,
//!    sphere or torus is split so that every face spans at most half a
//!    turn. A region no surface holds stays its planar facets.
//!
//! The result is a [`BoundaryBody`] the kernel builds as a solid.

use std::collections::{HashMap, HashSet, VecDeque};
use std::f64::consts::{PI, TAU};

use mitcad_vec3::{add, cross, distance, dot, norm, scale, sub, unit};

use crate::boundary::{BoundaryBody, BoundaryCurve, BoundaryEdge, BoundaryFace, BoundarySurface};
use crate::exchange::TriangleMesh;
use crate::mesh_tools::fit::{Fitted, SurfaceKind, fit_surface};
use crate::mesh_tools::{corners, edge_key, edge_triangles, submesh, unit_normal};

/// The most triangles Reconstruct takes, the same limit as Faceted solid.
pub const MAX_TRIANGLES: usize = 500_000;

/// Neighbours join a region while their normals differ by at most this.
const CREASE: f64 = 25.0 * PI / 180.0;

/// Shared boundary edge: the two regions, the endpoint vertices, and one
/// interior vertex so the two semicircles of a full circle stay distinct.
type EdgeKey = (usize, usize, u32, u32, u32);

/// A reconstructed solid and what it recognised.
#[derive(Debug, Clone, PartialEq)]
pub struct Reconstructed {
    pub boundary: BoundaryBody,
    /// Enclosed volume of the oriented triangles, cavities subtracted.
    pub volume: f64,
    /// Surface area of the triangles.
    pub area: f64,
    pub planes: usize,
    pub cylinders: usize,
    pub cones: usize,
    pub spheres: usize,
    pub tori: usize,
    /// Faces kept as planar facets because no surface held the region.
    pub faceted_faces: usize,
}

#[derive(Clone, Copy, Debug)]
enum Surf {
    Plane {
        origin: [f64; 3],
        normal: [f64; 3],
    },
    Cylinder {
        origin: [f64; 3],
        axis: [f64; 3],
        radius: f64,
    },
    Cone {
        origin: [f64; 3],
        axis: [f64; 3],
        radius: f64,
        half_angle: f64,
    },
    Sphere {
        center: [f64; 3],
        radius: f64,
    },
    Torus {
        center: [f64; 3],
        axis: [f64; 3],
        major: f64,
        minor: f64,
    },
}

#[derive(Clone, Debug)]
struct Region {
    triangles: Vec<usize>,
    surf: Option<Surf>,
}

/// Rebuild `mesh` as fitted analytic faces within `tolerance` (mm).
/// `angle` (radians) merges leftover facets the way Faceted solid does.
pub fn reconstruct_solid(
    mesh: &TriangleMesh,
    tolerance: f64,
    angle: f64,
) -> Result<Reconstructed, String> {
    if mesh.triangles.len() > MAX_TRIANGLES {
        return Err(format!(
            "the mesh has {} triangles; Reconstruct takes at most {MAX_TRIANGLES}",
            mesh.triangles.len()
        ));
    }
    if mesh.triangles.is_empty() {
        return Err("the mesh has no triangles".to_owned());
    }
    let welded = weld(mesh, (tolerance * 0.001).max(1e-7));
    let mut mesh = welded;
    orient(&mut mesh)?;
    closed(&mesh)?;
    let (volume, area) = volume_area(&mesh);
    if volume <= tolerance * area {
        return Err("the mesh encloses no volume".to_owned());
    }
    let diagonal = diagonal(&mesh);
    let doubtful = (2.0 * tolerance).max(0.001 * diagonal);
    let mut regions = paint(&mesh, tolerance, doubtful)?;
    merge_regions(&mesh, &mut regions, doubtful);
    let boundary = build(&mesh, &regions, tolerance.max(1e-6), angle)?;
    boundary.check()?;
    let mut counts = Reconstructed {
        boundary,
        volume,
        area,
        planes: 0,
        cylinders: 0,
        cones: 0,
        spheres: 0,
        tori: 0,
        faceted_faces: 0,
    };
    for region in &regions {
        match region.surf {
            Some(Surf::Plane { .. }) => counts.planes += 1,
            Some(Surf::Cylinder { .. }) => counts.cylinders += 1,
            Some(Surf::Cone { .. }) => counts.cones += 1,
            Some(Surf::Sphere { .. }) => counts.spheres += 1,
            Some(Surf::Torus { .. }) => counts.tori += 1,
            None => counts.faceted_faces += region.triangles.len(),
        }
    }
    Ok(counts)
}

fn weld(mesh: &TriangleMesh, tolerance: f64) -> TriangleMesh {
    let mut out = TriangleMesh::default();
    let mut index: HashMap<(i64, i64, i64), u32> = HashMap::new();
    let scale = 1.0 / tolerance.max(1e-12);
    let key = |p: [f64; 3]| {
        (
            (p[0] * scale).round() as i64,
            (p[1] * scale).round() as i64,
            (p[2] * scale).round() as i64,
        )
    };
    let mut map = vec![0u32; mesh.vertices.len()];
    for (i, &p) in mesh.vertices.iter().enumerate() {
        let k = key(p);
        let id = *index.entry(k).or_insert_with(|| {
            out.vertices.push(p);
            (out.vertices.len() - 1) as u32
        });
        map[i] = id;
    }
    for tri in &mesh.triangles {
        let t = [
            map[tri[0] as usize],
            map[tri[1] as usize],
            map[tri[2] as usize],
        ];
        if t[0] != t[1] && t[1] != t[2] && t[2] != t[0] {
            out.triangles.push(t);
        }
    }
    out
}

fn closed(mesh: &TriangleMesh) -> Result<(), String> {
    let edges = edge_triangles(&mesh.triangles);
    let open = edges.values().filter(|t| t.len() == 1).count();
    let nonmanifold = edges.values().filter(|t| t.len() > 2).count();
    if open > 0 || nonmanifold > 0 {
        return Err(format!(
            "the mesh is not a closed manifold: {open} open edges, {nonmanifold} edges on more than two triangles; Repair Mesh first"
        ));
    }
    Ok(())
}

fn orient(mesh: &mut TriangleMesh) -> Result<(), String> {
    let edges = edge_triangles(&mesh.triangles);
    let mut seen = vec![false; mesh.triangles.len()];
    for start in 0..mesh.triangles.len() {
        if seen[start] {
            continue;
        }
        let mut stack = vec![start];
        seen[start] = true;
        while let Some(t) = stack.pop() {
            let tri = mesh.triangles[t];
            for k in 0..3 {
                let a = tri[k];
                let b = tri[(k + 1) % 3];
                let Some(near) = edges.get(&edge_key(a, b)) else {
                    continue;
                };
                for &other in near {
                    if other == t || seen[other] {
                        continue;
                    }
                    let o = mesh.triangles[other];
                    let same = (0..3).any(|i| o[i] == a && o[(i + 1) % 3] == b);
                    if same {
                        mesh.triangles[other].swap(1, 2);
                    }
                    seen[other] = true;
                    stack.push(other);
                }
            }
        }
    }
    // Each shell outwards.
    let shells = shells(mesh);
    for shell in shells {
        if shell_volume(mesh, &shell) < 0.0 {
            for &t in &shell {
                mesh.triangles[t].swap(1, 2);
            }
        }
    }
    Ok(())
}

fn shells(mesh: &TriangleMesh) -> Vec<Vec<usize>> {
    let edges = edge_triangles(&mesh.triangles);
    let mut seen = vec![false; mesh.triangles.len()];
    let mut out = Vec::new();
    for start in 0..mesh.triangles.len() {
        if seen[start] {
            continue;
        }
        let mut shell = Vec::new();
        let mut stack = vec![start];
        seen[start] = true;
        while let Some(t) = stack.pop() {
            shell.push(t);
            let tri = mesh.triangles[t];
            for k in 0..3 {
                if let Some(near) = edges.get(&edge_key(tri[k], tri[(k + 1) % 3])) {
                    for &other in near {
                        if !seen[other] {
                            seen[other] = true;
                            stack.push(other);
                        }
                    }
                }
            }
        }
        out.push(shell);
    }
    out
}

fn shell_volume(mesh: &TriangleMesh, shell: &[usize]) -> f64 {
    shell
        .iter()
        .map(|&t| {
            let p = corners(mesh, t);
            dot(p[0], cross(p[1], p[2])) / 6.0
        })
        .sum()
}

fn volume_area(mesh: &TriangleMesh) -> (f64, f64) {
    let mut volume = 0.0;
    let mut area = 0.0;
    for t in 0..mesh.triangles.len() {
        let p = corners(mesh, t);
        volume += dot(p[0], cross(p[1], p[2])) / 6.0;
        area += 0.5 * norm(cross(sub(p[1], p[0]), sub(p[2], p[0])));
    }
    (volume, area)
}

fn diagonal(mesh: &TriangleMesh) -> f64 {
    let mut min = [f64::INFINITY; 3];
    let mut max = [f64::NEG_INFINITY; 3];
    for p in &mesh.vertices {
        for i in 0..3 {
            min[i] = min[i].min(p[i]);
            max[i] = max[i].max(p[i]);
        }
    }
    distance(min, max)
}

fn paint(mesh: &TriangleMesh, tolerance: f64, doubtful: f64) -> Result<Vec<Region>, String> {
    let edges = edge_triangles(&mesh.triangles);
    let normals: Vec<[f64; 3]> = (0..mesh.triangles.len())
        .map(|t| unit_normal(&corners(mesh, t)))
        .collect();
    let mut owner = vec![usize::MAX; mesh.triangles.len()];
    let mut regions = Vec::new();
    for start in 0..mesh.triangles.len() {
        if owner[start] != usize::MAX {
            continue;
        }
        let id = regions.len();
        let mut triangles = Vec::new();
        let mut queue = VecDeque::from([start]);
        owner[start] = id;
        while let Some(t) = queue.pop_front() {
            triangles.push(t);
            let tri = mesh.triangles[t];
            for k in 0..3 {
                let Some(near) = edges.get(&edge_key(tri[k], tri[(k + 1) % 3])) else {
                    continue;
                };
                for &other in near {
                    if owner[other] != usize::MAX {
                        continue;
                    }
                    if dot(normals[t], normals[other]) >= CREASE.cos() {
                        owner[other] = id;
                        queue.push_back(other);
                    }
                }
            }
        }
        let surf = fit_region(mesh, &triangles, tolerance, doubtful);
        regions.push(Region { triangles, surf });
    }
    if regions.is_empty() {
        return Err("the mesh has no triangles".to_owned());
    }
    Ok(regions)
}

fn region_points(mesh: &TriangleMesh, triangles: &[usize]) -> Vec<[f64; 3]> {
    let mut seen = HashSet::new();
    let mut points = Vec::new();
    for &t in triangles {
        for &v in &mesh.triangles[t] {
            if seen.insert(v) {
                points.push(mesh.vertices[v as usize]);
            }
        }
    }
    points
}

fn fit_region(
    mesh: &TriangleMesh,
    triangles: &[usize],
    tolerance: f64,
    doubtful: f64,
) -> Option<Surf> {
    let part = submesh(mesh, |t| triangles.contains(&t));
    let points = region_points(mesh, triangles);
    let mut best: Option<(Surf, f64)> = None;
    let mut consider = |surf: Surf, limit: f64| {
        // Vertices decide the fit. Edge midpoints and centroids may lie a
        // chord inside a coarse tessellation, so they are checked against
        // the doubtful limit: enough to reject a cube whose corners lie on
        // a sphere or a cylinder, loose enough for a tessellated sphere.
        let vertices = vertex_deviation(mesh, triangles, surf);
        let samples = sample_deviation(mesh, triangles, surf);
        // A tessellated curve's edge midpoints lie inside the surface by
        // about the chord error, which can exceed the vertex tolerance.
        let sample_limit = doubtful.max(limit).max(4.0 * tolerance);
        if vertices <= limit && samples <= sample_limit && normals_agree(mesh, triangles, surf) {
            if vertices <= tolerance && samples <= doubtful {
                return Some(surf);
            }
            if best.as_ref().is_none_or(|(_, d)| vertices < *d) {
                best = Some((surf, vertices));
            }
        }
        None
    };
    for kind in [
        SurfaceKind::Plane,
        SurfaceKind::Cylinder,
        SurfaceKind::Sphere,
        SurfaceKind::Cone,
    ] {
        if let Ok(fitted) = fit_surface(&part, kind) {
            if let Some(surf) = consider(from_fitted(&fitted.surface), tolerance) {
                return Some(surf);
            }
        }
    }
    if let Some((surf, _)) = fit_torus(&points) {
        if let Some(surf) = consider(surf, tolerance) {
            return Some(surf);
        }
    }
    // Doubtful fits: SolidCraft keeps a face whose corners lie within twice
    // the tolerance, or a thousandth of the diagonal when that is more.
    for kind in [
        SurfaceKind::Plane,
        SurfaceKind::Cylinder,
        SurfaceKind::Sphere,
        SurfaceKind::Cone,
    ] {
        if let Ok(fitted) = fit_surface(&part, kind) {
            let _ = consider(from_fitted(&fitted.surface), doubtful);
        }
    }
    if let Some((surf, _)) = fit_torus(&points) {
        let _ = consider(surf, doubtful);
    }
    best.map(|(surf, _)| surf)
}

fn vertex_deviation(mesh: &TriangleMesh, triangles: &[usize], surf: Surf) -> f64 {
    let mut deviation: f64 = 0.0;
    for &t in triangles {
        for p in corners(mesh, t) {
            deviation = deviation.max(surface_distance(surf, p));
        }
    }
    deviation
}

fn sample_deviation(mesh: &TriangleMesh, triangles: &[usize], surf: Surf) -> f64 {
    let mut deviation: f64 = 0.0;
    for &t in triangles {
        let p = corners(mesh, t);
        let samples = [
            p[0],
            p[1],
            p[2],
            scale(add(p[0], p[1]), 0.5),
            scale(add(p[1], p[2]), 0.5),
            scale(add(p[2], p[0]), 0.5),
            scale(add(add(p[0], p[1]), p[2]), 1.0 / 3.0),
        ];
        for sample in samples {
            deviation = deviation.max(surface_distance(surf, sample));
        }
    }
    deviation
}

fn surface_distance(surf: Surf, p: [f64; 3]) -> f64 {
    match surf {
        Surf::Plane { origin, normal } => dot(sub(p, origin), normal).abs(),
        Surf::Cylinder {
            origin,
            axis,
            radius,
        } => {
            let d = sub(p, origin);
            (norm(sub(d, scale(axis, dot(d, axis)))) - radius).abs()
        }
        Surf::Cone {
            origin,
            axis,
            radius,
            half_angle,
        } => {
            let d = sub(p, origin);
            let h = dot(d, axis);
            let radial = norm(sub(d, scale(axis, h)));
            let expected = radius + h * half_angle.tan();
            (radial - expected).abs() * half_angle.cos()
        }
        Surf::Sphere { center, radius } => (distance(p, center) - radius).abs(),
        Surf::Torus {
            center,
            axis,
            major,
            minor,
        } => torus_distance(p, center, axis, major, minor),
    }
}

fn normals_agree(mesh: &TriangleMesh, triangles: &[usize], surf: Surf) -> bool {
    let mut agree = 0;
    for &t in triangles {
        let p = corners(mesh, t);
        let n = unit_normal(&p);
        let c = scale(add(add(p[0], p[1]), p[2]), 1.0 / 3.0);
        if dot(n, surface_normal(surf, c)).abs() >= 0.5 {
            agree += 1;
        }
    }
    agree * 4 >= triangles.len() * 3
}

fn from_fitted(fitted: &Fitted) -> Surf {
    match *fitted {
        Fitted::Plane { origin, normal, .. } => Surf::Plane { origin, normal },
        Fitted::Cone {
            origin,
            axis,
            radius,
            half_angle,
            ..
        } if half_angle.abs() < 1e-8 => Surf::Cylinder {
            origin,
            axis,
            radius,
        },
        Fitted::Cone {
            origin,
            axis,
            radius,
            half_angle,
            ..
        } => Surf::Cone {
            origin,
            axis,
            radius,
            half_angle,
        },
        Fitted::Sphere { center, radius, .. } => Surf::Sphere { center, radius },
        Fitted::BSpline { .. } => Surf::Plane {
            origin: [0.0; 3],
            normal: [0.0, 0.0, 1.0],
        },
    }
}

fn fit_torus(points: &[[f64; 3]]) -> Option<(Surf, f64)> {
    if points.len() < 12 {
        return None;
    }
    let mut best: Option<(Surf, f64)> = None;
    for axis in pca_axes(points) {
        let center = mean(points);
        let mut section = Vec::with_capacity(points.len());
        for &p in points {
            let d = sub(p, center);
            let h = dot(d, axis);
            let radial = sub(d, scale(axis, h));
            section.push([norm(radial), h]);
        }
        let Some((rho, z, minor)) = fit_circle_2d(&section) else {
            continue;
        };
        if minor <= 1e-6 || rho <= minor {
            continue;
        }
        let origin = add(center, scale(axis, z));
        let mut deviation: f64 = 0.0;
        for &p in points {
            deviation = deviation.max(torus_distance(p, origin, axis, rho, minor));
        }
        let surf = Surf::Torus {
            center: origin,
            axis,
            major: rho,
            minor,
        };
        if best.as_ref().is_none_or(|(_, d)| deviation < *d) {
            best = Some((surf, deviation));
        }
    }
    best
}

fn pca_axes(points: &[[f64; 3]]) -> [[f64; 3]; 3] {
    let c = mean(points);
    let mut m = [[0.0; 3]; 3];
    for &p in points {
        let d = sub(p, c);
        for i in 0..3 {
            for j in 0..3 {
                m[i][j] += d[i] * d[j];
            }
        }
    }
    // Power iteration on the covariance, then the other two axes.
    let mut axes = [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]];
    for k in 0..3 {
        let mut v = axes[k];
        for _ in 0..24 {
            let mut w = [0.0; 3];
            for i in 0..3 {
                for j in 0..3 {
                    w[i] += m[i][j] * v[j];
                }
            }
            for a in axes.iter().take(k) {
                w = sub(w, scale(*a, dot(w, *a)));
            }
            v = unit(w).unwrap_or(axes[k]);
        }
        axes[k] = v;
    }
    axes
}

fn fit_circle_2d(points: &[[f64; 2]]) -> Option<(f64, f64, f64)> {
    if points.len() < 3 {
        return None;
    }
    // Algebraic circle: x^2 + y^2 + d x + e y + f = 0.
    let mut sx = 0.0;
    let mut sy = 0.0;
    let mut sxx = 0.0;
    let mut syy = 0.0;
    let mut sxy = 0.0;
    let mut sxz = 0.0;
    let mut syz = 0.0;
    let mut sz = 0.0;
    let n = points.len() as f64;
    for p in points {
        let z = p[0] * p[0] + p[1] * p[1];
        sx += p[0];
        sy += p[1];
        sxx += p[0] * p[0];
        syy += p[1] * p[1];
        sxy += p[0] * p[1];
        sxz += p[0] * z;
        syz += p[1] * z;
        sz += z;
    }
    let det = sxx * (syy * n - sy * sy) - sxy * (sxy * n - sy * sx) + sx * (sxy * sy - syy * sx);
    if det.abs() < 1e-18 {
        return None;
    }
    let d =
        -(sxz * (syy * n - sy * sy) - sxy * (syz * n - sy * sz) + sx * (syz * sy - syy * sz)) / det;
    let e =
        -(sxx * (syz * n - sy * sz) - sxz * (sxy * n - sy * sx) + sx * (sxy * sz - syz * sx)) / det;
    let f = -(sxx * (syy * sz - sy * syz) - sxy * (sxy * sz - sy * sxz)
        + sxz * (sxy * sy - syy * sx))
        / det;
    let cx = -d / 2.0;
    let cy = -e / 2.0;
    let r2 = cx * cx + cy * cy - f;
    if r2 <= 0.0 {
        return None;
    }
    Some((cx, cy, r2.sqrt()))
}

fn torus_distance(p: [f64; 3], center: [f64; 3], axis: [f64; 3], major: f64, minor: f64) -> f64 {
    let d = sub(p, center);
    let h = dot(d, axis);
    let radial = norm(sub(d, scale(axis, h)));
    ((radial - major).hypot(h) - minor).abs()
}

fn mean(points: &[[f64; 3]]) -> [f64; 3] {
    let mut s = [0.0; 3];
    for p in points {
        s = add(s, *p);
    }
    scale(s, 1.0 / points.len() as f64)
}

fn merge_regions(mesh: &TriangleMesh, regions: &mut Vec<Region>, doubtful: f64) {
    let mut changed = true;
    while changed {
        changed = false;
        let adjacency = region_adjacency(mesh, regions);
        'pairs: for (a, b) in adjacency {
            if a >= regions.len() || b >= regions.len() || regions[a].triangles.is_empty() {
                continue;
            }
            let mut triangles = regions[a].triangles.clone();
            triangles.extend_from_slice(&regions[b].triangles);
            if let Some(surf) = fit_region(mesh, &triangles, doubtful, doubtful) {
                let curved = !matches!(surf, Surf::Plane { .. });
                let both_planes = matches!(regions[a].surf, Some(Surf::Plane { .. }))
                    && matches!(regions[b].surf, Some(Surf::Plane { .. }));
                if curved || both_planes {
                    regions[a] = Region {
                        triangles,
                        surf: Some(surf),
                    };
                    regions[b].triangles.clear();
                    changed = true;
                    break 'pairs;
                }
            }
        }
        regions.retain(|r| !r.triangles.is_empty());
    }
}

fn region_adjacency(mesh: &TriangleMesh, regions: &[Region]) -> Vec<(usize, usize)> {
    let mut owner = vec![usize::MAX; mesh.triangles.len()];
    for (i, region) in regions.iter().enumerate() {
        for &t in &region.triangles {
            owner[t] = i;
        }
    }
    let edges = edge_triangles(&mesh.triangles);
    let mut pairs = HashSet::new();
    for tris in edges.values() {
        if tris.len() == 2 {
            let (a, b) = (owner[tris[0]], owner[tris[1]]);
            if a != b && a != usize::MAX && b != usize::MAX {
                pairs.insert((a.min(b), a.max(b)));
            }
        }
    }
    let mut list: Vec<_> = pairs.into_iter().collect();
    list.sort_unstable();
    list
}

fn build(
    mesh: &TriangleMesh,
    regions: &[Region],
    tolerance: f64,
    angle: f64,
) -> Result<BoundaryBody, String> {
    let mut owner = vec![usize::MAX; mesh.triangles.len()];
    for (i, region) in regions.iter().enumerate() {
        for &t in &region.triangles {
            owner[t] = i;
        }
    }
    let mut body = BoundaryBody::default();
    let mut vertex_of: HashMap<u32, usize> = HashMap::new();
    let mut edge_of: HashMap<EdgeKey, usize> = HashMap::new();

    // Analytic regions first, then leftover facets.
    for (index, region) in regions.iter().enumerate() {
        if let Some(surf) = region.surf {
            add_analytic(
                mesh,
                region,
                index,
                surf,
                &owner,
                tolerance,
                &mut body,
                &mut vertex_of,
                &mut edge_of,
            )?;
        }
    }
    for (index, region) in regions.iter().enumerate() {
        if region.surf.is_none() {
            add_facets(
                mesh,
                region,
                index,
                &owner,
                angle,
                tolerance,
                &mut body,
                &mut vertex_of,
                &mut edge_of,
            )?;
        }
    }
    if body.faces.is_empty() {
        return Err("Reconstruct built no faces".to_owned());
    }
    assign_shells(mesh, regions, &owner, &mut body);
    Ok(body)
}

fn vertex(
    body: &mut BoundaryBody,
    vertex_of: &mut HashMap<u32, usize>,
    mesh: &TriangleMesh,
    v: u32,
) -> usize {
    *vertex_of.entry(v).or_insert_with(|| {
        body.vertices.push(mesh.vertices[v as usize]);
        body.vertices.len() - 1
    })
}

fn add_analytic(
    mesh: &TriangleMesh,
    region: &Region,
    index: usize,
    surf: Surf,
    owner: &[usize],
    tolerance: f64,
    body: &mut BoundaryBody,
    vertex_of: &mut HashMap<u32, usize>,
    edge_of: &mut HashMap<EdgeKey, usize>,
) -> Result<(), String> {
    let surface = body.surfaces.len();
    body.surfaces.push(boundary_surface(surf));
    let loops = region_loops(mesh, region, owner);
    if loops.is_empty() {
        return add_closed_surface(mesh, region, surf, surface, body);
    }
    let mut face_loops = Vec::new();
    for loop_verts in &loops {
        let edges = chain_edges(
            mesh, loop_verts, index, owner, tolerance, body, vertex_of, edge_of,
        )?;
        if edges.len() >= 2 {
            face_loops.push(edges);
        }
    }
    if face_loops.is_empty() {
        return Err("a fitted face has no boundary".to_owned());
    }
    // Outer loop first: the one with the largest extent.
    face_loops.sort_by(|a, b| b.len().cmp(&a.len()));
    let reversed = face_reversed(mesh, region, surf);
    // A full revolution needs a seam so the face is not periodic.
    if needs_seam(surf, &loops) {
        split_revolution(
            mesh,
            region,
            surf,
            surface,
            reversed,
            &face_loops,
            body,
            vertex_of,
        )?;
    } else {
        body.faces.push(BoundaryFace {
            surface,
            reversed,
            loops: face_loops,
        });
    }
    Ok(())
}

fn needs_seam(surf: Surf, loops: &[Vec<u32>]) -> bool {
    match surf {
        Surf::Cylinder { .. } | Surf::Cone { .. } => loops.len() <= 2,
        Surf::Sphere { .. } | Surf::Torus { .. } => loops.is_empty(),
        Surf::Plane { .. } => false,
    }
}

fn split_revolution(
    mesh: &TriangleMesh,
    region: &Region,
    surf: Surf,
    surface: usize,
    reversed: bool,
    loops: &[Vec<(usize, bool)>],
    body: &mut BoundaryBody,
    vertex_of: &mut HashMap<u32, usize>,
) -> Result<(), String> {
    // Keep the analytic surface, and add a seam by splitting the region
    // into two faces that share a generator. When the boundary is already
    // two circles, insert one generator between a vertex of each.
    if loops.len() == 2 && matches!(surf, Surf::Cylinder { .. } | Surf::Cone { .. }) {
        let (axis_origin, axis) = axis_of(surf);
        let pick = |loop_edges: &[(usize, bool)]| -> Option<(u32, usize)> {
            for &(edge, forward) in loop_edges {
                let e = body.edges[edge];
                let v = if forward {
                    e.vertices[0]
                } else {
                    e.vertices[1]
                };
                // Map boundary vertex back by position.
                let p = body.vertices[v];
                let mesh_v = mesh
                    .vertices
                    .iter()
                    .position(|q| distance(*q, p) < 1e-6)
                    .map(|i| i as u32)?;
                return Some((mesh_v, v));
            }
            None
        };
        if pick(&loops[0]).is_none() {
            body.faces.push(BoundaryFace {
                surface,
                reversed,
                loops: loops.to_vec(),
            });
            return Ok(());
        };
        // Split both rims at the seam and at the opposite generators, then
        // build two half walls. The caps use the same rim arcs, so the
        // split points are the rim edges' own vertices.
        let low = ring_vertices(&loops[0], body);
        let high = ring_vertices(&loops[1], body);
        if low.len() != 2 || high.len() != 2 {
            return Err("a cylinder wall rim is not two arcs".to_owned());
        }
        let va = low[0];
        let va2 = low[1];
        let vb = closest_on_rim(body, va, &high, axis_origin, axis);
        let vb2 = closest_on_rim(body, va2, &high, axis_origin, axis);
        if vb == vb2 {
            return Err("a cylinder wall has no opposite rim".to_owned());
        }
        let seam_a = line_edge(body, va, vb);
        let seam_b = line_edge(body, va2, vb2);
        let left = wall_half(
            body,
            loops[0][0].0,
            &loops[1],
            va,
            va2,
            vb,
            vb2,
            seam_a,
            seam_b,
        );
        let right = wall_half(
            body,
            loops[0][1].0,
            &loops[1],
            va2,
            va,
            vb2,
            vb,
            seam_b,
            seam_a,
        );
        if left.len() >= 4 {
            body.faces.push(BoundaryFace {
                surface,
                reversed,
                loops: vec![left],
            });
        }
        if right.len() >= 4 {
            body.faces.push(BoundaryFace {
                surface,
                reversed,
                loops: vec![right],
            });
        }
        let _ = (mesh, region, vertex_of);
        return Ok(());
    }
    body.faces.push(BoundaryFace {
        surface,
        reversed,
        loops: loops.to_vec(),
    });
    Ok(())
}

fn ring_vertices(ring: &[(usize, bool)], body: &BoundaryBody) -> Vec<usize> {
    ring.iter()
        .map(|&(edge, forward)| loop_start(body, edge, forward))
        .collect()
}

fn loop_start(body: &BoundaryBody, edge: usize, forward: bool) -> usize {
    let e = body.edges[edge];
    if forward {
        e.vertices[0]
    } else {
        e.vertices[1]
    }
}

fn angle_gap(a: [f64; 3], b: [f64; 3], origin: [f64; 3], axis: [f64; 3]) -> f64 {
    let radial = |p: [f64; 3]| {
        let d = sub(p, origin);
        unit(sub(d, scale(axis, dot(d, axis)))).unwrap_or([1.0, 0.0, 0.0])
    };
    let d = dot(radial(a), radial(b)).clamp(-1.0, 1.0);
    d.acos()
}

fn closest_on_rim(
    body: &BoundaryBody,
    vertex: usize,
    rim: &[usize],
    origin: [f64; 3],
    axis: [f64; 3],
) -> usize {
    rim.iter()
        .copied()
        .min_by(|&a, &b| {
            angle_gap(body.vertices[vertex], body.vertices[a], origin, axis)
                .partial_cmp(&angle_gap(
                    body.vertices[vertex],
                    body.vertices[b],
                    origin,
                    axis,
                ))
                .unwrap_or(std::cmp::Ordering::Equal)
        })
        .unwrap_or(rim[0])
}

fn curve_midpoint(body: &BoundaryBody, edge: usize) -> [f64; 3] {
    let e = body.edges[edge];
    let t = 0.5 * (e.range[0] + e.range[1]);
    match body.curves[e.curve] {
        BoundaryCurve::Line { origin, dir } => add(origin, scale(dir, t)),
        BoundaryCurve::Ellipse {
            center,
            normal,
            major_dir,
            major,
            minor,
        } => {
            let side = cross(normal, major_dir);
            add(
                center,
                add(
                    scale(major_dir, major * t.cos()),
                    scale(side, minor * t.sin()),
                ),
            )
        }
        BoundaryCurve::BSpline { .. } => body.vertices[e.vertices[0]],
    }
}

fn wall_half(
    body: &BoundaryBody,
    bottom_edge: usize,
    high: &[(usize, bool)],
    va: usize,
    va2: usize,
    vb: usize,
    vb2: usize,
    seam_a: usize,
    seam_b: usize,
) -> Vec<(usize, bool)> {
    let ends = body.edges[bottom_edge].vertices;
    let bottom = if ends == [va, va2] {
        (bottom_edge, true)
    } else if ends == [va2, va] {
        (bottom_edge, false)
    } else {
        return Vec::new();
    };
    let toward = curve_midpoint(body, bottom_edge);
    // The matching top arc is the one whose middle lies over this half.
    let Some(top) = arc_ends_toward(body, high, vb2, vb, toward) else {
        return Vec::new();
    };
    vec![
        bottom,
        (seam_b, body.edges[seam_b].vertices[0] == va2),
        top,
        (seam_a, body.edges[seam_a].vertices[0] == vb),
    ]
}

fn arc_ends_toward(
    body: &BoundaryBody,
    ring: &[(usize, bool)],
    from: usize,
    to: usize,
    toward: [f64; 3],
) -> Option<(usize, bool)> {
    let mut best = None;
    for &(edge, _) in ring {
        let e = body.edges[edge];
        let forward = if e.vertices == [from, to] {
            true
        } else if e.vertices == [to, from] {
            false
        } else {
            continue;
        };
        let gap = distance(curve_midpoint(body, edge), toward);
        if best.is_none_or(|(_, _, best_gap)| gap < best_gap) {
            best = Some((edge, forward, gap));
        }
    }
    best.map(|(edge, forward, _)| (edge, forward))
}

fn add_closed_surface(
    mesh: &TriangleMesh,
    region: &Region,
    surf: Surf,
    surface: usize,
    body: &mut BoundaryBody,
) -> Result<(), String> {
    let reversed = face_reversed(mesh, region, surf);
    match surf {
        Surf::Sphere { center, radius } => {
            let axis = [0.0, 0.0, 1.0];
            let ref_dir = [1.0, 0.0, 0.0];
            let north = push_vertex(body, add(center, scale(axis, radius)));
            let south = push_vertex(body, add(center, scale(axis, -radius)));
            let mut equator = Vec::new();
            for k in 0..4 {
                let a = TAU * k as f64 / 4.0;
                let p = add(center, [radius * a.cos(), radius * a.sin(), 0.0]);
                equator.push(push_vertex(body, p));
            }
            let eq = circle_curve(body, center, axis, ref_dir, radius);
            let mut meridians = Vec::new();
            for k in 0..4 {
                let a = TAU * k as f64 / 4.0;
                let dir = [a.cos(), a.sin(), 0.0];
                let curve = circle_curve(body, center, cross(dir, axis), dir, radius);
                meridians.push(curve);
            }
            let mut up = [0usize; 4];
            let mut down = [0usize; 4];
            let mut equator_edges = [0usize; 4];
            for k in 0..4 {
                let next = (k + 1) % 4;
                equator_edges[k] = push_edge(
                    body,
                    eq,
                    [TAU * k as f64 / 4.0, TAU * (k + 1) as f64 / 4.0],
                    [equator[k], equator[next]],
                );
                up[k] = push_edge(body, meridians[k], [0.0, PI / 2.0], [equator[k], north]);
                down[k] = push_edge(body, meridians[k], [-PI / 2.0, 0.0], [south, equator[k]]);
            }
            for k in 0..4 {
                let next = (k + 1) % 4;
                body.faces.push(BoundaryFace {
                    surface,
                    reversed,
                    loops: vec![vec![
                        (equator_edges[k], true),
                        (up[next], true),
                        (up[k], false),
                    ]],
                });
                // The southern patch walks the equator the other way, so the
                // two faces use that edge in opposite directions.
                body.faces.push(BoundaryFace {
                    surface,
                    reversed,
                    loops: vec![vec![
                        (down[next], true),
                        (equator_edges[k], false),
                        (down[k], false),
                    ]],
                });
            }
        }
        Surf::Torus {
            center,
            axis,
            major,
            minor,
        } => {
            let axis = unit(axis).unwrap_or([0.0, 0.0, 1.0]);
            let ref_dir = perpendicular(axis);
            let third = cross(axis, ref_dir);
            let at = |phi: f64, theta: f64| {
                let radial = add(scale(ref_dir, phi.cos()), scale(third, phi.sin()));
                add(
                    center,
                    add(
                        scale(radial, major + minor * theta.cos()),
                        scale(axis, minor * theta.sin()),
                    ),
                )
            };
            let mut grid = [[0usize; 4]; 4];
            for i in 0..4 {
                for j in 0..4 {
                    grid[i][j] = push_vertex(body, at(TAU * i as f64 / 4.0, TAU * j as f64 / 4.0));
                }
            }
            // Shared quarter arcs: along the tube (fixed phi) and around it
            // (fixed theta). Each edge is created once and used by both faces.
            let mut along = [[0usize; 4]; 4];
            let mut around = [[0usize; 4]; 4];
            for i in 0..4 {
                let phi = TAU * i as f64 / 4.0;
                let radial = add(scale(ref_dir, phi.cos()), scale(third, phi.sin()));
                let tube_center = add(center, scale(radial, major));
                let tube_normal = cross(radial, axis);
                let curve = circle_curve(body, tube_center, tube_normal, radial, minor);
                for j in 0..4 {
                    let j1 = (j + 1) % 4;
                    let t0 = TAU * j as f64 / 4.0;
                    along[i][j] =
                        push_edge(body, curve, [t0, t0 + TAU / 4.0], [grid[i][j], grid[i][j1]]);
                }
            }
            for j in 0..4 {
                let theta = TAU * j as f64 / 4.0;
                let ring_center = add(center, scale(axis, minor * theta.sin()));
                let ring_radius = major + minor * theta.cos();
                let curve = circle_curve(body, ring_center, axis, ref_dir, ring_radius);
                for i in 0..4 {
                    let i1 = (i + 1) % 4;
                    let t0 = TAU * i as f64 / 4.0;
                    around[i][j] =
                        push_edge(body, curve, [t0, t0 + TAU / 4.0], [grid[i][j], grid[i1][j]]);
                }
            }
            for i in 0..4 {
                for j in 0..4 {
                    let i1 = (i + 1) % 4;
                    let j1 = (j + 1) % 4;
                    body.faces.push(BoundaryFace {
                        surface,
                        reversed,
                        loops: vec![vec![
                            (around[i][j], true),
                            (along[i1][j], true),
                            (around[i][j1], false),
                            (along[i][j], false),
                        ]],
                    });
                }
            }
        }
        _ => {
            return Err("a closed region is not a sphere or a torus".to_owned());
        }
    }
    Ok(())
}

fn add_facets(
    mesh: &TriangleMesh,
    region: &Region,
    index: usize,
    owner: &[usize],
    angle: f64,
    tolerance: f64,
    body: &mut BoundaryBody,
    vertex_of: &mut HashMap<u32, usize>,
    edge_of: &mut HashMap<EdgeKey, usize>,
) -> Result<(), String> {
    // Merge coplanar neighbours inside the leftover region, then one planar
    // face per group.
    let mut local = vec![usize::MAX; region.triangles.len()];
    let mut groups: Vec<Vec<usize>> = Vec::new();
    let edges = edge_triangles(&mesh.triangles);
    let normals: Vec<[f64; 3]> = region
        .triangles
        .iter()
        .map(|&t| unit_normal(&corners(mesh, t)))
        .collect();
    let mut where_of = HashMap::new();
    for (i, &t) in region.triangles.iter().enumerate() {
        where_of.insert(t, i);
    }
    for i in 0..region.triangles.len() {
        if local[i] != usize::MAX {
            continue;
        }
        let id = groups.len();
        let mut group = Vec::new();
        let mut queue = VecDeque::from([i]);
        local[i] = id;
        let seed_n = normals[i];
        while let Some(k) = queue.pop_front() {
            group.push(region.triangles[k]);
            let tri = mesh.triangles[region.triangles[k]];
            for e in 0..3 {
                if let Some(near) = edges.get(&edge_key(tri[e], tri[(e + 1) % 3])) {
                    for &other in near {
                        if owner[other] != index {
                            continue;
                        }
                        let oi = where_of[&other];
                        if local[oi] == usize::MAX && dot(seed_n, normals[oi]) >= angle.cos() {
                            local[oi] = id;
                            queue.push_back(oi);
                        }
                    }
                }
            }
        }
        groups.push(group);
    }
    for group in groups {
        let region = Region {
            triangles: group,
            surf: None,
        };
        let loops = region_loops(mesh, &region, owner);
        if loops.is_empty() {
            continue;
        }
        let normal = unit_normal(&corners(mesh, region.triangles[0]));
        let origin = mesh.vertices[mesh.triangles[region.triangles[0]][0] as usize];
        let surface = body.surfaces.len();
        body.surfaces.push(BoundarySurface::Plane {
            origin,
            normal,
            u_dir: perpendicular(normal),
        });
        let mut face_loops = Vec::new();
        for loop_verts in loops {
            let edges = chain_edges(
                mesh,
                &loop_verts,
                index,
                owner,
                tolerance,
                body,
                vertex_of,
                edge_of,
            )?;
            if edges.len() >= 3 {
                face_loops.push(edges);
            }
        }
        if !face_loops.is_empty() {
            face_loops.sort_by(|a, b| b.len().cmp(&a.len()));
            body.faces.push(BoundaryFace {
                surface,
                reversed: false,
                loops: face_loops,
            });
        }
    }
    Ok(())
}

fn region_loops(mesh: &TriangleMesh, region: &Region, owner: &[usize]) -> Vec<Vec<u32>> {
    let set: HashSet<usize> = region.triangles.iter().copied().collect();
    let mut next: HashMap<u32, Vec<u32>> = HashMap::new();
    for &t in &region.triangles {
        let tri = mesh.triangles[t];
        for k in 0..3 {
            let a = tri[k];
            let b = tri[(k + 1) % 3];
            let inside = mesh_neighbors(mesh, a, b)
                .into_iter()
                .filter(|other| set.contains(other))
                .count();
            if inside == 1 {
                next.entry(a).or_default().push(b);
            }
        }
    }
    let _ = owner;
    let mut loops = Vec::new();
    let mut used: HashSet<(u32, u32)> = HashSet::new();
    let starts: Vec<u32> = next.keys().copied().collect();
    for start in starts {
        let Some(outs) = next.get(&start) else {
            continue;
        };
        for &first in outs {
            if !used.insert((start, first)) {
                continue;
            }
            let mut loop_verts = vec![start];
            let mut prev = start;
            let mut cur = first;
            let mut guard = 0;
            while cur != start && guard < mesh.vertices.len() + 2 {
                loop_verts.push(cur);
                let Some(cands) = next.get(&cur) else {
                    break;
                };
                let mut chosen = None;
                for &n in cands {
                    if n != prev && used.insert((cur, n)) {
                        chosen = Some(n);
                        break;
                    }
                }
                let Some(n) = chosen else {
                    break;
                };
                prev = cur;
                cur = n;
                guard += 1;
            }
            if loop_verts.len() >= 3 {
                loops.push(loop_verts);
            }
        }
    }
    loops
}

fn mesh_neighbors(mesh: &TriangleMesh, a: u32, b: u32) -> Vec<usize> {
    let mut out = Vec::new();
    for (t, tri) in mesh.triangles.iter().enumerate() {
        for k in 0..3 {
            if edge_key(tri[k], tri[(k + 1) % 3]) == edge_key(a, b) {
                out.push(t);
            }
        }
    }
    out
}

fn chain_edges(
    mesh: &TriangleMesh,
    loop_verts: &[u32],
    region: usize,
    owner: &[usize],
    tolerance: f64,
    body: &mut BoundaryBody,
    vertex_of: &mut HashMap<u32, usize>,
    edge_of: &mut HashMap<EdgeKey, usize>,
) -> Result<Vec<(usize, bool)>, String> {
    let n = loop_verts.len();
    let points: Vec<[f64; 3]> = loop_verts
        .iter()
        .map(|&v| mesh.vertices[v as usize])
        .collect();
    if let Some((center, normal, radius)) = fit_circle(&points, tolerance) {
        let ref_dir = perpendicular(normal);
        // Both faces on this rim split it at the same two vertices, so they
        // share the arcs whichever way each loop walks.
        let mut marks = circle_marks(loop_verts, &points);
        marks.sort_unstable();
        let mut edges = Vec::new();
        for w in 0..marks.len() {
            let i0 = marks[w];
            let i1 = marks[(w + 1) % marks.len()];
            let arc = arc_vertices(loop_verts, i0, i1);
            let v0 = loop_verts[i0];
            let v1 = loop_verts[i1];
            let a0 = vertex(body, vertex_of, mesh, v0);
            let a1 = vertex(body, vertex_of, mesh, v1);
            let key = edge_key_region(&arc, region, owner, mesh);
            let edge = if let Some(&e) = edge_of.get(&key) {
                e
            } else {
                snap_to_circle(body, a0, center, normal, radius);
                snap_to_circle(body, a1, center, normal, radius);
                let curve = circle_curve(body, center, normal, ref_dir, radius);
                // Edges run along increasing angle, from vertices[0] to
                // vertices[1], whichever way this loop walks them.
                let t0 = angle_on(body.vertices[a0], center, normal, ref_dir);
                let t1 = angle_on(body.vertices[a1], center, normal, ref_dir);
                let mut delta = t1 - t0;
                while delta <= -PI {
                    delta += TAU;
                }
                while delta > PI {
                    delta -= TAU;
                }
                let e = if delta >= 0.0 {
                    push_edge(body, curve, [t0, t0 + delta], [a0, a1])
                } else {
                    push_edge(body, curve, [t1, t1 - delta], [a1, a0])
                };
                edge_of.insert(key, e);
                e
            };
            let forward = body.edges[edge].vertices[0] == a0;
            edges.push((edge, forward));
        }
        return Ok(edges);
    }
    // Straight runs, otherwise each mesh edge.
    let mut edges = Vec::new();
    let mut i = 0;
    while i < n {
        let mut j = i + 1;
        while j < n && on_line(&points[i..=j.min(n - 1)], tolerance) && j - i < 64 {
            j += 1;
        }
        if j == i + 1 {
            j = i + 1;
        } else {
            j -= 1;
        }
        if j <= i {
            j = i + 1;
        }
        let v0 = loop_verts[i];
        let v1 = loop_verts[j % n];
        let a0 = vertex(body, vertex_of, mesh, v0);
        let a1 = vertex(body, vertex_of, mesh, v1);
        let mut run: Vec<u32> = (i..=j.min(n)).map(|k| loop_verts[k % n]).collect();
        if run.last() != Some(&v1) {
            run.push(v1);
        }
        let key = edge_key_region(&run, region, owner, mesh);
        let edge = if let Some(&e) = edge_of.get(&key) {
            e
        } else {
            let e = line_edge(body, a0, a1);
            edge_of.insert(key, e);
            e
        };
        let forward = body.edges[edge].vertices[0] == a0;
        edges.push((edge, forward));
        i = j;
        if i >= n {
            break;
        }
    }
    Ok(edges)
}

fn circle_marks(loop_verts: &[u32], points: &[[f64; 3]]) -> Vec<usize> {
    let n = loop_verts.len();
    let start = (0..n).min_by_key(|&i| loop_verts[i]).unwrap_or(0);
    let opposite = (0..n)
        .filter(|&i| i != start)
        .max_by(|&a, &b| {
            distance(points[a], points[start])
                .partial_cmp(&distance(points[b], points[start]))
                .unwrap_or(std::cmp::Ordering::Equal)
        })
        .unwrap_or((start + n / 2) % n);
    vec![start, opposite]
}

fn arc_vertices(loop_verts: &[u32], from: usize, to: usize) -> Vec<u32> {
    let n = loop_verts.len();
    let mut out = vec![loop_verts[from]];
    let mut i = from;
    while i != to && out.len() <= n {
        i = (i + 1) % n;
        out.push(loop_verts[i]);
    }
    out
}

fn edge_key_region(arc: &[u32], region: usize, owner: &[usize], mesh: &TriangleMesh) -> EdgeKey {
    let a = arc[0];
    let b = *arc.last().unwrap_or(&a);
    let other = arc
        .windows(2)
        .find_map(|pair| {
            mesh_neighbors(mesh, pair[0], pair[1])
                .into_iter()
                .map(|t| owner[t])
                .find(|&r| r != region)
        })
        .unwrap_or(region);
    let (lo, hi) = if a < b { (a, b) } else { (b, a) };
    let interior = arc
        .iter()
        .copied()
        .filter(|&v| v != a && v != b)
        .min()
        .unwrap_or(u32::MAX);
    (region.min(other), region.max(other), lo, hi, interior)
}

fn fit_circle(points: &[[f64; 3]], tolerance: f64) -> Option<([f64; 3], [f64; 3], f64)> {
    if points.len() < 6 {
        return None;
    }
    let origin = mean(points);
    let normal = {
        let mut n = [0.0; 3];
        for i in 0..points.len() {
            let a = sub(points[i], origin);
            let b = sub(points[(i + 1) % points.len()], origin);
            n = add(n, cross(a, b));
        }
        unit(n)?
    };
    let mut radius = 0.0;
    for &p in points {
        radius += norm(sub(
            sub(p, origin),
            scale(normal, dot(sub(p, origin), normal)),
        ));
    }
    radius /= points.len() as f64;
    if radius <= tolerance {
        return None;
    }
    for &p in points {
        let d = sub(p, origin);
        let planar = dot(d, normal).abs();
        let radial = norm(sub(d, scale(normal, dot(d, normal))));
        if planar > tolerance || (radial - radius).abs() > tolerance {
            return None;
        }
    }
    Some((origin, normal, radius))
}

fn on_line(points: &[[f64; 3]], tolerance: f64) -> bool {
    if points.len() < 2 {
        return true;
    }
    let a = points[0];
    let b = points[points.len() - 1];
    let dir = match unit(sub(b, a)) {
        Some(d) => d,
        None => return false,
    };
    points.iter().all(|&p| {
        let d = sub(p, a);
        norm(sub(d, scale(dir, dot(d, dir)))) <= tolerance
    })
}

fn angle_on(p: [f64; 3], center: [f64; 3], normal: [f64; 3], ref_dir: [f64; 3]) -> f64 {
    let d = sub(p, center);
    let x = dot(d, ref_dir);
    let y = dot(d, cross(normal, ref_dir));
    y.atan2(x)
}

fn snap_to_circle(
    body: &mut BoundaryBody,
    v: usize,
    center: [f64; 3],
    normal: [f64; 3],
    radius: f64,
) {
    let p = body.vertices[v];
    let d = sub(p, center);
    let planar = sub(d, scale(normal, dot(d, normal)));
    if let Some(dir) = unit(planar) {
        body.vertices[v] = add(center, scale(dir, radius));
    }
}

fn face_reversed(mesh: &TriangleMesh, region: &Region, surf: Surf) -> bool {
    let t = region.triangles[0];
    let p = corners(mesh, t);
    let n = unit_normal(&p);
    let c = scale(add(add(p[0], p[1]), p[2]), 1.0 / 3.0);
    dot(n, surface_normal(surf, c)) < 0.0
}

fn surface_normal(surf: Surf, p: [f64; 3]) -> [f64; 3] {
    match surf {
        Surf::Plane { normal, .. } => normal,
        Surf::Cylinder { origin, axis, .. } | Surf::Cone { origin, axis, .. } => {
            let d = sub(p, origin);
            unit(sub(d, scale(axis, dot(d, axis)))).unwrap_or([1.0, 0.0, 0.0])
        }
        Surf::Sphere { center, .. } => unit(sub(p, center)).unwrap_or([0.0, 0.0, 1.0]),
        Surf::Torus {
            center,
            axis,
            major,
            ..
        } => {
            let d = sub(p, center);
            let h = dot(d, axis);
            let radial = sub(d, scale(axis, h));
            let ring = add(
                center,
                scale(unit(radial).unwrap_or([1.0, 0.0, 0.0]), major),
            );
            unit(sub(p, ring)).unwrap_or([0.0, 0.0, 1.0])
        }
    }
}

fn boundary_surface(surf: Surf) -> BoundarySurface {
    match surf {
        Surf::Plane { origin, normal } => BoundarySurface::Plane {
            origin,
            normal,
            u_dir: perpendicular(normal),
        },
        Surf::Cylinder {
            origin,
            axis,
            radius,
        } => BoundarySurface::Cone {
            origin,
            axis,
            ref_dir: perpendicular(axis),
            radius,
            half_angle: 0.0,
        },
        Surf::Cone {
            origin,
            axis,
            radius,
            half_angle,
        } => BoundarySurface::Cone {
            origin,
            axis,
            ref_dir: perpendicular(axis),
            radius,
            half_angle,
        },
        Surf::Sphere { center, radius } => BoundarySurface::Sphere {
            center,
            axis: [0.0, 0.0, 1.0],
            ref_dir: [1.0, 0.0, 0.0],
            radius,
        },
        Surf::Torus {
            center,
            axis,
            major,
            minor,
        } => BoundarySurface::Torus {
            center,
            axis,
            ref_dir: perpendicular(axis),
            major,
            minor,
        },
    }
}

fn axis_of(surf: Surf) -> ([f64; 3], [f64; 3]) {
    match surf {
        Surf::Cylinder { origin, axis, .. } | Surf::Cone { origin, axis, .. } => (origin, axis),
        _ => ([0.0; 3], [0.0, 0.0, 1.0]),
    }
}

fn perpendicular(axis: [f64; 3]) -> [f64; 3] {
    let helper = if axis[0].abs() < 0.9 {
        [1.0, 0.0, 0.0]
    } else {
        [0.0, 1.0, 0.0]
    };
    unit(cross(axis, helper)).unwrap_or([1.0, 0.0, 0.0])
}

fn push_vertex(body: &mut BoundaryBody, p: [f64; 3]) -> usize {
    body.vertices.push(p);
    body.vertices.len() - 1
}

fn line_edge(body: &mut BoundaryBody, a: usize, b: usize) -> usize {
    let pa = body.vertices[a];
    let pb = body.vertices[b];
    let dir = unit(sub(pb, pa)).unwrap_or([1.0, 0.0, 0.0]);
    let curve = body.curves.len();
    body.curves.push(BoundaryCurve::Line { origin: pa, dir });
    let length = distance(pa, pb).max(1e-12);
    push_edge(body, curve, [0.0, length], [a, b])
}

fn circle_curve(
    body: &mut BoundaryBody,
    center: [f64; 3],
    normal: [f64; 3],
    ref_dir: [f64; 3],
    radius: f64,
) -> usize {
    let curve = body.curves.len();
    body.curves.push(BoundaryCurve::Ellipse {
        center,
        normal,
        major_dir: ref_dir,
        major: radius,
        minor: radius,
    });
    curve
}

fn push_edge(
    body: &mut BoundaryBody,
    curve: usize,
    range: [f64; 2],
    vertices: [usize; 2],
) -> usize {
    body.edges.push(BoundaryEdge {
        curve,
        range,
        vertices,
    });
    body.edges.len() - 1
}

fn assign_shells(
    mesh: &TriangleMesh,
    regions: &[Region],
    owner: &[usize],
    body: &mut BoundaryBody,
) {
    let _ = (mesh, regions, owner);
    // One shell of every face. Cavities stay with Faceted solid when
    // Reconstruct cannot separate them; a single closed shell is the
    // common case.
    body.shells = vec![(0..body.faces.len()).collect()];
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::boundary::BoundarySurface;
    use crate::mesh_tools::synthetic::{noisy_box, noisy_cylinder, noisy_sphere, torus};

    fn surfaces(boundary: &BoundaryBody) -> (usize, usize, usize, usize, usize) {
        let mut plane = 0;
        let mut cylinder = 0;
        let mut cone = 0;
        let mut sphere = 0;
        let mut torus = 0;
        for surface in &boundary.surfaces {
            match surface {
                BoundarySurface::Plane { .. } => plane += 1,
                BoundarySurface::Cone { half_angle, .. } if half_angle.abs() < 1e-8 => {
                    cylinder += 1
                }
                BoundarySurface::Cone { .. } => cone += 1,
                BoundarySurface::Sphere { .. } => sphere += 1,
                BoundarySurface::Torus { .. } => torus += 1,
                _ => {}
            }
        }
        (plane, cylinder, cone, sphere, torus)
    }

    fn assert_closed_shell(boundary: &BoundaryBody) {
        let mut uses = vec![0usize; boundary.edges.len()];
        for face in &boundary.faces {
            for loop_ in &face.loops {
                for &(edge, _) in loop_ {
                    uses[edge] += 1;
                }
            }
        }
        assert!(uses.iter().all(|&count| count == 2), "edge uses {uses:?}");
        let mut faces_of = vec![Vec::new(); boundary.edges.len()];
        for (face_index, face) in boundary.faces.iter().enumerate() {
            for loop_ in &face.loops {
                let mut seen = HashSet::new();
                let mut prev = None;
                for &(edge, forward) in loop_ {
                    assert!(seen.insert(edge), "face {face_index} repeats edge {edge}");
                    faces_of[edge].push(face_index);
                    let start = if forward {
                        boundary.edges[edge].vertices[0]
                    } else {
                        boundary.edges[edge].vertices[1]
                    };
                    let end = if forward {
                        boundary.edges[edge].vertices[1]
                    } else {
                        boundary.edges[edge].vertices[0]
                    };
                    if let Some(previous) = prev {
                        assert_eq!(previous, start, "face {face_index} loop breaks");
                    }
                    prev = Some(end);
                }
            }
        }
        assert!(
            faces_of
                .iter()
                .all(|faces| faces.len() == 2 && faces[0] != faces[1]),
            "edges not shared by two faces: {faces_of:?}"
        );
        let mut forward = vec![0i32; boundary.edges.len()];
        for face in &boundary.faces {
            for loop_ in &face.loops {
                for &(edge, dir) in loop_ {
                    forward[edge] += if dir { 1 } else { -1 };
                }
            }
        }
        assert!(
            forward.iter().all(|&count| count == 0),
            "edge directions {forward:?}"
        );
    }

    #[test]
    fn a_cube_of_twelve_triangles_becomes_six_planes() {
        let mesh = noisy_box([10.0, 10.0, 10.0], 1, 0.0);
        let built = reconstruct_solid(&mesh, 0.05, 0.5_f64.to_radians()).unwrap();
        assert_eq!(
            built.boundary.faces.len(),
            6,
            "{}",
            built.boundary.faces.len()
        );
    }

    #[test]
    fn a_box_becomes_six_planes() {
        let mesh = noisy_box([30.0, 20.0, 10.0], 2, 0.0);
        let built = reconstruct_solid(&mesh, 0.05, 0.5_f64.to_radians()).unwrap();
        let (planes, cylinders, _, _, _) = surfaces(&built.boundary);
        assert_eq!(planes, 6, "{planes}");
        assert_eq!(cylinders, 0);
        assert_eq!(
            built.boundary.faces.len(),
            6,
            "{}",
            built.boundary.faces.len()
        );
        assert!(built.volume > 5000.0);
    }

    #[test]
    fn a_cylinder_becomes_a_wall_and_two_caps() {
        let mesh = noisy_cylinder(10.0, 12.0, 32, 2, 0.0);
        let built = reconstruct_solid(&mesh, 0.05, 0.5_f64.to_radians()).unwrap();
        assert!(built.cylinders >= 1, "cylinders {}", built.cylinders);
        assert!(built.planes >= 2, "planes {}", built.planes);
        let (_, cylinders, _, _, _) = surfaces(&built.boundary);
        assert!(cylinders >= 1);
        assert!(
            built.boundary.faces.len() >= 4 && built.boundary.faces.len() <= 8,
            "faces {}",
            built.boundary.faces.len()
        );
        assert_closed_shell(&built.boundary);
        for edge in &built.boundary.edges {
            if matches!(
                built.boundary.curves[edge.curve],
                BoundaryCurve::Line { .. }
            ) {
                let a = built.boundary.vertices[edge.vertices[0]];
                let b = built.boundary.vertices[edge.vertices[1]];
                assert!(
                    (a[0] - b[0]).abs() < 1e-6 && (a[1] - b[1]).abs() < 1e-6,
                    "seam {a:?} {b:?}"
                );
            }
        }
    }

    #[test]
    fn a_sphere_becomes_spherical_faces() {
        let mesh = noisy_sphere([0.0, 0.0, 0.0], 10.0, 24, 12, 0.0);
        let built = reconstruct_solid(&mesh, 0.05, 8.0_f64.to_radians()).unwrap();
        assert!(built.spheres >= 1, "spheres {}", built.spheres);
        assert!(built.boundary.faces.len() >= 4);
        assert_closed_shell(&built.boundary);
    }

    #[test]
    fn a_torus_becomes_toroidal_faces() {
        let mesh = torus(12.0, 3.0, 32, 16);
        let built = reconstruct_solid(&mesh, 0.08, 8.0_f64.to_radians()).unwrap();
        assert!(built.tori >= 1, "tori {}", built.tori);
        assert!(built.boundary.faces.len() >= 4);
        assert_closed_shell(&built.boundary);
    }

    #[test]
    fn an_open_mesh_is_refused() {
        let mut mesh = noisy_box([10.0, 10.0, 10.0], 1, 0.0);
        mesh.triangles.pop();
        let error = reconstruct_solid(&mesh, 0.05, 0.5).unwrap_err();
        assert!(error.contains("closed"), "{error}");
    }
}
