//! Driver-bound Vulkan pipeline cache, fixed for the device lifetime.
//! Vulkan synchronizes concurrent pipeline creation internally. The setup lock
//! only publishes the handle; export is called after compilation workers stop.
use crate::{ffi::*, ref_handle, slice, trace_vulkan, Device, Ordering};
use ash::vk;
use std::{ffi::c_void, time::Instant};

const MAGIC: &[u8; 8] = b"AT1VK13\0";
const KEY_BYTES: usize = 40;
const MAX_BYTES: usize = AT1_HAL_PIPELINE_CACHE_MAX_BYTES as usize;

struct Identity {
    key: [u8; KEY_BYTES],
    header: [u8; 32],
}
impl Identity {
    fn for_device(device: &Device) -> Self {
        let properties = &device.adapter.properties;
        let mut key = [0; KEY_BYTES];
        key[..8].copy_from_slice(MAGIC);
        key[8..12].copy_from_slice(&properties.vendor_id.to_le_bytes());
        key[12..16].copy_from_slice(&properties.device_id.to_le_bytes());
        key[16..20].copy_from_slice(&properties.driver_version.to_le_bytes());
        key[20..24].copy_from_slice(&properties.api_version.to_le_bytes());
        key[24..].copy_from_slice(&properties.pipeline_cache_uuid);
        let mut header = [0; 32];
        header[..4].copy_from_slice(&32u32.to_le_bytes());
        header[4..8].copy_from_slice(&1u32.to_le_bytes());
        header[8..12].copy_from_slice(&properties.vendor_id.to_le_bytes());
        header[12..16].copy_from_slice(&properties.device_id.to_le_bytes());
        header[16..].copy_from_slice(&properties.pipeline_cache_uuid);
        Self { key, header }
    }
    fn initial_data<'a>(&self, seed: &'a [u8]) -> Option<&'a [u8]> {
        let payload = seed.strip_prefix(self.key.as_slice())?;
        payload.starts_with(&self.header).then_some(payload)
    }
}

/// Destroyed by Device after all pipeline operations have ended.
pub(crate) struct PipelineCache {
    pub(crate) raw: vk::PipelineCache,
    identity: Identity,
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceEnablePipelineCache(
    handle: At1HalDevice,
    seed: *const u8,
    size: usize,
) -> At1HalBool {
    if handle.is_null() || size > MAX_BYTES || (size != 0 && seed.is_null()) {
        return 0;
    }
    let device = ref_handle::<Device, _>(handle);
    if device.lost.load(Ordering::Acquire) {
        return 0;
    }
    let mut cache = device.pipeline_cache.lock();
    if cache.is_some() {
        return 1;
    }
    let identity = Identity::for_device(device);
    let ignore_seed =
        std::env::var_os("AT1_HAL_IGNORE_PIPELINE_CACHE_SEED").is_some_and(|v| v == "1");
    let input = if ignore_seed {
        eprintln!("[at1-vulkan-cache] ignoring persisted seed for diagnostic run");
        None
    } else {
        identity.initial_data(slice(seed, size))
    };
    if !ignore_seed && size != 0 && input.is_none() {
        eprintln!("[at1-vulkan-cache] seed rejected: native cache/device/driver identity");
    }
    let start = Instant::now();
    let info = vk::PipelineCacheCreateInfo::default().initial_data(input.unwrap_or(&[]));
    trace_vulkan(format_args!(
        "begin vkCreatePipelineCache seed_bytes={}",
        input.map_or(0, <[u8]>::len)
    ));
    let result = device.raw.create_pipeline_cache(&info, None);
    trace_vulkan(format_args!("end vkCreatePipelineCache result={result:?}"));
    match result {
        Ok(raw) => {
            eprintln!(
                "[at1-vulkan-cache] initial_blob_bytes={} create_ms={:.3}",
                input.map_or(0, <[u8]>::len),
                start.elapsed().as_secs_f64() * 1000.0
            );
            *cache = Some(PipelineCache { raw, identity });
            1
        }
        Err(error) => {
            drop(cache);
            eprintln!("[at1-vulkan-cache] creation failed: {error}");
            if error == vk::Result::ERROR_DEVICE_LOST {
                device.device_lost("pipeline cache device lost");
            }
            0
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceExportPipelineCache(
    handle: At1HalDevice,
    sink: At1HalPipelineCacheSink,
    userdata: *mut c_void,
) -> At1HalBool {
    let Some(sink) = sink.filter(|_| !handle.is_null()) else {
        return 0;
    };
    let device = ref_handle::<Device, _>(handle);
    if device.lost.load(Ordering::Acquire) {
        return 0;
    }
    // Release the native-cache lock before calling caller-controlled code.
    let seed = {
        let guard = device.pipeline_cache.lock();
        let Some(cache) = guard.as_ref() else {
            return 0;
        };
        let Ok(data) = device.raw.get_pipeline_cache_data(cache.raw) else {
            return 0;
        };
        if data.len() > MAX_BYTES - KEY_BYTES || !data.starts_with(&cache.identity.header) {
            return 0;
        }
        let mut seed = Vec::with_capacity(KEY_BYTES + data.len());
        seed.extend_from_slice(&cache.identity.key);
        seed.extend_from_slice(&data);
        seed
    };
    sink(seed.as_ptr(), seed.len(), userdata);
    1
}
