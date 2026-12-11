//! One live declaration per device. Owners keep the returned objects, while
//! this index holds only weak references: it cannot extend a device or retain
//! scene resources after their final command has completed.
use super::*;
use std::sync::Weak;

struct Entries<K, T> {
    values: BTreeMap<K, Weak<T>>,
    insertions: usize,
}
impl<K, T> Default for Entries<K, T> {
    fn default() -> Self { Self { values: BTreeMap::new(), insertions: 0 } }
}

/// Creating a declaration is brief and serialized for identical owners. The
/// expensive graphics/compute pipeline compilation is outside this index.
/// Failed creation is never published and a later request can retry.
pub(super) struct LiveDeclarations<K, T>(Mutex<Entries<K, T>>);
impl<K, T> Default for LiveDeclarations<K, T> {
    fn default() -> Self { Self(Mutex::new(Entries::default())) }
}
impl<K: Ord, T> LiveDeclarations<K, T> {
    pub(super) fn get_or_create(&self, key: K,
        create: impl FnOnce() -> Result<Arc<T>, String>) -> Result<Arc<T>, String> {
        let mut entries = self.0.lock();
        if let Some(value) = entries.values.get(&key).and_then(Weak::upgrade) {
            return Ok(value);
        }
        let value = create()?;
        // Bound dead identities without walking every live declaration on
        // each lookup. No native object is retained or destroyed by a sweep.
        if entries.insertions >= 64 {
            entries.values.retain(|_, value| value.strong_count() != 0);
            entries.insertions = 0;
        }
        entries.values.insert(key, Arc::downgrade(&value));
        entries.insertions += 1;
        Ok(value)
    }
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
    use std::sync::atomic::{AtomicUsize, Ordering};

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
}
