//! Opt-in timestamp scopes. Query pools follow one-shot recorders until a
//! successful submit transfers ownership into the journal. Only existing
//! timeline completion proofs permit readback/destruction of submitted pools.
use crate::{vk, Device};
use ash::vk::Handle;
use std::{collections::VecDeque, fmt::Write, sync::Arc};

const DEFAULT_QUERIES: u32 = 8192;
const PENDING_LIMIT: usize = 128;
const DEFAULT_SCOPE_LIMIT: usize = 500_000;

pub(crate) fn requested() -> Option<u32> {
    if !std::env::var_os("AT1_VK_PASS_TIMING").is_some_and(|v| v == "1") {
        return None;
    }
    Some(env_number("AT1_VK_PASS_QUERIES", DEFAULT_QUERIES)
        .clamp(2, 65_536) & !1)
}
fn env_number<T: std::str::FromStr>(name: &str, fallback: T) -> T {
    std::env::var(name).ok().and_then(|v| v.parse().ok()).unwrap_or(fallback)
}
fn text(value: &str) -> Arc<str> { Arc::from(value) }
fn hex(value: &str) -> String {
    if value.is_empty() { return "-".into(); }
    let mut result = String::with_capacity(value.len() * 2);
    for byte in value.bytes() { let _ = write!(result, "{byte:02x}"); }
    result
}
fn tick_mask(bits: u32) -> u64 {
    if bits >= 64 { u64::MAX } else { (1u64 << bits) - 1 }
}
fn elapsed_ticks(begin: u64, end: u64, bits: u32) -> u64 {
    end.wrapping_sub(begin) & tick_mask(bits)
}

#[derive(Clone, Default)]
struct Pipeline {
    id: u64,
    label: Option<Arc<str>>,
}
struct Scope {
    pass: u32,
    kind: &'static str,
    phase: Arc<str>,
    label: Arc<str>,
    pipeline: Pipeline,
    closed: bool,
    statistics: Option<u32>,
}

