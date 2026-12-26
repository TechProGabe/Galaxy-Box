//! Galaxy-Box prep library.
//!
//! Built twice: natively for `gxprep`, and to wasm32 for the web page. So nothing here opens files, starts
//! threads or reads the clock. Callers pass bytes in and take bytes out through the traits in [`pack`].

#![forbid(unsafe_code)]

pub mod census;
pub mod conv;
pub mod disc;
pub mod pack;
pub mod plan;
mod squeeze;
pub mod xiso;
