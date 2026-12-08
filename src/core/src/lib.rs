// SPDX-License-Identifier: Apache-2.0
//! Typst core built directly on the official Typst crates.

pub mod ffi;
mod session;
mod world;

pub use session::*;
pub use world::Options;

#[derive(Debug)]
pub struct CoreError {
    pub status: i32,
    pub message: String,
}

impl CoreError {
    pub fn invalid_argument(message: impl Into<String>) -> Self {
        Self {
            status: 1,
            message: message.into(),
        }
    }

    pub fn invalid_state(message: impl Into<String>) -> Self {
        Self {
            status: 2,
            message: message.into(),
        }
    }

    pub fn io(message: impl Into<String>) -> Self {
        Self {
            status: 3,
            message: message.into(),
        }
    }
}

impl std::fmt::Display for CoreError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

impl std::error::Error for CoreError {}
