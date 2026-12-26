//! The prep library behind the web page. `steps` is the work, `abi` the functions the page's workers call.
//!
//! The interface is written by hand: a few numbers and byte buffers, so it needs no generator and no generated code.

#[cfg(target_arch = "wasm32")]
mod abi;
pub mod steps;