// Shared by encoders of one device. Submitted pools return only after
// completion and, for journaled lists, readback. Abandoned recorders keep Drop.
type Idle = Arc<parking_lot::Mutex<Vec<QueryPools>>>;
const IDLE_LIMIT: usize = 8;
pub(crate) struct Timing {
    pub capacity: u32,
    idle: Idle,
}
impl Timing {
    pub(crate) fn new(capacity: u32) -> Self {
        Self { capacity, idle: Default::default() }
    }
    #[cfg(test)]
    pub(crate) fn test_idle_count(&self) -> usize { self.idle.lock().len() }
}
struct QueryPools {
    raw: Arc<ash::Device>,
    capacity: u32,
    pool: vk::QueryPool,
    statistics_pool: vk::QueryPool,
}
pub(crate) struct RecorderTiming {
    idle: Idle,
    queries: QueryPools,
    capacity: u32,
    count_stages: bool,
    statistics_count: u32,
    failed: bool,
    dropped: usize,
    scopes: Vec<Scope>,
    phase: Arc<str>,
    pass_number: u32,
    current_pass: u32,
    render_scope: Option<usize>,
    // Outer Some means a graphics run is active even if it exceeded capacity.
    graphics_scope: Option<Option<usize>>,
    graphics: Pipeline,
    compute: Pipeline,
}
impl RecorderTiming {
    pub(crate) fn new(raw: Arc<ash::Device>, config: &Timing, capacity: u32, count_stages: bool) -> Self {
        let queries = QueryPools { raw, capacity, pool: vk::QueryPool::null(), statistics_pool: vk::QueryPool::null() };
        Self { idle: config.idle.clone(), queries, capacity, failed: false,
            count_stages, statistics_count: 0,
            dropped: 0, scopes: Vec::new(), phase: text("unclassified"),
            pass_number: 0, current_pass: 0, render_scope: None,
            graphics_scope: None, graphics: Pipeline::default(), compute: Pipeline::default() }
    }
    pub(crate) fn marker(&mut self, label: &str) {
        if let Some(phase) = label.strip_prefix("at1-timing:") {
            self.phase = text(phase);
        }
    }
    unsafe fn begin(&mut self, cb: vk::CommandBuffer, kind: &'static str,
                    label: Arc<str>, pipeline: Pipeline, phase: Option<&str>) -> Option<usize> {
        // The first measured operation is always outside rendering (pass begin,
        // compute or transfer). Never create/reset a query pool inside a pass.
        if self.queries.pool == vk::QueryPool::null() && !self.failed {
            if self.current_pass != 0 && kind != "render_pass" {
                self.failed = true;
            } else {
                // Empty command buffers never consume a recycled pool. The
                // requested range can be smaller than the physical allocation.
                let reused = {
                    let mut idle = self.idle.lock();
                    let at = idle.iter().position(|q| q.capacity >= self.capacity);
                    at.map(|i| idle.swap_remove(i))
                };
                if let Some(pair) = reused {
                    self.queries = pair;
                } else {
                    let info = vk::QueryPoolCreateInfo::default()
                        .query_type(vk::QueryType::TIMESTAMP).query_count(self.capacity);
                    match self.queries.raw.create_query_pool(&info, None) {
                        Ok(pool) => self.queries.pool = pool,
                        Err(_) => self.failed = true,
                    }
                }
                if !self.failed {
                    self.queries.raw.cmd_reset_query_pool(cb, self.queries.pool, 0, self.capacity);
                    if self.count_stages && self.queries.statistics_pool == vk::QueryPool::null() {
                        let counters = vk::QueryPipelineStatisticFlags::VERTEX_SHADER_INVOCATIONS |
                            vk::QueryPipelineStatisticFlags::FRAGMENT_SHADER_INVOCATIONS |
                            vk::QueryPipelineStatisticFlags::COMPUTE_SHADER_INVOCATIONS;
                        let info = vk::QueryPoolCreateInfo::default().query_type(vk::QueryType::PIPELINE_STATISTICS)
                            .query_count(self.queries.capacity / 2).pipeline_statistics(counters);
                        if let Ok(stats) = self.queries.raw.create_query_pool(&info, None) { self.queries.statistics_pool = stats; }
                    }
                    if self.queries.statistics_pool != vk::QueryPool::null() {
                        self.queries.raw.cmd_reset_query_pool(cb, self.queries.statistics_pool, 0, self.capacity / 2);
                    }
                }
            }
        }
        if self.failed || self.scopes.len() >= (self.capacity / 2) as usize {
            self.dropped += 1;
            return None;
        }
        let slot = self.scopes.len();
        // Graphics runs begin/end inside one rendering instance; dispatches
        // are outside rendering. Neither overlaps another statistics query.
        let statistics = if self.queries.statistics_pool != vk::QueryPool::null() && matches!(kind, "graphics" | "compute") {
            let index = self.statistics_count;
            self.statistics_count += 1;
            self.queries.raw.cmd_begin_query(cb, self.queries.statistics_pool, index, vk::QueryControlFlags::empty());
            Some(index)
        } else { None };
        self.scopes.push(Scope { pass: self.current_pass, kind, statistics,
            phase: phase.map_or_else(|| self.phase.clone(), text), label, pipeline, closed: false });
        self.queries.raw.cmd_write_timestamp2(cb, vk::PipelineStageFlags2::TOP_OF_PIPE,
            self.queries.pool, (slot * 2) as u32);
        Some(slot)
    }
    pub(crate) unsafe fn end(&mut self, cb: vk::CommandBuffer, slot: Option<usize>) {
        if let Some(slot) = slot {
            self.queries.raw.cmd_write_timestamp2(cb, vk::PipelineStageFlags2::BOTTOM_OF_PIPE,
                self.queries.pool, (slot * 2 + 1) as u32);
            if let Some(index) = self.scopes[slot].statistics {
                self.queries.raw.cmd_end_query(cb, self.queries.statistics_pool, index);
            }
            self.scopes[slot].closed = true;
        }
    }
    pub(crate) unsafe fn begin_render(&mut self, cb: vk::CommandBuffer, label: Option<&Arc<str>>) {
        self.pass_number += 1;
        self.current_pass = self.pass_number;
        // Pipeline state belongs to the command buffer and survives the
        // previous dynamic rendering instance, just as it does on the GPU.
        self.render_scope = self.begin(cb, "render_pass", label.cloned().unwrap_or_else(|| text("render-pass")),
            Pipeline::default(), None);
    }
    pub(crate) unsafe fn end_graphics(&mut self, cb: vk::CommandBuffer) {
        let slot = self.graphics_scope.take().flatten();
        self.end(cb, slot);
    }
    pub(crate) unsafe fn end_render(&mut self, cb: vk::CommandBuffer) {
        let slot = self.render_scope.take();
        self.end(cb, slot);
        self.current_pass = 0;
    }
    pub(crate) unsafe fn bind(&mut self, cb: vk::CommandBuffer, point: vk::PipelineBindPoint,
                              pipeline: vk::Pipeline, label: Option<&Arc<str>>) {
        let info = Pipeline { id: pipeline.as_raw(), label: label.cloned() };
        if point == vk::PipelineBindPoint::GRAPHICS {
            self.end_graphics(cb);
            self.graphics = info;
        } else if point == vk::PipelineBindPoint::COMPUTE {
            self.compute = info;
        }
    }
    pub(crate) unsafe fn draw(&mut self, cb: vk::CommandBuffer) {
        if self.graphics_scope.is_none() {
            let pipeline = self.graphics.clone();
            let label = pipeline.label.clone().unwrap_or_else(|| text("unnamed-graphics"));
            self.graphics_scope = Some(self.begin(cb, "graphics", label, pipeline, None));
        }
    }
    pub(crate) unsafe fn dispatch(&mut self, cb: vk::CommandBuffer) -> Option<usize> {
        let pipeline = self.compute.clone();
        let label = pipeline.label.clone().unwrap_or_else(|| text("unnamed-compute"));
        self.begin(cb, "compute", label, pipeline, None)
    }
    pub(crate) unsafe fn transfer(&mut self, cb: vk::CommandBuffer, label: &str,
                                   phase: Option<&str>) -> Option<usize> {
        self.begin(cb, "transfer", text(label), Pipeline::default(), phase)
    }
    fn size(&self) -> usize { self.scopes.len() + self.dropped }

