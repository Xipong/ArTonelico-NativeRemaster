//! One live declaration per device. Owners keep the returned objects, while
//! this index holds only weak references: it cannot extend a device or retain
//! scene resources after their final command has completed.
use super::*;
use std::sync::Weak;

#[derive(Clone, Copy, Default)]
pub(super) struct DeclarationCounts {
    pub requests: u64,
    pub reused: u64,
    pub created: u64,
    pub failed: u64,
}
enum Declaration<T> {
    Live(Weak<T>),
    Building(Arc<Pending<T>>),
}
struct Pending<T> {
    result: Mutex<Option<Result<Arc<T>, String>>>,
    ready: parking_lot::Condvar,
}
impl<T> Pending<T> {
    fn new() -> Self { Self { result: Mutex::new(None), ready: parking_lot::Condvar::new() } }
    fn wait(&self) -> Result<Arc<T>, String> {
        let mut result = self.result.lock();
        while result.is_none() { self.ready.wait(&mut result); }
        result.as_ref().unwrap().clone()
    }
}
struct Entries<K, T> {
    values: BTreeMap<K, Declaration<T>>,
    insertions: usize,
    counts: DeclarationCounts,
}
impl<K, T> Default for Entries<K, T> {
    fn default() -> Self {
        Self { values: BTreeMap::new(), insertions: 0, counts: DeclarationCounts::default() }
    }
}

/// Native creation never holds the index lock. Independent owners can prepare
/// different declarations concurrently; identical requests share one in-flight
/// result. Neither failures nor completed objects are strongly pinned here.
pub(super) struct LiveDeclarations<K, T>(Mutex<Entries<K, T>>);
impl<K, T> Default for LiveDeclarations<K, T> {
    fn default() -> Self { Self(Mutex::new(Entries::default())) }
}
impl<K: Ord + Clone, T> LiveDeclarations<K, T> {
    pub(super) fn get_or_create(&self, key: K,
        create: impl FnOnce() -> Result<Arc<T>, String>) -> Result<Arc<T>, String> {
        let (pending, creator) = {
            let mut entries = self.0.lock();
            entries.counts.requests += 1;
            if let Some(Declaration::Live(old)) = entries.values.get(&key) {
                if let Some(value) = old.upgrade() {
                    entries.counts.reused += 1;
                    return Ok(value);
                }
            }
            if let Some(Declaration::Building(pending)) = entries.values.get(&key) {
                (pending.clone(), false)
            } else {
                let pending = Arc::new(Pending::new());
                entries.values.insert(key.clone(), Declaration::Building(pending.clone()));
                (pending, true)
            }
        };
        if !creator {
            let result = pending.wait();
            let mut entries = self.0.lock();
            if result.is_ok() { entries.counts.reused += 1; }
            else { entries.counts.failed += 1; }
            return result;
        }
        // If a Rust factory unwinds, wake peer requests before propagating
        // that panic. A failed owner must not strand another recording lane.
        let result = match std::panic::catch_unwind(std::panic::AssertUnwindSafe(create)) {
            Ok(result) => result,
            Err(panic) => {
                let _ = self.publish(key, &pending, Err("native declaration creation interrupted".into()));
                std::panic::resume_unwind(panic);
            }
        };
        self.publish(key, &pending, result)
    }

    fn publish(&self, key: K, pending: &Pending<T>, result: Result<Arc<T>, String>) -> Result<Arc<T>, String> {
        {
            let mut entries = self.0.lock();
            match &result {
                Ok(value) => {
                    entries.counts.created += 1;
                    if entries.insertions >= 64 {
                        entries.values.retain(|_, value| match value {
                            Declaration::Live(value) => value.strong_count() != 0,
                            Declaration::Building(_) => true,
                        });
                        entries.insertions = 0;
                    }
                    entries.values.insert(key, Declaration::Live(Arc::downgrade(value)));
                    entries.insertions += 1;
                }
                Err(_) => {
                    entries.values.remove(&key);
                    entries.counts.failed += 1;
                }
            }
        }
        *pending.result.lock() = Some(result.clone());
        pending.ready.notify_all();
        result
    }
    pub(super) fn counts(&self) -> DeclarationCounts { self.0.lock().counts }
}

