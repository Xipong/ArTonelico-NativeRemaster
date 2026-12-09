//! Ar tonelico's Vulkan 1.3+ renderer boundary. Commands lower directly to Vulkan.
#![allow(non_snake_case, non_upper_case_globals)]

pub(crate) use ash::vk;
pub(crate) use parking_lot::Mutex;
pub(crate) use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc,
};

#[allow(
    non_camel_case_types,
    non_upper_case_globals,
    non_snake_case,
    dead_code
)]
pub mod ffi {
    include!(concat!(env!("OUT_DIR"), "/ffi.rs"));
}

macro_rules! reference_api {
    ($ty:ident, $release:ident, $handle:ty $(,$add:ident)?) => {
        #[no_mangle]
        pub unsafe extern "C" fn $release(handle: $handle) { release::<$ty,_>(handle); }
        $(#[no_mangle]
        pub unsafe extern "C" fn $add(handle: $handle) { add_ref::<$ty,_>(handle); })?
    };
}
mod commands;
mod convert;
mod device;
mod pipeline;
mod pipeline_cache;
mod pass_timing;
mod queue_timing;
mod resources;
mod wsi;
pub(crate) use device::*;
pub(crate) use pipeline::*;
pub(crate) use resources::*;

pub(crate) unsafe fn ref_handle<T, H>(handle: *mut H) -> &'static T {
    &*handle.cast::<T>()
}
pub(crate) unsafe fn retain<T>(value: &T) -> Arc<T> {
    let ptr = value as *const T;
    Arc::increment_strong_count(ptr);
    Arc::from_raw(ptr)
}
pub(crate) unsafe fn clone_handle<T, H>(handle: *mut H) -> Arc<T> {
    retain(&*handle.cast::<T>())
}
pub(crate) fn arc_handle<T, H>(value: Arc<T>) -> *mut H {
    Arc::into_raw(value).cast_mut().cast()
}
pub(crate) fn created<T, H>(device: &Device, result: Result<Arc<T>, String>) -> *mut H {
    match result {
        Ok(value) => arc_handle(value),
        Err(error) => {
            device.report_error(ffi::At1VkErrorType_Validation, &error);
            std::ptr::null_mut()
        }
    }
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
pub(crate) unsafe fn str_view(value: ffi::At1VkStringView) -> String {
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
pub(crate) unsafe fn label_view(value: ffi::At1VkStringView) -> Option<String> {
    (!value.data.is_null()).then(|| str_view(value))
}
pub(crate) fn message_view(value: &str) -> ffi::At1VkStringView {
    ffi::At1VkStringView {
        data: value.as_ptr().cast(),
        length: value.len(),
    }
}

// Opt-in synchronous host diagnostics: keep the last entered Vulkan call
// visible even if the ICD raises an access violation and never returns.
pub(crate) fn trace_vulkan_enabled() -> bool {
    static ENABLED: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *ENABLED.get_or_init(|| std::env::var_os("AT1_VK_TRACE").is_some_and(|v| v == "1"))
}

pub(crate) fn trace_vulkan(args: std::fmt::Arguments<'_>) {
    if trace_vulkan_enabled() {
        eprintln!("[at1-vulkan-trace] {args}");
    }
}
