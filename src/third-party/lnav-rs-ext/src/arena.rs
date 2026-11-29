//! Copying strings into a C++ arena so they can be handed back as lnav
//! `string_fragment`s, without a Rust heap allocation for each one.

use crate::ffi;
use cxx::{type_id, ExternType};
use serde::Serialize;
use std::cell::RefCell;
use std::fmt::Display;
use std::io::Write;
use std::os::raw::c_char;
use std::pin::Pin;

/// The layout of lnav's `string_fragment`: the string and the begin and end
/// offsets of the fragment in it.  `lnav_ffi.hh` checks that they match.
#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct StringFragment {
    string: *const c_char,
    begin: i32,
    end: i32,
}

unsafe impl ExternType for StringFragment {
    type Id = type_id!("string_fragment");
    type Kind = cxx::kind::Trivial;
}

impl StringFragment {
    /// A fragment that refers to nothing, like `string_fragment()`.
    pub const fn empty() -> Self {
        Self {
            string: std::ptr::null(),
            begin: 0,
            end: 0,
        }
    }

    /// A fragment of a string that lasts as long as the program, so it needs
    /// no arena.
    pub const fn from_static(s: &'static str) -> Self {
        assert!(s.len() <= i32::MAX as usize);
        Self {
            string: s.as_ptr() as *const c_char,
            begin: 0,
            end: s.len() as i32,
        }
    }
}

impl Default for StringFragment {
    fn default() -> Self {
        Self::empty()
    }
}

thread_local! {
    /// Where values are serialized before they're copied into an arena.
    static SCRATCH: RefCell<Vec<u8>> = const { RefCell::new(Vec::new()) };
}

/// Copies strings into an arena that the C++ side passed in.  The fragments it
/// returns are valid until the arena is reset or rolled back.
pub struct ArenaWriter<'a> {
    arena: Pin<&'a mut ffi::char_arena>,
}

impl<'a> ArenaWriter<'a> {
    pub fn new(arena: Pin<&'a mut ffi::char_arena>) -> Self {
        Self { arena }
    }

    /// A NUL-terminated copy of `s` in the arena.
    pub fn copy(&mut self, s: &str) -> StringFragment {
        debug_assert!(s.len() <= i32::MAX as usize);
        ffi::arena_copy(self.arena.as_mut(), s)
    }

    /// `v` as `to_string()` writes it, in the arena.
    pub fn copy_display<T: Display + ?Sized>(&mut self, v: &T) -> StringFragment {
        SCRATCH.with_borrow_mut(|buf| {
            buf.clear();
            write!(buf, "{v}").unwrap();
            // Display writes a str.
            self.copy(unsafe { std::str::from_utf8_unchecked(buf) })
        })
    }

    /// `v` as JSON, in the arena.
    pub fn copy_json<T: Serialize + ?Sized>(&mut self, v: &T) -> StringFragment {
        SCRATCH.with_borrow_mut(|buf| {
            buf.clear();
            serde_json::to_writer(&mut *buf, v).unwrap();
            // serde_json only writes valid UTF-8.
            self.copy(unsafe { std::str::from_utf8_unchecked(buf) })
        })
    }
}
