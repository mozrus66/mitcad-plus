// SPDX-License-Identifier: MIT
//! Cleanup of imported bodies: merge faces on one surface, and list fillet
//! faces (`geometry/include/mitcad/geometry/cleanup.hpp`).

#[cxx::bridge(namespace = "mitcad::bridge")]
pub mod ffi {
    struct FilletFaceData {
        face: String,
        radius: f64,
        convex: bool,
    }

    unsafe extern "C++" {
        include!("bridge/cleanup.hpp");
        include!("bridge/trycatch.hpp");

        #[namespace = "mitcad::geometry"]
        type Shape = crate::kernel::shape::ffi::Shape;

        fn unify_same_domain(body: &Shape) -> Result<SharedPtr<Shape>>;
        fn fillet_faces(body: &Shape) -> Result<Vec<FilletFaceData>>;
    }
}

use cxx::SharedPtr;
use mitcad_model::kernel::{FilletFace, KernelError};
use mitcad_model::FaceName;

use super::{Shape, failed, occt};

pub fn unify_same_domain(body: &SharedPtr<Shape>) -> Result<SharedPtr<Shape>, KernelError> {
    ffi::unify_same_domain(occt(body)?).map_err(failed)
}

pub fn fillet_faces(body: &SharedPtr<Shape>) -> Result<Vec<FilletFace>, KernelError> {
    let rows = ffi::fillet_faces(occt(body)?).map_err(failed)?;
    rows.into_iter()
        .map(|row| {
            let face = row
                .face
                .parse::<FaceName>()
                .map_err(|e| KernelError::failed(format!("fillet face name: {e}")))?;
            Ok(FilletFace {
                face,
                radius: row.radius,
                convex: row.convex,
            })
        })
        .collect()
}
