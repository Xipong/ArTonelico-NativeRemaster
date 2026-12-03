//! Opt-in GPU timestamp intervals for complete queue submissions. Never blocks
//! the normal frame loop; explicit reporting runs after timeline retirement.
use crate::{vk, Device};
const QUERIES_PER_PAGE: u32 = 4096;
struct Page {
    pool: vk::QueryPool,
    submissions: Vec<u64>,
}
#[derive(Default)]
pub(crate) struct QueueTiming {
    pages: Vec<Page>,
    failed: bool,
    reported: usize,
}
pub(crate) fn requested() -> bool {
    std::env::var_os("AT1_HAL_QUEUE_TIMING").is_some_and(|v| v == "1")
}
impl QueueTiming {
    pub(crate) unsafe fn next(
        &mut self,
        device: &ash::Device,
    ) -> Result<(vk::QueryPool, u32), vk::Result> {
        if self.failed {
            return Err(vk::Result::ERROR_UNKNOWN);
        }
        if self
            .pages
            .last()
            .is_none_or(|p| p.submissions.len() == (QUERIES_PER_PAGE / 2) as usize)
        {
            let pool = device.create_query_pool(
                &vk::QueryPoolCreateInfo::default()
                    .query_type(vk::QueryType::TIMESTAMP)
                    .query_count(QUERIES_PER_PAGE),
                None,
            )?;
            self.pages.push(Page {
                pool,
                submissions: Vec::with_capacity((QUERIES_PER_PAGE / 2) as usize),
            });
        }
        let page = self.pages.last().unwrap();
        Ok((page.pool, page.submissions.len() as u32 * 2))
    }
    pub(crate) fn record(&mut self, index: u64) {
        self.pages.last_mut().unwrap().submissions.push(index);
    }
    pub(crate) fn fail(&mut self, error: vk::Result) {
        self.failed = true;
        eprintln!("[at1-gpu-queue] capture failed: {error}");
    }
    pub(crate) unsafe fn report(&mut self, device: &Device) {
        if self.failed {
            return;
        }
        let count: usize = self.pages.iter().map(|p| p.submissions.len()).sum();
        if count == self.reported {
            return;
        }
        let period = f64::from(device.adapter.properties.limits.timestamp_period);
        let bits = device.adapter.timestamp_valid_bits;
        let mask = if bits >= 64 {
            u64::MAX
        } else {
            (1u64 << bits) - 1
        };
        eprintln!("[at1-gpu-queue] begin samples={count} period_ns={period}");
        for page in &self.pages {
            if page.submissions.is_empty() {
                continue;
            }
            let mut values = vec![0u64; page.submissions.len() * 2];
            if let Err(error) = device.raw.get_query_pool_results(
                page.pool,
                0,
                &mut values,
                vk::QueryResultFlags::TYPE_64,
            ) {
                eprintln!("[at1-gpu-queue] readback failed: {error}");
                return;
            }
            for (index, pair) in page.submissions.iter().zip(values.chunks_exact(2)) {
                let duration = (pair[1].wrapping_sub(pair[0]) & mask) as f64 * period;
                eprintln!("[at1-gpu-queue] submit={index} elapsed_ns={duration:.0}");
            }
        }
        eprintln!("[at1-gpu-queue] end samples={count}");
        self.reported = count;
    }
    pub(crate) unsafe fn destroy(&mut self, device: &ash::Device) {
        for page in self.pages.drain(..) {
            device.destroy_query_pool(page.pool, None);
        }
    }
}
