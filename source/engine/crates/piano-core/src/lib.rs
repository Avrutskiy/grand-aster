//! Physics-based piano engine. Framework-agnostic: hosts (plugin, standalone,
//! offline renderer) wrap [`engine::Engine`].

pub mod action;
pub mod board;
pub mod body;
pub mod case;
pub mod donor;
mod cast_plate;
mod cast_air;
mod wood_case;
pub mod complex;
pub mod denormal;
pub mod duplex;
pub mod eigen;
pub mod engine;
pub mod fem;
pub mod forced;
pub mod hammer;
pub mod instrument;
pub mod key_voicing;
pub mod limiter;
pub mod live;
pub mod macros;
pub mod mics;
pub mod modal;
pub mod note_model;
pub mod observe;
pub mod par;
pub mod params;
pub mod room;
mod simd;
pub mod soundboard;
mod sympathetic_strike;
pub mod structure;
pub mod unison;
pub mod upsample;
pub mod voice;

pub use engine::{Engine, EngineConfig, Event, Quality, TimedEvent, WireSource};
pub use live::LiveParam;
pub use observe::Observation;

pub mod wire_contact;

// Fixed trial 22 parameters. Legacy diagnostics are disabled even if the
// calling program sets an environment variable with the same name.
mod settings {
    pub const WIRE_SPACING_M: f64 = 0.0035;
    pub const PREP_THREADS: usize = 4;

    pub fn var(_: &str) -> Result<String, std::env::VarError> {
        Err(std::env::VarError::NotPresent)
    }

    pub fn var_os(_: &str) -> Option<std::ffi::OsString> {
        None
    }
}
