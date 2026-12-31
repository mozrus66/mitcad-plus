// SPDX-License-Identifier: MIT
//! Delete redundant topology: merges faces of one body that lie on the same
//! surface and drops the edges and vertices that then bound nothing. The
//! body's shape stays; only the extra faces and edges of an import or a
//! split go. Faces that were joined keep the names of the faces they came
//! from.

use std::marker::PhantomData;

use serde::{Deserialize, Serialize};

use super::face_refs::kernel_error;
use super::mapping::map_params;
use super::{
    BodyChange, ChangedBodies, CheckContext, EvalContext, Evaluate, FeatureInfo, FeatureOutput,
    References,
};
use crate::ids::BodyUid;
use crate::kernel::Kernel;
use crate::parameters::ParamId;

/// Has no values; `P` only matches the other feature types.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct DeleteRedundantDef<P = ParamId> {
    pub body: BodyUid,
    #[serde(skip)]
    pub values: PhantomData<P>,
}

impl<P> DeleteRedundantDef<P> {
    pub const TYPE: &'static str = "delete_redundant";
    pub const BASE_NAME: &'static str = "DeleteRedundant";

    map_params! {
        DeleteRedundantDef {
            body: copy,
            values: phantom,
        }
    }
}

impl FeatureInfo for DeleteRedundantDef {
    fn references(&self) -> References {
        let mut references = References::default();
        references.body(self.body);
        references
    }

    fn check(&self, ctx: &CheckContext<'_>) -> Result<(), String> {
        ctx.body(self.body)
    }

    fn changed_bodies(&self) -> ChangedBodies {
        ChangedBodies::these([self.body])
    }

    fn stored(&self) -> bool {
        true
    }
}

impl<K: Kernel> Evaluate<K> for DeleteRedundantDef {
    fn evaluate(&self, ctx: &mut EvalContext<'_, K>) -> Result<FeatureOutput<K::Shape>, String> {
        let shape = ctx.surface_body(self.body)?;
        let before = ctx.kernel.faces(&shape).map(|f| f.len()).unwrap_or(0);
        let cleaned = ctx
            .kernel
            .unify_same_domain(&shape)
            .map_err(kernel_error)?;
        let after = ctx.kernel.faces(&cleaned).map(|f| f.len()).unwrap_or(before);
        if after < before {
            ctx.remark(
                format!(
                    "Merged faces on the same surface: {before} faces became {after}."
                ),
                Vec::new(),
            );
        } else {
            ctx.remark(
                "No redundant faces or edges were found; the body is unchanged.",
                Vec::new(),
            );
        }
        Ok(FeatureOutput {
            changes: vec![BodyChange::Set(self.body, cleaned)],
            ..FeatureOutput::default()
        })
    }
}
