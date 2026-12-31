// SPDX-License-Identifier: MIT
//! Delete redundant topology and remove fillets (MitCad Plus) on the mock
//! kernel: the features are stored, evaluated and refused in words. The
//! geometry is `geometry.cleanup`'s and `cli.plus_cleanup`'s.

use serde_json::{Value, json};

use mitcad_model::ids::FeatureUid;
use mitcad_model::test_support::{block, def};
use mitcad_model::testing::MockKernel;
use mitcad_model::Document;

fn add(doc: &mut Document<MockKernel>, value: Value) -> FeatureUid {
    doc.add_feature(&def(value), None).unwrap().uid
}

#[test]
fn delete_redundant_and_remove_fillets_are_timeline_features() {
    let mut b = block();
    let cleaned = add(
        &mut b.doc,
        json!({"type": "delete_redundant", "body": "F2.b0"}),
    );
    let status = b.doc.status(cleaned).cloned().expect("recomputed");
    assert!(status.is_ok(), "{status:?}");

    // The mock lists every face as a fillet of radius 1, so a filter that
    // matches none fails on recompute, and one that matches removes them.
    let none = add(
        &mut b.doc,
        json!({"type": "remove_fillets", "body": "F2.b0", "radius_min": 10}),
    );
    let status = b.doc.status(none).cloned().expect("recomputed");
    let words = format!("{status:?}");
    assert!(
        words.contains("no fillets match the radius and convexity"),
        "{words}"
    );
    let removed = add(
        &mut b.doc,
        json!({"type": "remove_fillets", "body": "F2.b0", "radius_max": 2, "convexity": "any"}),
    );
    let status = b.doc.status(removed).cloned().expect("recomputed");
    assert!(status.is_ok(), "{status:?}");

    let saved = b.doc.to_json();
    assert!(saved.contains("\"delete_redundant\""), "{saved}");
    assert!(saved.contains("\"remove_fillets\""), "{saved}");
    let opened = Document::from_json(&saved, MockKernel::default()).expect("opened");
    assert_eq!(opened.features().count(), b.doc.features().count());
}
