//! Startup-only profiling evidence from the adapter that will run the game.
//! Querying support never enables an alternative rendering implementation.
use crate::Adapter;
#[cfg(any(target_os = "linux", target_os = "windows", target_os = "android"))]
use crate::hal;

pub(crate) unsafe fn report(adapter: &Adapter) {
    eprintln!(
        "[at1-gpu-profile] adapter={:?} vendor={:04x} device={:04x} backend={:?} driver={:?} driver_info={:?} kind={:?}",
        adapter.info.name, adapter.info.vendor, adapter.info.device, adapter.info.backend,
        adapter.info.driver, adapter.info.driver_info, adapter.info.device_type,
    );
    #[cfg(any(target_os = "linux", target_os = "windows", target_os = "android"))]
    if let Some(raw) = adapter.raw.as_any().downcast_ref::<hal::vulkan::Adapter>() {
        report_vulkan(raw);
        return;
    }
    eprintln!("[at1-gpu-profile] vulkan_framebuffer_fetch=not_applicable");
}

#[cfg(any(target_os = "linux", target_os = "windows", target_os = "android"))]
unsafe fn report_vulkan(adapter: &hal::vulkan::Adapter) {
    use ash::{ext, khr, vk};
    let shared = adapter.shared_instance();
    // wgpu-hal also accepts Vulkan 1.0 loaders without properties2 and then
    // queries only core features. Do not call an absent extension entry point
    // while collecting optional profiling evidence.
    if !shared.extensions().contains(&khr::get_physical_device_properties2::NAME) {
        eprintln!("[at1-gpu-profile] vulkan_capabilities=unavailable reason=missing_get_physical_device_properties2");
        return;
    }
    let instance = shared.raw_instance();
    let physical = adapter.raw_physical_device();
    let properties = instance.get_physical_device_properties(physical);
    let extensions = match instance.enumerate_device_extension_properties(physical) {
        Ok(value) => value,
        Err(error) => {
            eprintln!("[at1-gpu-profile] vulkan_capabilities=unavailable error={error:?}");
            return;
        }
    };
    let has = |name| extensions.iter().any(|e| e.extension_name_as_c_str() == Ok(name));
    let dynamic_ext = has(khr::dynamic_rendering::NAME);
    let local_ext = has(khr::dynamic_rendering_local_read::NAME);
    let order_ext = has(ext::rasterization_order_attachment_access::NAME);
    let interlock_ext = has(ext::fragment_shader_interlock::NAME);
    // The feature structs retain their aliases when promoted to core.
    let dynamic_api = dynamic_ext || properties.api_version >= vk::API_VERSION_1_3;
    let local_api = local_ext || properties.api_version >= vk::make_api_version(0, 1, 4, 0);
    let mut dynamic = vk::PhysicalDeviceDynamicRenderingFeatures::default();
    let mut local = vk::PhysicalDeviceDynamicRenderingLocalReadFeaturesKHR::default();
    let mut order = vk::PhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT::default();
    let mut interlock = vk::PhysicalDeviceFragmentShaderInterlockFeaturesEXT::default();
    let mut features = vk::PhysicalDeviceFeatures2::default();
    if dynamic_api { features = features.push_next(&mut dynamic); }
    if local_api { features = features.push_next(&mut local); }
    if order_ext { features = features.push_next(&mut order); }
    if interlock_ext { features = features.push_next(&mut interlock); }
    // Use the same enabled instance extension as wgpu-hal's feature query.
    let query = khr::get_physical_device_properties2::Instance::new(shared.entry(), instance);
    query.get_physical_device_features2(physical, &mut features);
    let color_input = |format| instance.get_physical_device_image_format_properties(
        physical, format, vk::ImageType::TYPE_2D, vk::ImageTiling::OPTIMAL,
        vk::ImageUsageFlags::COLOR_ATTACHMENT | vk::ImageUsageFlags::INPUT_ATTACHMENT,
        vk::ImageCreateFlags::empty(),
    ).is_ok();
    let rgba8 = color_input(vk::Format::R8G8B8A8_UNORM);
    let integer_z = color_input(vk::Format::R32_UINT);
    let dynamic_feature = dynamic.dynamic_rendering != 0;
    let local_feature = local.dynamic_rendering_local_read != 0;
    let ordered_color = order.rasterization_order_color_attachment_access != 0;
    let candidate = dynamic_api && local_api && order_ext && dynamic_feature && local_feature &&
        ordered_color && rgba8 && integer_z;
    eprintln!(
        "[at1-gpu-profile] vulkan_api={}.{}.{} debug_utils={} dynamic_extension={} local_read_extension={} ordered_attachment_extension={} interlock_extension={}",
        vk::api_version_major(properties.api_version), vk::api_version_minor(properties.api_version),
        vk::api_version_patch(properties.api_version), shared.extensions().contains(&ext::debug_utils::NAME),
        dynamic_ext, local_ext, order_ext, interlock_ext,
    );
    eprintln!(
        "[at1-gpu-profile] dynamic_rendering={} dynamic_local_read={} ordered_color={} ordered_depth={} ordered_stencil={} pixel_interlock={} rgba8_color_input={} r32uint_color_input={}",
        dynamic_feature, local_feature, ordered_color,
        order.rasterization_order_depth_attachment_access != 0,
        order.rasterization_order_stencil_attachment_access != 0,
        interlock.fragment_shader_pixel_interlock != 0, rgba8, integer_z,
    );
    eprintln!(
        "[at1-gpu-profile] framebuffer_fetch_device_candidate={candidate} framebuffer_fetch_renderer=false"
    );
}
