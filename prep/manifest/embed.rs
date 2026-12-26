//! The manifest that is built into the tool. `README.md` beside this file says how to make it.

/// `None` until the owner has made `rmge01.json`. Then: `Some(include_str!("rmge01.json"))`.
pub const RMGE01: Option<&str> = None;
