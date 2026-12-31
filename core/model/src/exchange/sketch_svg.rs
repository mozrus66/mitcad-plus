// SPDX-License-Identifier: MIT
//! A sketch's curves in an SVG file at true millimetre scale (MitCad Plus):
//! one SVG user unit is one millimetre, and the file's width and height are
//! the sketch's size in millimetres. Sketch coordinates, Y up; the file
//! flips Y so the drawing reads as the sketch does.

use std::fmt::Write as _;
use std::fs;

use super::sketch_iges::export_curves;
use super::{LengthUnit, invalid};
use crate::document::{Document, ModelError};
use crate::features::FeatureDef;
use crate::ids::FeatureUid;
use crate::kernel::Kernel;
use crate::sketch::geometry::Curve2;

fn xml(text: &str) -> String {
    text.replace('&', "&amp;")
        .replace('<', "&lt;")
        .replace('>', "&gt;")
        .replace('"', "&quot;")
}

fn path_of(curve: &Curve2) -> String {
    let (t0, t1) = curve.domain();
    let points = curve.sample(t0, t1);
    let mut path = String::new();
    for (i, point) in points.iter().enumerate() {
        let _ = write!(
            path,
            "{}{:.6} {:.6} ",
            if i == 0 { "M " } else { "L " },
            point[0],
            point[1]
        );
    }
    path
}

impl<K: Kernel> Document<K> {
    /// Writes the sketch's curves to an SVG file. One user unit is one
    /// millimetre. `unit` is accepted so the export command can pass the
    /// design's unit; the file itself is always millimetres.
    pub fn export_sketch_svg(
        &self,
        sketch: FeatureUid,
        path: &str,
        _unit: LengthUnit,
        construction: bool,
    ) -> Result<usize, ModelError> {
        let entry = self
            .feature(sketch)
            .ok_or(ModelError::NoSuchFeature(sketch))?;
        let FeatureDef::Sketch(def) = &entry.def else {
            return Err(invalid(format!(
                "{} ({sketch}) is not a sketch",
                entry.name
            )));
        };
        if !self.status(sketch).is_some_and(|s| s.is_ok()) {
            return Err(invalid(format!(
                "{} has no result to export (it failed, is suppressed or is after the marker)",
                entry.name
            )));
        }
        let output = self
            .sketch_output(sketch)
            .ok_or_else(|| invalid(format!("{} has no result to export", entry.name)))?;
        let curves = export_curves(def, output, construction);
        if curves.is_empty() {
            return Err(invalid(format!("{} has no curves to export", entry.name)));
        }
        let mut min_x = f64::INFINITY;
        let mut min_y = f64::INFINITY;
        let mut max_x = f64::NEG_INFINITY;
        let mut max_y = f64::NEG_INFINITY;
        let mut paths = Vec::new();
        for curve in &curves {
            let (lo, hi) = curve.curve.bounds();
            min_x = min_x.min(lo[0]);
            min_y = min_y.min(lo[1]);
            max_x = max_x.max(hi[0]);
            max_y = max_y.max(hi[1]);
            paths.push((curve.helper, path_of(curve.curve)));
        }
        if !min_x.is_finite() {
            return Err(invalid(format!("{} has no curves to export", entry.name)));
        }
        let margin = 1.0;
        let width = (max_x - min_x).max(0.0) + 2.0 * margin;
        let height = (max_y - min_y).max(0.0) + 2.0 * margin;
        let mut svg = String::new();
        let _ = writeln!(svg, r#"<?xml version="1.0" encoding="UTF-8"?>"#);
        let _ = writeln!(
            svg,
            r#"<svg xmlns="http://www.w3.org/2000/svg" width="{width:.6}mm" height="{height:.6}mm" viewBox="0 0 {width:.6} {height:.6}">"#
        );
        let _ = writeln!(
            svg,
            "<!-- {} : 1 SVG unit = 1 mm, sketch coordinates -->",
            xml(&entry.name)
        );
        // Sketch Y grows up; SVG Y grows down. Shift so the bounds sit in the margin.
        let _ = writeln!(
            svg,
            r##"<g transform="translate({:.6} {:.6}) scale(1 -1)" fill="none" stroke="#111" stroke-width="0.2">"##,
            margin - min_x,
            margin + max_y
        );
        for (helper, path) in &paths {
            let stroke = if *helper { "#888" } else { "#111" };
            let _ = writeln!(svg, r#"<path d="{}" stroke="{stroke}"/>"#, path.trim());
        }
        svg.push_str("</g>\n</svg>\n");
        fs::write(path, svg).map_err(|e| invalid(format!("{path}: {e}")))?;
        Ok(paths.len())
    }
}
