use super::*;

fn bounds(buffer: &Buffer, offset: u64, bytes: u64) -> bool {
    offset
        .checked_add(bytes)
        .is_some_and(|end| end <= buffer.size)
}
fn copy_source() -> BufferState {
    buffer_access(
        vk::PipelineStageFlags2::COPY,
        vk::AccessFlags2::TRANSFER_READ,
    )
}
fn copy_destination() -> BufferState {
    buffer_access(
        vk::PipelineStageFlags2::COPY,
        vk::AccessFlags2::TRANSFER_WRITE,
    )
}
pub(super) fn host_write() -> BufferState {
    buffer_access(vk::PipelineStageFlags2::HOST, vk::AccessFlags2::HOST_WRITE)
}
fn image_source() -> TextureState {
    image_access(
        vk::PipelineStageFlags2::COPY,
        vk::AccessFlags2::TRANSFER_READ,
        vk::ImageLayout::TRANSFER_SRC_OPTIMAL,
    )
}
fn image_destination() -> TextureState {
    image_access(
        vk::PipelineStageFlags2::COPY,
        vk::AccessFlags2::TRANSFER_WRITE,
        vk::ImageLayout::TRANSFER_DST_OPTIMAL,
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderClearBuffer(
    h: At1HalEncoder,
    b: At1HalBuffer,
    offset: u64,
    size: u64,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else {
        return;
    };
    let buffer = clone_handle::<Buffer, _>(b);
    let size = if size == u64::MAX {
        buffer.size.saturating_sub(offset)
    } else {
        size
    };
    if !same_device(&encoder.device, &buffer.device)
        || !bounds(&buffer, offset, size)
        || offset % 4 != 0
        || size % 4 != 0
        || buffer.usage & At1HalBufferUsage_CopyDst == 0
    {
        state.failed = true;
        fail(&encoder.device, "Invalid buffer clear");
        return;
    }
    if size == 0 {
        return;
    }
    state.use_buffer(
        &buffer,
        buffer_access(
            vk::PipelineStageFlags2::CLEAR,
            vk::AccessFlags2::TRANSFER_WRITE,
        ),
        offset == 0 && size == buffer.size,
    );
    state
        .raw
        .cmd_fill_buffer(state.command(), buffer.raw, offset, size, 0);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderCopyBufferToBuffer(
    h: At1HalEncoder,
    src: At1HalBuffer,
    src_offset: u64,
    dst: At1HalBuffer,
    dst_offset: u64,
    bytes: u64,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else {
        return;
    };
    let source = clone_handle::<Buffer, _>(src);
    let destination = clone_handle::<Buffer, _>(dst);
    if !same_device(&encoder.device, &source.device)
        || !same_device(&encoder.device, &destination.device)
        || Arc::ptr_eq(&source, &destination)
        || !bounds(&source, src_offset, bytes)
        || !bounds(&destination, dst_offset, bytes)
        || [src_offset, dst_offset, bytes].iter().any(|v| v % 4 != 0)
        || source.usage & At1HalBufferUsage_CopySrc == 0
        || destination.usage & At1HalBufferUsage_CopyDst == 0
    {
        state.failed = true;
        fail(&encoder.device, "Invalid buffer copy");
        return;
    }
    if bytes == 0 {
        return;
    }
    state.use_buffer(&source, copy_source(), false);
    state.use_buffer(
        &destination,
        copy_destination(),
        dst_offset == 0 && bytes == destination.size,
    );
    state.raw.cmd_copy_buffer(
        state.command(),
        source.raw,
        destination.raw,
        &[vk::BufferCopy {
            src_offset,
            dst_offset,
            size: bytes,
        }],
    );
}
struct ImageRegion {
    texture: Arc<Texture>,
    range: vk::ImageSubresourceRange,
    region: vk::BufferImageCopy,
    full: bool,
}
unsafe fn image_region(
    info: &At1HalTexelCopyTextureInfo,
    extent: &At1HalExtent3D,
) -> Result<ImageRegion, &'static str> {
    if info.texture.is_null() {
        return Err("Missing texture in copy");
    }
    let texture = clone_handle::<Texture, _>(info.texture);
    if info.mipLevel >= texture.mip_count
        || texture.sample_count != 1
        || extent.width == 0
        || extent.height == 0
        || extent.depthOrArrayLayers == 0
    {
        return Err("Invalid image copy mip, samples or extent");
    }
    let width = (texture.size.width >> info.mipLevel).max(1);
    let height = (texture.size.height >> info.mipLevel).max(1);
    if info
        .origin
        .x
        .checked_add(extent.width)
        .is_none_or(|v| v > width)
        || info
            .origin
            .y
            .checked_add(extent.height)
            .is_none_or(|v| v > height)
        || info
            .origin
            .z
            .checked_add(extent.depthOrArrayLayers)
            .is_none_or(|v| v > texture.layers())
    {
        return Err("Image copy out of bounds");
    }
    let all = convert::aspects(texture.format);
    let aspect = match info.aspect {
        At1HalTextureAspect_DepthOnly => vk::ImageAspectFlags::DEPTH,
        At1HalTextureAspect_StencilOnly => vk::ImageAspectFlags::STENCIL,
        _ => all,
    };
    if !all.contains(aspect) || aspect.as_raw().count_ones() != 1 {
        return Err("Image copy must select a supported single aspect");
    }
    let (bw, bh, _) = convert::block_info(texture.format);
    if info.origin.x % bw != 0
        || info.origin.y % bh != 0
        || (extent.width % bw != 0 && info.origin.x + extent.width != width)
        || (extent.height % bh != 0 && info.origin.y + extent.height != height)
    {
        return Err("Compressed image copy has unaligned block bounds");
    }
    let range = vk::ImageSubresourceRange::default()
        .aspect_mask(aspect)
        .base_mip_level(info.mipLevel)
        .level_count(1)
        .base_array_layer(info.origin.z)
        .layer_count(extent.depthOrArrayLayers);
    let region = vk::BufferImageCopy::default()
        .image_subresource(
            vk::ImageSubresourceLayers::default()
                .aspect_mask(aspect)
                .mip_level(info.mipLevel)
                .base_array_layer(info.origin.z)
                .layer_count(extent.depthOrArrayLayers),
        )
        .image_offset(vk::Offset3D {
            x: info.origin.x as i32,
            y: info.origin.y as i32,
            z: 0,
        })
        .image_extent(vk::Extent3D {
            width: extent.width,
            height: extent.height,
            depth: 1,
        });
    Ok(ImageRegion {
        texture,
        range,
        region,
        full: info.origin.x == 0
            && info.origin.y == 0
            && extent.width == width
            && extent.height == height,
    })
}
fn copy_layout(
    region: &mut ImageRegion,
    layout: &At1HalTexelCopyBufferLayout,
    available: u64,
) -> Result<u64, &'static str> {
    let (bw, bh, mut block) = convert::block_info(region.texture.format);
    if region.range.aspect_mask == vk::ImageAspectFlags::STENCIL {
        block = 1;
    }
    let width = region.region.image_extent.width;
    let height = region.region.image_extent.height;
    let row = u64::from(width.div_ceil(bw)) * u64::from(block);
    let rows = u64::from(height.div_ceil(bh));
    let stride = if layout.bytesPerRow == u32::MAX || layout.bytesPerRow == 0 {
        row
    } else {
        u64::from(layout.bytesPerRow)
    };
    let image_rows = if layout.rowsPerImage == u32::MAX || layout.rowsPerImage == 0 {
        rows
    } else {
        u64::from(layout.rowsPerImage)
    };
    if stride < row
        || stride % u64::from(block) != 0
        || image_rows < rows
        || layout.offset % u64::from(block.max(4)) != 0
    {
        return Err("Invalid image copy row layout");
    }
    let layers = u64::from(region.range.layer_count);
    let bytes = stride
        .checked_mul(image_rows)
        .and_then(|v| v.checked_mul(layers - 1))
        .and_then(|v| v.checked_add(stride.checked_mul(rows - 1)?))
        .and_then(|v| v.checked_add(row))
        .ok_or("Image copy size overflow")?;
    if layout
        .offset
        .checked_add(bytes)
        .is_none_or(|v| v > available)
    {
        return Err("Image copy exceeds buffer range");
    }
    let row_texels = (stride / u64::from(block))
        .checked_mul(u64::from(bw))
        .and_then(|v| u32::try_from(v).ok())
        .ok_or("Image copy row overflow")?;
    let image_texels = image_rows
        .checked_mul(u64::from(bh))
        .and_then(|v| u32::try_from(v).ok())
        .ok_or("Image copy height overflow")?;
    region.region.buffer_offset = layout.offset;
    region.region.buffer_row_length = row_texels;
    region.region.buffer_image_height = image_texels;
    Ok(bytes)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderCopyBufferToTexture(
    h: At1HalEncoder,
    src: *const At1HalTexelCopyBufferInfo,
    dst: *const At1HalTexelCopyTextureInfo,
    size: *const At1HalExtent3D,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else {
        return;
    };
    let (Some(src), Some(dst), Some(size)) = (src.as_ref(), dst.as_ref(), size.as_ref()) else {
        state.failed = true;
        return;
    };
    let buffer = clone_handle::<Buffer, _>(src.buffer);
    let result = (|| {
        let mut region = image_region(dst, size)?;
        copy_layout(&mut region, &src.layout, buffer.size)?;
        if !same_device(&encoder.device, &buffer.device)
            || !same_device(&encoder.device, &region.texture.device)
            || buffer.usage & At1HalBufferUsage_CopySrc == 0
            || region.texture.usage & At1HalTextureUsage_CopyDst == 0
        {
            return Err("Invalid buffer-to-image copy resources");
        }
        state.use_buffer(&buffer, copy_source(), false);
        state.use_texture(
            &region.texture,
            region.range,
            image_destination(),
            if region.full {
                region.range.aspect_mask
            } else {
                vk::ImageAspectFlags::empty()
            },
        );
        state.raw.cmd_copy_buffer_to_image(
            state.command(),
            buffer.raw,
            region.texture.raw,
            vk::ImageLayout::TRANSFER_DST_OPTIMAL,
            &[region.region],
        );
        Ok(())
    })();
    if let Err(message) = result {
        state.failed = true;
        fail(&encoder.device, message);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderCopyTextureToBuffer(
    h: At1HalEncoder,
    src: *const At1HalTexelCopyTextureInfo,
    dst: *const At1HalTexelCopyBufferInfo,
    size: *const At1HalExtent3D,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else {
        return;
    };
    let (Some(src), Some(dst), Some(size)) = (src.as_ref(), dst.as_ref(), size.as_ref()) else {
        state.failed = true;
        return;
    };
    let buffer = clone_handle::<Buffer, _>(dst.buffer);
    let result = (|| {
        let mut region = image_region(src, size)?;
        let bytes = copy_layout(&mut region, &dst.layout, buffer.size)?;
        if !same_device(&encoder.device, &buffer.device)
            || !same_device(&encoder.device, &region.texture.device)
            || buffer.usage & At1HalBufferUsage_CopyDst == 0
            || region.texture.usage & At1HalTextureUsage_CopySrc == 0
        {
            return Err("Invalid image-to-buffer copy resources");
        }
        state.use_texture(
            &region.texture,
            region.range,
            image_source(),
            vk::ImageAspectFlags::empty(),
        );
        // Pitched copies leave padding untouched; initialize it only on first use.
        let (bw, bh, block) = convert::block_info(region.texture.format);
        let packed = u64::from(size.width.div_ceil(bw))
            * u64::from(size.height.div_ceil(bh))
            * u64::from(size.depthOrArrayLayers)
            * u64::from(block);
        state.use_buffer(
            &buffer,
            copy_destination(),
            dst.layout.offset == 0 && bytes == buffer.size && packed == bytes,
        );
        state.raw.cmd_copy_image_to_buffer(
            state.command(),
            region.texture.raw,
            vk::ImageLayout::TRANSFER_SRC_OPTIMAL,
            buffer.raw,
            &[region.region],
        );
        Ok(())
    })();
    if let Err(message) = result {
        state.failed = true;
        fail(&encoder.device, message);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderCopyTextureToTexture(
    h: At1HalEncoder,
    src: *const At1HalTexelCopyTextureInfo,
    dst: *const At1HalTexelCopyTextureInfo,
    size: *const At1HalExtent3D,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else {
        return;
    };
    let (Some(src), Some(dst), Some(size)) = (src.as_ref(), dst.as_ref(), size.as_ref()) else {
        state.failed = true;
        return;
    };
    let result = (|| {
        let source = image_region(src, size)?;
        let dest = image_region(dst, size)?;
        // Different mip levels or array layers of one image have independent
        // tracked layouts. Copies within one subresource would instead need
        // GENERAL for both sides and explicit rectangle-overlap validation.
        let same_subresource = Arc::ptr_eq(&source.texture, &dest.texture)
            && source.range.base_mip_level == dest.range.base_mip_level
            && source.range.base_array_layer < dest.range.base_array_layer + dest.range.layer_count
            && dest.range.base_array_layer
                < source.range.base_array_layer + source.range.layer_count;
        if same_subresource {
            return Err("Image copy source and destination subresources overlap");
        }
        if !same_device(&encoder.device, &source.texture.device)
            || !same_device(&encoder.device, &dest.texture.device)
            || source.texture.format != dest.texture.format
            || source.range.aspect_mask != dest.range.aspect_mask
            || source.texture.usage & At1HalTextureUsage_CopySrc == 0
            || dest.texture.usage & At1HalTextureUsage_CopyDst == 0
        {
            return Err("Invalid image copy resources");
        }
        state.use_texture(
            &source.texture,
            source.range,
            image_source(),
            vk::ImageAspectFlags::empty(),
        );
        state.use_texture(
            &dest.texture,
            dest.range,
            image_destination(),
            if dest.full {
                dest.range.aspect_mask
            } else {
                vk::ImageAspectFlags::empty()
            },
        );
        let copy = vk::ImageCopy::default()
            .src_subresource(source.region.image_subresource)
            .src_offset(source.region.image_offset)
            .dst_subresource(dest.region.image_subresource)
            .dst_offset(dest.region.image_offset)
            .extent(source.region.image_extent);
        state.raw.cmd_copy_image(
            state.command(),
            source.texture.raw,
            vk::ImageLayout::TRANSFER_SRC_OPTIMAL,
            dest.texture.raw,
            vk::ImageLayout::TRANSFER_DST_OPTIMAL,
            &[copy],
        );
        Ok(())
    })();
    if let Err(message) = result {
        state.failed = true;
        fail(&encoder.device, message);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderPrepareSampledView(h: At1HalEncoder, v: At1HalTextureView) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else {
        return;
    };
    let view = clone_handle::<TextureView, _>(v);
    if !same_device(&encoder.device, &view.texture.device) {
        state.failed = true;
        return;
    }
    let layout = if view
        .range
        .aspect_mask
        .intersects(vk::ImageAspectFlags::DEPTH | vk::ImageAspectFlags::STENCIL)
    {
        vk::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL
    } else {
        vk::ImageLayout::SHADER_READ_ONLY_OPTIMAL
    };
    state.use_texture(
        &view.texture,
        view.range,
        image_access(
            vk::PipelineStageFlags2::ALL_GRAPHICS | vk::PipelineStageFlags2::COMPUTE_SHADER,
            vk::AccessFlags2::SHADER_SAMPLED_READ,
            layout,
        ),
        vk::ImageAspectFlags::empty(),
    );
    state.keep(Keep::View(view));
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderWriteTimestamp(
    h: At1HalEncoder,
    q: At1HalQuerySet,
    index: u32,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else {
        return;
    };
    let set = clone_handle::<QuerySet, _>(q);
    if !same_device(&encoder.device, &set.device)
        || index >= set.count
        || set.ty != At1HalQueryType_Timestamp
    {
        state.failed = true;
        fail(&encoder.device, "Invalid timestamp query");
        return;
    }
    state
        .raw
        .cmd_reset_query_pool(state.command(), set.raw, index, 1);
    state.raw.cmd_write_timestamp2(
        state.command(),
        vk::PipelineStageFlags2::BOTTOM_OF_PIPE,
        set.raw,
        index,
    );
    state.keep(Keep::Query(set));
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderResolveQuerySet(
    h: At1HalEncoder,
    q: At1HalQuerySet,
    first: u32,
    count: u32,
    b: At1HalBuffer,
    offset: u64,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else {
        return;
    };
    let set = clone_handle::<QuerySet, _>(q);
    let buffer = clone_handle::<Buffer, _>(b);
    let bytes = u64::from(count) * 8;
    if !same_device(&encoder.device, &set.device)
        || !same_device(&encoder.device, &buffer.device)
        || first.checked_add(count).is_none_or(|v| v > set.count)
        || offset % 8 != 0
        || !bounds(&buffer, offset, bytes)
        || buffer.usage & At1HalBufferUsage_CopyDst == 0
    {
        state.failed = true;
        fail(&encoder.device, "Invalid query resolve");
        return;
    }
    if count == 0 {
        return;
    }
    state.use_buffer(
        &buffer,
        buffer_access(
            vk::PipelineStageFlags2::COPY,
            vk::AccessFlags2::TRANSFER_WRITE,
        ),
        offset == 0 && bytes == buffer.size,
    );
    state.raw.cmd_copy_query_pool_results(
        state.command(),
        set.raw,
        first,
        count,
        buffer.raw,
        offset,
        8,
        vk::QueryResultFlags::TYPE_64 | vk::QueryResultFlags::WAIT,
    );
    state.keep(Keep::Query(set));
}

#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderReserveUpload(
    h: At1HalEncoder,
    b: At1HalBuffer,
    capacity: u64,
) -> *mut c_void {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else { return ptr::null_mut(); };
    let buffer = clone_handle::<Buffer, _>(b);
    if !same_device(&encoder.device, &buffer.device)
        || buffer.memory != At1HalMemory_Upload || capacity == 0 || capacity > buffer.size
    {
        state.failed = true;
        fail(&encoder.device, "Upload reservation requires a native host-upload buffer");
        return ptr::null_mut();
    }
    if buffer.upload_reserved.swap(true, Ordering::AcqRel) { return ptr::null_mut(); }
    let pointer = buffer.mapped_ptr().unwrap().as_ptr();
    state.native.as_mut().unwrap().uploads.push(UploadLease { buffer, capacity, bytes: None });
    pointer.cast()
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderSealUpload(
    h: At1HalEncoder,
    b: At1HalBuffer,
    bytes: u64,
) -> At1HalBool {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else { return 0; };
    let Some(upload) = state.native.as_mut().unwrap().uploads.iter_mut()
        .find(|p| Arc::as_ptr(&p.buffer) == b.cast()) else {
        fail(&encoder.device, "Upload page has no recording owner"); return 0;
    };
    if upload.bytes.is_some() || bytes > upload.capacity {
        state.failed = true;
        fail(&encoder.device, "Invalid upload publication"); return 0;
    }
    if let Err(error) = upload.buffer.flush(0, bytes) {
        driver_error(&encoder.device, error); state.failed = true; return 0;
    }
    upload.bytes = Some(bytes);
    1
}

/// The allocation owner establishes its native image layout once. Contents are
/// undefined until the engine explicitly uploads, clears or writes them.
pub(crate) unsafe fn initialize_texture(device: &Arc<Device>, texture: &Arc<Texture>) -> Result<(), String> {
    let mut queue = device.state.lock();
    if queue.pending.is_none() {
        queue.pending = Some(new_state(device).map_err(|e| format!("Image initialization commands: {e}"))?);
    }
    let state = queue.pending.as_mut().unwrap();
    let native = state.native.as_mut().unwrap();
    let boundary = texture.boundary();
    let range = vk::ImageSubresourceRange::default()
        .aspect_mask(convert::aspects(texture.format)).base_mip_level(0)
        .level_count(texture.mip_count).base_array_layer(0).layer_count(texture.layers());
    texture_barrier(&device.raw, native.command, texture, range, TextureState::NEW, boundary);
    for mip in 0..texture.mip_count {
        for layer in 0..texture.layers() {
            native.textures.insert((Arc::as_ptr(texture) as usize, mip, layer), TextureUse {
                texture: texture.clone(), mip, layer, first_stage: boundary.stage, last: boundary,
            });
        }
    }
    Ok(())
}

impl QueueState {
    pub(super) unsafe fn stage(
        &mut self,
        device: &Arc<Device>,
        bytes: u64,
        alignment: u64,
    ) -> Result<(Arc<Buffer>, u64), String> {
        let alignment = alignment.max(4);
        let mut found = None;
        for (index, page) in self.uploads.iter_mut().enumerate() {
            if page.retire != 0 && page.retire <= self.completed {
                page.cursor = 0;
                page.retire = 0;
            }
            if page.retire == 0 {
                let offset = page.cursor.div_ceil(alignment) * alignment;
                if offset
                    .checked_add(bytes)
                    .is_some_and(|end| end <= page.buffer.size)
                {
                    found = Some((index, offset));
                    break;
                }
            }
        }
        let (index, offset) = match found {
            Some(value) => value,
            None => {
                let capacity = bytes
                    .max(1024 * 1024)
                    .checked_next_power_of_two()
                    .ok_or("Upload page size overflow")?;
                let buffer = resources::create_buffer(
                    device.clone(),
                    capacity,
                    At1HalBufferUsage_MapWrite | At1HalBufferUsage_CopySrc,
                    false,
                )?;
                self.uploads.push(UploadPage {
                    buffer,
                    cursor: 0,
                    retire: 0,
                });
                (self.uploads.len() - 1, 0)
            }
        };
        self.uploads[index].cursor = offset + bytes;
        if self.pending.is_none() {
            self.pending =
                Some(new_state(device).map_err(|e| format!("Create upload commands: {e}"))?);
        }
        Ok((self.uploads[index].buffer.clone(), offset))
    }
}
pub(super) unsafe fn record_buffer_upload(
    queue: &mut QueueState,
    device: &Arc<Device>,
    buffer: &Arc<Buffer>,
    offset: u64,
    data: &[u8],
) -> Result<(), String> {
    if data.is_empty() {
        return Ok(());
    }
    let (staging, source) = queue.stage(device, data.len() as u64, 4)?;
    ptr::copy_nonoverlapping(
        data.as_ptr(),
        staging.mapped_ptr().unwrap().as_ptr().add(source as usize),
        data.len(),
    );
    staging
        .flush(source, data.len() as u64)
        .map_err(|e| format!("Flush upload: {e}"))?;
    // Host writes/flush finish before vkQueueSubmit2, which makes them available
    // to the copy. Upload pages retire before reuse; no HOST->COPY barrier is
    // needed for each write. Destination GPU hazards remain explicitly tracked.
    let state = queue.pending.as_mut().unwrap();
    state.keep(Keep::Upload(staging.clone()));
    state.use_buffer(
        buffer,
        copy_destination(),
        offset == 0 && data.len() as u64 == buffer.size,
    );
    device.raw.cmd_copy_buffer(
        state.command(),
        staging.raw,
        buffer.raw,
        &[vk::BufferCopy {
            src_offset: source,
            dst_offset: offset,
            size: data.len() as u64,
        }],
    );
    Ok(())
}
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueWriteBuffer(
    q: At1HalDevice,
    b: At1HalBuffer,
    offset: u64,
    data: *const c_void,
    size: usize,
) {
    let device = clone_handle::<Device, _>(q);
    let buffer = clone_handle::<Buffer, _>(b);
    if !same_device(&device, &buffer.device)
        || !bounds(&buffer, offset, size as u64)
        || offset % 4 != 0
        || size % 4 != 0
        || (size != 0 && data.is_null())
        || buffer.usage & At1HalBufferUsage_CopyDst == 0
        || buffer.is_cpu_owned()
    {
        fail(&device, "Invalid queued buffer write");
        return;
    }
    let result = record_buffer_upload(
        &mut device.state.lock(),
        &device,
        &buffer,
        offset,
        slice(data.cast(), size),
    );
    if let Err(message) = result {
        fail(&device, message);
    }
}
unsafe fn record_image_upload(
    queue: &mut QueueState,
    device: &Arc<Device>,
    mut region: ImageRegion,
    data: &[u8],
    layout: &At1HalTexelCopyBufferLayout,
) -> Result<(), String> {
    let bytes = copy_layout(&mut region, layout, data.len() as u64).map_err(str::to_string)?;
    let (staging, offset) = queue.stage(device, bytes, 16)?;
    ptr::copy_nonoverlapping(
        data.as_ptr().add(layout.offset as usize),
        staging.mapped_ptr().unwrap().as_ptr().add(offset as usize),
        bytes as usize,
    );
    staging
        .flush(offset, bytes)
        .map_err(|e| format!("Flush texture upload: {e}"))?;
    region.region.buffer_offset = offset;
    let state = queue.pending.as_mut().unwrap();
    // The queued upload's flushed host writes precede submission. Only the
    // destination image's layout and GPU dependencies need explicit barriers.
    state.keep(Keep::Upload(staging.clone()));
    state.use_texture(
        &region.texture,
        region.range,
        image_destination(),
        if region.full {
            region.range.aspect_mask
        } else {
            vk::ImageAspectFlags::empty()
        },
    );
    device.raw.cmd_copy_buffer_to_image(
        state.command(),
        staging.raw,
        region.texture.raw,
        vk::ImageLayout::TRANSFER_DST_OPTIMAL,
        &[region.region],
    );
    Ok(())
}
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueWriteTexture(
    q: At1HalDevice,
    dst: *const At1HalTexelCopyTextureInfo,
    data: *const c_void,
    data_size: usize,
    layout: *const At1HalTexelCopyBufferLayout,
    size: *const At1HalExtent3D,
) {
    let device = clone_handle::<Device, _>(q);
    let (Some(dst), Some(layout), Some(size)) = (dst.as_ref(), layout.as_ref(), size.as_ref())
    else {
        fail(&device, "Missing queued texture descriptor");
        return;
    };
    let result = (|| {
        let region = image_region(dst, size).map_err(str::to_string)?;
        if !same_device(&device, &region.texture.device)
            || region.texture.usage & At1HalTextureUsage_CopyDst == 0
            || data.is_null()
        {
            return Err("Invalid queued image write".into());
        }
        record_image_upload(
            &mut device.state.lock(),
            &device,
            region,
            slice(data.cast(), data_size),
            layout,
        )
    })();
    if let Err(message) = result {
        fail(&device, message);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueWriteRgba8MipChain(
    q: At1HalDevice,
    t: At1HalTexture,
    count: u32,
    mips: *const At1HalRgba8MipData,
) -> At1HalBool {
    let device = clone_handle::<Device, _>(q);
    let texture = clone_handle::<Texture, _>(t);
    if !same_device(&device, &texture.device)
        || texture.layers() != 1
        || texture.sample_count != 1
        || texture.format != vk::Format::R8G8B8A8_UNORM
        || texture.usage & At1HalTextureUsage_CopyDst == 0
        || count != texture.mip_count
        || mips.is_null()
    {
        fail(&device, "Invalid RGBA8 mip chain");
        return 0;
    }
    let mips = slice(mips, count as usize);
    // Validate every level before recording any write.
    for (level, mip) in mips.iter().enumerate() {
        let words = u64::from((texture.size.width >> level).max(1))
            * u64::from((texture.size.height >> level).max(1));
        if mip.pixels.is_null() || mip.wordCount as u64 != words {
            fail(&device, "Invalid RGBA8 mip extent");
            return 0;
        }
    }
    let mut queue = device.state.lock();
    for (level, mip) in mips.iter().enumerate() {
        let size = At1HalExtent3D {
            width: (texture.size.width >> level).max(1),
            height: (texture.size.height >> level).max(1),
            depthOrArrayLayers: 1,
        };
        let info = At1HalTexelCopyTextureInfo {
            texture: t,
            mipLevel: level as u32,
            origin: At1HalOrigin3D::default(),
            aspect: At1HalTextureAspect_All,
        };
        let layout = At1HalTexelCopyBufferLayout {
            offset: 0,
            bytesPerRow: size.width * 4,
            rowsPerImage: size.height,
        };
        let region = image_region(&info, &size).unwrap();
        if let Err(message) = record_image_upload(
            &mut queue,
            &device,
            region,
            slice(mip.pixels.cast(), mip.wordCount * 4),
            &layout,
        ) {
            // Error handlers may inspect submission completion on this
            // device; never invoke caller code while holding its queue lock.
            drop(queue);
            fail(&device, message);
            return 0;
        }
    }
    1
}
