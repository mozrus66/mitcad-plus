// SPDX-License-Identifier: MIT
//! Remove fillets: finds fillet faces of one body (cylinders, tori and
//! spheres that meet their neighbours smoothly) whose radius and convexity
//! match the filter, and deletes them so the neighbouring faces close the
//! gap. A fillet the kernel cannot remove is left, and the feature says so.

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
use crate::topo::FaceName;

/// Which fillets to remove.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum FilletConvexity {
    #[default]
    Any,
    Convex,
    Concave,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
#[serde(bound(deserialize = "P: serde::Deserialize<'de>"))]
pub struct RemoveFilletsDef<P = ParamId> {
    pub body: BodyUid,
    /// Smallest radius to remove, millimetres. Left out: no lower bound.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub radius_min: Option<P>,
    /// Largest radius to remove, millimetres. Left out: no upper bound.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub radius_max: Option<P>,
    #[serde(default, skip_serializing_if = "is_any")]
    pub convexity: FilletConvexity,
    #[serde(skip)]
    pub values: PhantomData<P>,
}

fn is_any(value: &FilletConvexity) -> bool {
    *value == FilletConvexity::Any
}

impl<P> RemoveFilletsDef<P> {
    pub const TYPE: &'static str = "remove_fillets";
    pub const BASE_NAME: &'static str = "RemoveFillets";

    map_params! {
        RemoveFilletsDef {
            body: copy,
            radius_min: option,
            radius_max: option,
            convexity: copy,
            values: phantom,
        }
    }
}

impl FeatureInfo for RemoveFilletsDef {
    fn references(&self) -> References {
        let mut references = References::default();
        references.body(self.body);
        references.params.extend(self.radius_min);
        references.params.extend(self.radius_max);
        references
    }

    fn check(&self, ctx: &CheckContext<'_>) -> Result<(), String> {
        ctx.body(self.body)
    }

    fn check_values(&self, value: &dyn Fn(ParamId) -> f64) -> Result<(), String> {
        let min = self.radius_min.map(&value);
        let max = self.radius_max.map(&value);
        for radius in [min, max].into_iter().flatten() {
            if !(radius.is_finite() && radius > 0.0) {
                return Err(format!(
                    "a fillet radius must be greater than zero, got {radius}"
                ));
            }
        }
        if let (Some(min), Some(max)) = (min, max)
            && min > max
        {
            return Err("the smallest fillet radius is greater than the largest".to_owned());
        }
        Ok(())
    }

    fn changed_bodies(&self) -> ChangedBodies {
        ChangedBodies::these([self.body])
    }

    fn stored(&self) -> bool {
        true
    }
}

impl<K: Kernel> Evaluate<K> for RemoveFilletsDef {
    fn evaluate(&self, ctx: &mut EvalContext<'_, K>) -> Result<FeatureOutput<K::Shape>, String> {
        let shape = ctx.surface_body(self.body)?;
        let min = self.radius_min.map(|id| ctx.param(id)).transpose()?;
        let max = self.radius_max.map(|id| ctx.param(id)).transpose()?;
        let found = ctx.kernel.fillet_faces(&shape).map_err(kernel_error)?;
        let mut faces: Vec<FaceName> = Vec::new();
        for fillet in found {
            if let Some(min) = min
                && fillet.radius + 1e-6 < min
            {
                continue;
            }
            if let Some(max) = max
                && fillet.radius - 1e-6 > max
            {
                continue;
            }
            let keep = match self.convexity {
                FilletConvexity::Any => true,
                FilletConvexity::Convex => fillet.convex,
                FilletConvexity::Concave => !fillet.convex,
            };
            if keep {
                faces.push(fillet.face);
            }
        }
        if faces.is_empty() {
            return Err("no fillets match the radius and convexity".to_owned());
        }
        let mut current = shape;
        let mut removed = 0usize;
        let mut left = Vec::new();
        // Delete together first; if the neighbours cannot close every gap,
        // remove the fillets one at a time and keep those that heal.
        match ctx.kernel.delete_faces(ctx.uid, &current, &faces) {
            Ok(healed) => {
                removed = faces.len();
                current = healed;
            }
            Err(_) => {
                for face in &faces {
                    match ctx
                        .kernel
                        .delete_faces(ctx.uid, &current, std::slice::from_ref(face))
                    {
                        Ok(healed) => {
                            current = healed;
                            removed += 1;
                        }
                        Err(_) => left.push(face.to_string()),
                    }
                }
            }
        }
        if removed == 0 {
            return Err(
                "the fillets cannot be removed: the neighbouring faces do not close the gap"
                    .to_owned(),
            );
        }
        if !left.is_empty() {
            ctx.remark(
                format!(
                    "Fillets removed: {removed}; fillets left: {}.",
                    left.len()
                ),
                Vec::new(),
            );
        }
        Ok(FeatureOutput {
            changes: vec![BodyChange::Set(self.body, current)],
            ..FeatureOutput::default()
        })
    }
}
