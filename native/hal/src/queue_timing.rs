//! Opt-in game GPU timing across the entire submitted queue batch.
use crate::{hal, wgt, Device};
use std::num::NonZeroU64;

const QUERIES_PER_PAGE: u32 = 4096;
const PAIRS_PER_PAGE: usize = (QUERIES_PER_PAGE / 2) as usize;
const MEMORY_FLAGS: hal::MemoryFlags = hal::MemoryFlags::TRANSIENT;
pub(crate) const FEATURES: wgt::Features =
    wgt::Features::TIMESTAMP_QUERY.union(wgt::Features::TIMESTAMP_QUERY_INSIDE_ENCODERS);

pub(crate) fn requested() -> bool {
    std::env::var_os("AT1_HAL_QUEUE_TIMING").is_some_and(|value| value == "1")
}

struct Page {
    set: Box<dyn hal::DynQuerySet>,
    submissions: Vec<u64>,
}

#[derive(Default)]
pub(crate) struct QueueTiming {
    pages: Vec<Page>,
    failed: bool,
}

impl QueueTiming {
    pub(crate) unsafe fn next(
        &mut self,
        device: &dyn hal::DynDevice,
    ) -> Result<(&dyn hal::DynQuerySet, u32), hal::DeviceError> {
        if self.pages.last().is_none_or(|page| page.submissions.len() == PAIRS_PER_PAGE) {
            let set = device.create_query_set(&wgt::QuerySetDescriptor {
                label: Some("AT1 queue timestamps"),
                ty: wgt::QueryType::Timestamp,
                count: QUERIES_PER_PAGE,
            })?;
            self.pages.push(Page {
                set,
                submissions: Vec::with_capacity(PAIRS_PER_PAGE),
            });
        }
        let page = self.pages.last().unwrap();
        Ok((page.set.as_ref(), 2 * page.submissions.len() as u32))
    }

    pub(crate) fn record(&mut self, submission: u64) {
        self.pages.last_mut().unwrap().submissions.push(submission);
    }

    pub(crate) fn fail(&mut self, error: hal::DeviceError) {
        self.failed = true;
        eprintln!("[at1-gpu-queue] capture failed: {error}");
    }

    pub(crate) fn available(&self) -> bool {
        !self.failed
    }

    pub(crate) unsafe fn report(&self, device: &Device) {
        if self.failed {
            return;
        }
        let period = f64::from(device.queue.get_timestamp_period());
        let count: usize = self.pages.iter().map(|page| page.submissions.len()).sum();
        eprintln!("[at1-gpu-queue] begin samples={count} period_ns={period}");
        for page in self.pages.iter().filter(|page| !page.submissions.is_empty()) {
            if let Err(error) = resolve(device, page, period) {
                eprintln!("[at1-gpu-queue] readback failed: {error}");
                return;
            }
        }
        eprintln!("[at1-gpu-queue] end samples={count}");
    }

    pub(crate) unsafe fn destroy(&mut self, device: &dyn hal::DynDevice) {
        for page in self.pages.drain(..) {
            device.destroy_query_set(page.set);
        }
    }
}

unsafe fn resolve(device: &Device, page: &Page, period: f64) -> Result<(), hal::DeviceError> {
    let raw = device.raw();
    let count = (page.submissions.len() * 2) as u32;
    let size = u64::from(count) * hal::QUERY_SIZE;
    let resolved = raw.create_buffer(&hal::BufferDescriptor {
        label: Some("AT1 queue timestamp resolve"),
        size,
        usage: wgt::BufferUses::QUERY_RESOLVE | wgt::BufferUses::COPY_SRC,
        memory_flags: MEMORY_FLAGS,
    })?;
    let result = (|| {
        let readback = raw.create_buffer(&hal::BufferDescriptor {
            label: Some("AT1 queue timestamp readback"),
            size,
            usage: wgt::BufferUses::COPY_DST | wgt::BufferUses::MAP_READ,
            memory_flags: MEMORY_FLAGS,
        })?;
        let result = (|| {
            let mut encoder = raw.create_command_encoder(&hal::CommandEncoderDescriptor {
                label: Some("AT1 GPU timing report"),
                queue: device.queue.as_ref(),
            })?;
            encoder.begin_encoding(None)?;
            encoder.transition_buffers(&[
                barrier(resolved.as_ref(), wgt::BufferUses::empty(), wgt::BufferUses::QUERY_RESOLVE),
                barrier(readback.as_ref(), wgt::BufferUses::empty(), wgt::BufferUses::COPY_DST),
            ]);
            encoder.copy_query_results(
                page.set.as_ref(), 0..count, resolved.as_ref(), 0,
                NonZeroU64::new(hal::QUERY_SIZE).unwrap(),
            );
            encoder.transition_buffers(&[barrier(
                resolved.as_ref(), wgt::BufferUses::QUERY_RESOLVE, wgt::BufferUses::COPY_SRC,
            )]);
            encoder.copy_buffer_to_buffer(
                resolved.as_ref(), readback.as_ref(),
                &[hal::BufferCopy { src_offset: 0, dst_offset: 0, size: NonZeroU64::new(size).unwrap() }],
            );
            encoder.transition_buffers(&[barrier(
                readback.as_ref(), wgt::BufferUses::COPY_DST, wgt::BufferUses::MAP_READ,
            )]);
            let command = encoder.end_encoding()?;
            let mut fence = raw.create_fence()?;
            let result = (|| {
                device.queue.submit(&[command.as_ref()], &[], (fence.as_mut(), 1))?;
                if !raw.wait(fence.as_ref(), 1, None)? {
                    return Err(hal::DeviceError::Unexpected);
                }
                let range = 0..size;
                let mapping = raw.map_buffer(readback.as_ref(), range.clone())?;
                if !mapping.is_coherent {
                    raw.invalidate_mapped_ranges(readback.as_ref(), &[range]);
                }
                let ticks = std::slice::from_raw_parts(mapping.ptr.as_ptr().cast::<u64>(), count as usize);
                for (submission, pair) in page.submissions.iter().zip(ticks.chunks_exact(2)) {
                    let duration = pair[1].wrapping_sub(pair[0]) as f64 * period;
                    eprintln!("[at1-gpu-queue] submit={submission} elapsed_ns={duration:.0}");
                }
                raw.unmap_buffer(readback.as_ref());
                Ok(())
            })();
            encoder.reset_all(vec![command]);
            raw.destroy_fence(fence);
            result
        })();
        raw.destroy_buffer(readback);
        result
    })();
    raw.destroy_buffer(resolved);
    result
}

fn barrier(buffer: &dyn hal::DynBuffer, from: wgt::BufferUses, to: wgt::BufferUses)
    -> hal::BufferBarrier<'_, dyn hal::DynBuffer>
{
    hal::BufferBarrier { buffer, usage: hal::StateTransition { from, to } }
}
