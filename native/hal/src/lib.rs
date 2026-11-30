//! The game's C rendering interface, implemented directly on wgpu-hal.
//!
//! The public handles retain their existing C ABI. They own HAL resources, not
//! Core IDs: command recording, dependency barriers and submission lifetimes
//! are implemented here and there is no alternate implementation to fall back to.
#![allow(non_snake_case, non_upper_case_globals, dead_code)]

pub(crate) use parking_lot::Mutex;
pub(crate) use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc,
};
pub(crate) use wgpu_hal as hal;
pub(crate) use wgpu_types as wgt;

#[allow(
    non_camel_case_types,
    non_upper_case_globals,
    non_snake_case,
    dead_code
)]
pub mod ffi {
    include!(concat!(env!("OUT_DIR"), "/ffi.rs"));
}

mod commands;
mod convert;
mod device;
mod pipeline;
mod resources;
pub(crate) use device::*;
pub(crate) use pipeline::*;
pub(crate) use resources::*;

pub(crate) unsafe fn ref_handle<T, H>(handle: *mut H) -> &'static T {
    &*handle.cast::<T>()
}
pub(crate) unsafe fn clone_handle<T, H>(handle: *mut H) -> Arc<T> {
    let ptr = handle.cast::<T>();
    Arc::increment_strong_count(ptr);
    Arc::from_raw(ptr)
}
pub(crate) fn arc_handle<T, H>(value: Arc<T>) -> *mut H {
    Arc::into_raw(value).cast_mut().cast()
}
pub(crate) unsafe fn add_ref<T, H>(handle: *mut H) {
    if !handle.is_null() {
        Arc::increment_strong_count(handle.cast::<T>());
    }
}
pub(crate) unsafe fn release<T, H>(handle: *mut H) {
    if !handle.is_null() {
        drop(Arc::from_raw(handle.cast::<T>()));
    }
}
pub(crate) unsafe fn slice<'a, T>(ptr: *const T, len: usize) -> &'a [T] {
    if len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(ptr, len)
    }
}
pub(crate) unsafe fn str_view(value: ffi::WGPUStringView) -> String {
    if value.data.is_null() {
        return String::new();
    }
    if value.length == usize::MAX {
        std::ffi::CStr::from_ptr(value.data)
            .to_string_lossy()
            .into_owned()
    } else {
        String::from_utf8_lossy(slice(value.data.cast::<u8>(), value.length)).into_owned()
    }
}
pub(crate) unsafe fn label_view(value: ffi::WGPUStringView) -> Option<String> {
    (!value.data.is_null()).then(|| str_view(value))
}
pub(crate) fn message_view(value: &str) -> ffi::WGPUStringView {
    ffi::WGPUStringView {
        data: value.as_ptr().cast(),
        length: value.len(),
    }
}

/// Build tools and PLAYER use this symbol to reject an old Core archive.
#[no_mangle]
pub extern "C" fn at1HalAbiVersion() -> u32 {
    1
}

#[no_mangle]
pub extern "C" fn wgpuGetVersion() -> u32 {
    (29 << 24) | (1 << 8) | 1
}
