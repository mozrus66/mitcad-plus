// SPDX-License-Identifier: MIT
//! A sketch written to an SVG file at true millimetre scale (MitCad Plus):
//! one user unit is one millimetre, the file's width and height are the
//! sketch's size, and a file of another type is still refused.

use serde_json::{Value, json};

use mitcad_model::Document;
use mitcad_model::test_support::block;
use mitcad_model::testing::{MockKernel, remove_temp, unique_temp_dir};
use mitcad_model_api::DocumentApi;

fn command(doc: &mut Document<MockKernel>, command: Value) -> Value {
    let result = doc
        .command(&command.to_string())
        .unwrap_or_else(|e| panic!("{command}: {e}"));
    serde_json::from_str(&result).unwrap()
}

fn rejected(doc: &mut Document<MockKernel>, command: Value) -> String {
    doc.command(&command.to_string()).unwrap_err().to_string()
}

#[test]
fn a_sketch_goes_to_an_svg_file_at_millimetre_scale() {
    let mut b = block();
    let dir = unique_temp_dir("plus-sketch-svg");
    let path = dir.join("sketch.svg").to_str().unwrap().to_owned();
    let result = command(
        &mut b.doc,
        json!({"cmd": "export_sketch", "sketch": "Sketch1", "path": path}),
    );
    assert_eq!(result["format"], "svg", "{result}");
    assert_eq!(result["curves"], 4, "{result}");
    assert_eq!(result["units"], "mm", "{result}");
    let text = std::fs::read_to_string(&path).expect("svg written");
    assert!(text.contains("width=\""), "{text}");
    assert!(text.contains("mm\""), "{text}");
    assert!(text.contains("1 SVG unit = 1 mm"), "{text}");
    // The 60 x 40 rectangle plus a 1 mm margin on each side.
    assert!(text.contains("62.000000mm"), "{text}");
    assert!(text.contains("42.000000mm"), "{text}");

    let other = dir.join("sketch.pdf").to_str().unwrap().to_owned();
    let error = rejected(
        &mut b.doc,
        json!({"cmd": "export_sketch", "sketch": "Sketch1", "path": other}),
    );
    assert!(
        error.contains("sketches are exported to .svg, .iges or .dxf files"),
        "{error}"
    );
    remove_temp(&dir);
}