    unsafe fn read_statistics(&self) -> Vec<[u64; 4]> {
        // Vulkan writes results in ascending pipeline-statistic bit order,
        // then availability. Harvest only after the existing timeline proof.
        let mut counts = vec![[0u64; 4]; self.statistics_count as usize];
        if !counts.is_empty() && self.queries.raw.get_query_pool_results(self.queries.statistics_pool, 0, &mut counts,
            vk::QueryResultFlags::TYPE_64 | vk::QueryResultFlags::WITH_AVAILABILITY)
                .is_err_and(|e| e != vk::Result::NOT_READY) { counts.clear(); }
        counts
    }

    unsafe fn read(&self, bits: u32, period: f64) -> Vec<Option<(u64, u64, f64)>> {
        let mut values = vec![[0u64; 2]; self.scopes.len() * 2];
        if values.is_empty() { return Vec::new(); }
        // Each element is [value, availability]; ash uses its size as stride.
        // No WAIT, PARTIAL, fence wait, queue/device idle or new timeline poll.
        let result = self.queries.raw.get_query_pool_results(self.queries.pool, 0, &mut values,
            vk::QueryResultFlags::TYPE_64 | vk::QueryResultFlags::WITH_AVAILABILITY);
        if result.is_err_and(|e| e != vk::Result::NOT_READY) {
            return vec![None; self.scopes.len()];
        }
        self.scopes.iter().zip(values.chunks_exact(2)).map(|(scope, pair)| {
            if !scope.closed || pair[0][1] == 0 || pair[1][1] == 0 { return None; }
            let a = pair[0][0] & tick_mask(bits);
            let b = pair[1][0] & tick_mask(bits);
            Some((a, b, elapsed_ticks(a, b, bits) as f64 * period))
        }).collect()
    }
    pub(crate) fn recycle_completed(self) {
        if self.queries.pool == vk::QueryPool::null() { return; }
        let mut idle = self.idle.lock();
        if idle.len() < IDLE_LIMIT { idle.push(self.queries); }
    }
}
impl Drop for QueryPools {
    fn drop(&mut self) {
        if self.statistics_pool != vk::QueryPool::null() {
            unsafe { self.raw.destroy_query_pool(self.statistics_pool, None); }
        }
        if self.pool != vk::QueryPool::null() {
            unsafe { self.raw.destroy_query_pool(self.pool, None); }
        }
    }
}
struct Pending {
    submit: u64,
    list: usize,
    timing: RecorderTiming,
}
struct Finished {
    submit: u64,
    list: usize,
    dropped: usize,
    scopes: Vec<Scope>,
    values: Vec<Option<(u64, u64, f64)>>,
    statistics: Vec<[u64; 4]>,
}

