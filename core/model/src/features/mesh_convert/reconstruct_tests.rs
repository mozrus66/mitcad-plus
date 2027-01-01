// SPDX-License-Identifier: MIT
//! Convert Mesh's Reconstruct mode on the mock kernel: a box mesh becomes a
//! new solid of six faces and the mesh body is hidden.

use serde_json::json;

use crate::Document;
use crate::exchange::{BaseInput, ImportBody};
use crate::features::FeatureDef;
use crate::ids::BodyUid;
use crate::test_support::{block, def};
use crate::testing::{MockKernel, MockShape};

fn block_and_mesh() -> (Document<MockKernel>, BodyUid) {
    let mut b = block();
    let imported = b
        .doc
        .add_base_feature(BaseInput {
            name: Some("scan".to_owned()),
            ..BaseInput::new(vec![ImportBody {
                name: Some("Scan".to_owned()),
                color: None,
                shape: MockShape::imported("mesh", 1),
                face_colors: Vec::new(),
            }])
        })
        .unwrap();
    (b.doc, imported.bodies[0].uid)
}

#[test]
fn reconstruct_adds_a_solid_of_the_box_mesh_and_hides_it() {
    let (mut doc, mesh) = block_and_mesh();
    let uid = doc
        .add_feature(
            &def(
                json!({"type": "mesh_convert", "body": "F3.b0", "tolerance": 0.05,
                        "mode": "reconstruct", "angle": "0.5 deg"}),
            ),
            None,
        )
        .unwrap()
        .uid;
    assert!(doc.status(uid).unwrap().is_ok(), "{:?}", doc.status(uid));
    let solid = BodyUid::new(uid, 0);
    let shape = doc.body_shape(solid).unwrap();
    assert_eq!(shape.faces.len(), 6, "{}", shape.faces.len());
    assert!(!doc.body_attributes(mesh).visible);
    assert!(doc.body_attributes(solid).visible);
    let FeatureDef::MeshConvert(convert) = &doc.feature(uid).unwrap().def else {
        panic!("not mesh_convert");
    };
    assert_eq!(
        convert.mode,
        crate::features::mesh_convert::ConvertMode::Reconstruct
    );
}
