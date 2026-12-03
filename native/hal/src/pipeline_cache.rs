use crate::{ffi::*, hal, ref_handle, slice, wgt, Device, Ordering};
use std::{ffi::c_void, time::Instant};

const KEY_BYTES: usize = 16;
const MAX_BYTES: usize = AT1_HAL_PIPELINE_CACHE_MAX_BYTES as usize;

struct Identity {
    driver_key: [u8; KEY_BYTES],
    vulkan_header: [u8; 32],
}

impl Identity {
    fn for_device(raw: &dyn hal::DynDevice) -> Option<Self> {
        let vulkan = raw.as_any().downcast_ref::<hal::vulkan::Device>()?;
        let driver_key = raw.pipeline_cache_validation_key()?;
        let info = unsafe {
            vulkan
                .shared_instance()
                .raw_instance()
                .get_physical_device_properties(vulkan.raw_physical_device())
        };
        // VkPipelineCacheHeaderVersionOne is serialized little-endian.
        let mut vulkan_header = [0; 32];
        vulkan_header[..4].copy_from_slice(&32u32.to_le_bytes());
        vulkan_header[4..8].copy_from_slice(&1u32.to_le_bytes());
        vulkan_header[8..12].copy_from_slice(&info.vendor_id.to_le_bytes());
        vulkan_header[12..16].copy_from_slice(&info.device_id.to_le_bytes());
        vulkan_header[16..].copy_from_slice(&info.pipeline_cache_uuid);
        Some(Self { driver_key, vulkan_header })
    }

    fn initial_data<'a>(&self, seed: &'a [u8]) -> Option<&'a [u8]> {
        let payload = seed.strip_prefix(self.driver_key.as_slice())?;
        payload.starts_with(&self.vulkan_header).then_some(payload)
    }
}

pub(crate) struct PipelineCache {
    pub(crate) raw: Box<dyn hal::DynPipelineCache>,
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
    if device.adapter.info.backend != wgt::Backend::Vulkan || device.lost.load(Ordering::Acquire) {
        return 0;
    }
    device.pipeline_cache.get_or_init(|| {
        let identity = Identity::for_device(device.raw())?;
        let input = identity.initial_data(slice(seed, size));
        if size != 0 && input.is_none() {
            eprintln!("[at1-vulkan-cache] seed rejected: device or driver identity");
        }
        let start = Instant::now();
        let result = device.raw().create_pipeline_cache(&hal::PipelineCacheDescriptor {
            label: Some("Ar tonelico native pipeline cache"),
            data: input,
        });
        match result {
            Ok(raw) => {
                let blob_bytes = input.map_or(0, <[u8]>::len);
                let payload_bytes = blob_bytes.saturating_sub(identity.vulkan_header.len());
                eprintln!("[at1-vulkan-cache] initial_blob_bytes={blob_bytes} initial_payload_bytes={payload_bytes} create_ms={:.3}",
                    start.elapsed().as_secs_f64() * 1000.0);
                Some(PipelineCache { raw, identity })
            }
            Err(error) => {
                eprintln!("[at1-vulkan-cache] unavailable: {error}");
                None
            }
        }
    }).is_some() as At1HalBool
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
    let Some(cache) = device.pipeline_cache.get().and_then(Option::as_ref) else {
        return 0;
    };
    if device.lost.load(Ordering::Acquire) {
        return 0;
    }
    let Some(data) = device.raw().pipeline_cache_get_data(cache.raw.as_ref()) else {
        return 0;
    };
    if data.len() > MAX_BYTES - KEY_BYTES || !data.starts_with(&cache.identity.vulkan_header) {
        return 0;
    }
    let mut seed = Vec::with_capacity(KEY_BYTES + data.len());
    seed.extend_from_slice(&cache.identity.driver_key);
    seed.extend_from_slice(&data);
    sink(seed.as_ptr(), seed.len(), userdata);
    1
}
