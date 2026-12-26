//! J3D files: models, material tables, animations, and the sound tables that go with them.
//!
//! | file | becomes |
//! |---|---|
//! | `.bdl`, `.bmd` | the model for the CPU, and up to three GPU parts: `vertices`, `commands`, `pixels` |
//! | `.bmt` | the same without a mesh |
//! | animations | one file, same layout, little-endian |
//! | `.bas` | the same |
//!
//! What is in them: `docs/model-format.md` and `docs/mesh-format.md`.

pub mod anim;
mod check;
mod mesh;
pub mod model;
pub mod pattern;
mod swap;
#[cfg(test)]
mod testkit;
#[cfg(test)]
pub(crate) mod tests;
mod vertex;

use super::{ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::{Kind, FLAG_GPU};

pub struct Model;

impl Converter for Model {
    fn name(&self) -> &'static str {
        "model"
    }

    fn matches(&self, input: &Input) -> bool {
        model::is_model(input.data)
    }

    /// Eight known bytes. Names wouldn't do: the sound data has `.bmt` files of its own.
    fn by_signature(&self) -> bool {
        true
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let m = model::convert_with(input.path, input.data, input.patterns)
            .map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::MODEL,
            flags: 0,
            data: m.main,
        })?;
        for (part, kind, data) in [
            ("vertices", Kind::MODEL, m.vertices),
            ("commands", Kind::MODEL, m.commands),
            ("pixels", Kind::TEXTURE, m.pixels),
        ] {
            if !data.is_empty() {
                emit(Output {
                    path: format!("{}/{part}", input.path),
                    kind,
                    flags: FLAG_GPU,
                    data,
                })?;
            }
        }
        Ok(())
    }
}

pub struct Animation;

impl Converter for Animation {
    fn name(&self) -> &'static str {
        "animation"
    }

    fn matches(&self, input: &Input) -> bool {
        anim::is_animation(input.data)
    }

    fn by_signature(&self) -> bool {
        true
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = anim::convert(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::ANIMATION,
            flags: 0,
            data,
        })
    }
}

/// `.bas`: which sounds an animation plays, and when.
pub struct SoundAnimation;

impl Converter for SoundAnimation {
    fn name(&self) -> &'static str {
        "sound-animation"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["bas"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = anim::convert_sounds(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::ANIMATION,
            flags: 0,
            data,
        })
    }
}