#[derive(Default)]
pub(crate) struct Declarations {
    pub(super) shaders: LiveDeclarations<At1VkShaderProgram, ShaderModule>,
    // The build emits one immutable word array per compiled shader. Its
    // address and length identify exactly that binary, shared by every public
    // program that refers to it. These are never caller-provided addresses.
    pub(super) binaries: LiveDeclarations<(usize, usize), ShaderBinary>,
    pub(super) sets: LiveDeclarations<Vec<(u32, u32, u32)>, DescriptorSetLayout>,
    pub(super) layouts: LiveDeclarations<(Vec<vk::DescriptorSetLayout>, u32, u32), PipelineLayout>,
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::{atomic::{AtomicUsize, Ordering}, Barrier};

    #[test]
    fn unrelated_native_creation_is_not_serialized_by_the_index() {
        use std::{sync::mpsc, time::Duration};
        let index = LiveDeclarations::<u32, u32>::default();
        let (entered, waiting) = mpsc::channel();
        let (release, resume) = mpsc::channel();
        std::thread::scope(|scope| {
            let shared = &index;
            let held = scope.spawn(move || shared.get_or_create(1, || {
                entered.send(()).unwrap();
                resume.recv_timeout(Duration::from_secs(10)).unwrap();
                Ok(Arc::new(11))
            }).unwrap());
            waiting.recv_timeout(Duration::from_secs(10)).unwrap();
            assert_eq!(*index.get_or_create(2, || Ok(Arc::new(22))).unwrap(), 22);
            release.send(()).unwrap();
            assert_eq!(*held.join().unwrap(), 11);
        });
    }

    #[test]
    fn concurrent_owners_share_creation_without_pin_or_failure_poisoning() {
        let index = LiveDeclarations::<u32, u32>::default();
        let created = AtomicUsize::new(0);
        assert!(index.get_or_create(7, || Err("allocation failed".into())).is_err());
        let owners = std::thread::scope(|scope| {
            (0..8).map(|_| scope.spawn(|| index.get_or_create(7, || {
                created.fetch_add(1, Ordering::Relaxed);
                Ok(Arc::new(42))
            }).unwrap())).collect::<Vec<_>>().into_iter()
                .map(|thread| thread.join().unwrap()).collect::<Vec<_>>()
        });
        assert_eq!(created.load(Ordering::Relaxed), 1);
        assert!(owners.iter().all(|owner| Arc::ptr_eq(owner, &owners[0])));
        let weak = Arc::downgrade(&owners[0]);
        drop(owners);
        assert!(weak.upgrade().is_none());
        assert_eq!(*index.get_or_create(7, || Ok(Arc::new(91))).unwrap(), 91);
    }
    #[test]
    fn interface_creation_is_per_key_and_failure_is_retryable() {
        let cache = LiveDeclarations::<u32, u32>::default();
        let calls = AtomicUsize::new(0);
        let start = Barrier::new(12);
        let values = std::thread::scope(|scope| {
            (0..12).map(|_| scope.spawn(|| {
                start.wait();
                cache.get_or_create(7, || {
                    calls.fetch_add(1, Ordering::Relaxed);
                    // Creating an unrelated interface from a creator must not
                    // encounter a held map lock or serialize behind this key.
                    let other = cache.get_or_create(31, || Ok(Arc::new(31)))?;
                    assert_eq!(*other, 31);
                    Ok(Arc::new(7))
                }).unwrap()
            })).collect::<Vec<_>>().into_iter().map(|job| job.join().unwrap()).collect::<Vec<_>>()
        });
        assert_eq!(calls.load(Ordering::Relaxed), 1);
        assert!(values.iter().all(|value| Arc::ptr_eq(value, &values[0])));
        assert!(cache.get_or_create(99, || Err("transient allocation failure".into())).is_err());
        assert_eq!(*cache.get_or_create(99, || Ok(Arc::new(99))).unwrap(), 99);

        let expired = Arc::downgrade(&values[0]);
        drop(values);
        assert!(expired.upgrade().is_none());
        let held = cache.get_or_create(7, || Ok(Arc::new(17))).unwrap();
        for key in 100..400 { drop(cache.get_or_create(key, || Ok(Arc::new(key))).unwrap()); }
        assert!(cache.0.lock().values.len() <= 64, "dead interfaces cannot accumulate indefinitely");
        assert!(Arc::ptr_eq(&held, &cache.get_or_create(7, || panic!("a live interface was pruned")).unwrap()));
    }

}