pub(crate) struct Journal {
    first: u64,
    last: u64,
    limit: usize,
    accepted: usize,
    pending: VecDeque<Pending>,
    finished: Vec<Finished>,
    skipped_lists: usize,
    skipped_scopes: usize,
}
impl Default for Journal {
    fn default() -> Self {
        let first = env_number("AT1_VK_PASS_FROM_SUBMIT", 1u64).max(1);
        let last = env_number("AT1_VK_PASS_TO_SUBMIT", u64::MAX).max(first);
        Self { first, last, limit: env_number("AT1_VK_PASS_MAX_SCOPES", DEFAULT_SCOPE_LIMIT)
            .clamp(1, 2_000_000), accepted: 0, pending: VecDeque::new(),
            finished: Vec::new(), skipped_lists: 0, skipped_scopes: 0 }
    }
}
impl Journal {
    pub(crate) fn record(&mut self, submit: u64, list: usize, timing: &mut Option<RecorderTiming>) {
        if submit < self.first || submit > self.last { return; }
        let Some(record) = timing.as_ref() else { return; };
        let size = record.size();
        if size == 0 { return; }
        if self.pending.len() >= PENDING_LIMIT || size > self.limit.saturating_sub(self.accepted) {
            self.skipped_lists += 1;
            self.skipped_scopes += size;
            // Leave ownership with the original list until ordinary retirement.
            return;
        }
        self.accepted += size;
        self.pending.push_back(Pending { submit, list, timing: timing.take().unwrap() });
    }
    pub(crate) unsafe fn harvest_if_needed(&mut self, device: &Device) {
        // The map normally submits one visual list and at most one upload
        // list. Retire that much continuously instead of stopping a frame to
        // read ~64 lists. Allow bursts to use the original journal headroom.
        if self.pending.is_empty() { return; }
        let budget = self.pending.len().saturating_sub(PENDING_LIMIT / 2).max(2);
        self.harvest(device, budget);
    }
    unsafe fn harvest(&mut self, device: &Device, mut budget: usize) {
        use std::sync::atomic::Ordering;
        let completed = device.completed.load(Ordering::Acquire);
        let bits = device.adapter.timestamp_valid_bits;
        let period = f64::from(device.adapter.properties.limits.timestamp_period);
        while budget > 0 && self.pending.front().is_some_and(|p| p.submit <= completed) {
            budget -= 1;
            let mut item = self.pending.pop_front().unwrap();
            let values = item.timing.read(bits, period);
            let statistics = item.timing.read_statistics();
            self.finished.push(Finished { submit: item.submit, list: item.list,
                dropped: item.timing.dropped, scopes: std::mem::take(&mut item.timing.scopes), values, statistics });
            item.timing.recycle_completed();
        }
    }
    pub(crate) unsafe fn report(&mut self, device: &Device) {
        self.harvest(device, usize::MAX);
        let bits = device.adapter.timestamp_valid_bits;
        let period = f64::from(device.adapter.properties.limits.timestamp_period);
        eprintln!("[at1-gpu-pass] begin version=1 period_ns={period} valid_bits={bits} first={} last={}", self.first, self.last);
        let mut scopes = 0;
        let mut dropped = 0;
        for list in &self.finished {
            scopes += list.scopes.len();
            dropped += list.dropped;
            eprintln!("[at1-gpu-pass] submit={} list={} scopes={} dropped={}", list.submit, list.list, list.scopes.len(), list.dropped);
            for (index, (scope, value)) in list.scopes.iter().zip(&list.values).enumerate() {
                if let Some(slot) = scope.statistics {
                    if let Some([vs, fs, cs, available]) = list.statistics.get(slot as usize) {
                        if *available != 0 {
                            eprintln!("[at1-gpu-invocations] submit={} list={} scope={} pass={} vertex={} fragment={} compute={}",
                                list.submit, list.list, index, scope.pass, vs, fs, cs);
                        }
                    }
                }
                let timing = match value {
                    Some((a, b, ns)) => format!("begin_tick={a} end_tick={b} elapsed_ns={ns:.0}"),
                    None => "begin_tick=- end_tick=- elapsed_ns=-".into(),
                };
                eprintln!("[at1-gpu-pass] submit={} list={} scope={} pass={} kind={} phase_hex={} label_hex={} pipeline={} {}",
                    list.submit, list.list, index, scope.pass, scope.kind, hex(&scope.phase), hex(&scope.label), scope.pipeline.id, timing);
            }
        }
        eprintln!("[at1-gpu-pass] end lists={} scopes={scopes} dropped={dropped} skipped_lists={} skipped_scopes={} pending={}",
            self.finished.len(), self.skipped_lists, self.skipped_scopes, self.pending.len());
    }
    #[cfg(test)]
    pub(crate) fn test_saturate(&mut self) { self.limit = self.accepted; }
    #[cfg(test)]
    pub(crate) fn test_skipped(&self) -> (usize, usize) { (self.skipped_lists, self.skipped_scopes) }
    #[cfg(test)]
    pub(crate) unsafe fn test_samples(&mut self, device: &Device) -> Vec<(u64, &'static str, bool)> {
        self.harvest(device, usize::MAX);
        self.finished.iter().flat_map(|list| list.scopes.iter().zip(&list.values)
            .map(move |(scope, value)| (list.submit, scope.kind, value.is_some()))).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn wraps_at_queue_valid_bits() {
        assert_eq!(elapsed_ticks(250, 4, 8), 10);
        assert_eq!(elapsed_ticks(u64::MAX - 2, 2, 64), 5);
        assert_eq!(elapsed_ticks(20, 20, 48), 0);
    }
    #[test]
    fn labels_have_lossless_whitespace_safe_encoding() {
        assert_eq!(hex("world α"), "776f726c6420ceb1");
        assert_eq!(hex(""), "-");
    }
}
