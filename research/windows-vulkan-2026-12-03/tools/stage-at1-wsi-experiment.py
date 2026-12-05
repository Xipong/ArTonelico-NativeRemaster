from pathlib import Path
import sys


owner = Path(sys.argv[1]) / 'wgpu-hal/src/vulkan/swapchain/native.rs'
source = owner.read_text(encoding='utf-8')


def change(before, after):
    global source
    if source.count(before) != 1:
        raise ValueError(before)
    source = source.replace(before, after)


change('        // NOTE: It\'s important that we define the same number of acquire/present semaphores', '''        let defer_acquire_fence = cfg!(target_os = "windows")
            && std::env::var_os("AT1_VULKAN_DEFER_ACQUIRE_FENCE_QA")
                .is_some_and(|value| value == "1");

        // NOTE: It's important that we define the same number of acquire/present semaphores''')
change('''            fence,
            config: config.clone(),''', '''            fence,
            acquire_fence_pending: false,
            defer_acquire_fence,
            config: config.clone(),''')
change('''    /// Fence used to wait on the acquired image.
    fence: Option<vk::Fence>,''', '''    /// Win32 CPU throttle. GPU access still waits on the acquire semaphore.
    fence: Option<vk::Fence>,
    acquire_fence_pending: bool,
    defer_acquire_fence: bool,''')
change('''        profiling::scope!("Swapchain::release_resources");
        {''', '''        profiling::scope!("Swapchain::release_resources");
        // A discarded image may never have submitted a wait on its semaphore.
        // Finish that acquire before destroying either synchronization object.
        let _ = self.finish_acquire_fence(u64::MAX);
        {''')
change('''        let acquire_fence = self.fence.unwrap_or_else(vk::Fence::null);''', '''        // In the deferred mode this retires the previous acquisition before
        // reusing its fence. The first draw can wait for the new image on GPU.
        if let Err(error) = self.finish_acquire_fence(timeout_ns) {
            return Err(match error {
                vk::Result::TIMEOUT => crate::SurfaceError::Timeout,
                other => map_host_device_oom_and_lost_err(other).into(),
            });
        }
        let acquire_fence = self.fence.unwrap_or_else(vk::Fence::null);''')
change('''        if let Some(fence) = self.fence {
            unsafe {
                // The `wait_all` argument must be `true` to avoid crash on some Android devices. See https://github.com/gfx-rs/wgpu/pull/8769
                self.device
                    .raw
                    .wait_for_fences(&[fence], true, timeout_ns)
                    .map_err(map_host_device_oom_and_lost_err)?;

                self.device
                    .raw
                    .reset_fences(&[fence])
                    .map_err(map_host_device_oom_and_lost_err)?;
            }
        }''', '''        self.acquire_fence_pending = self.fence.is_some();
        if !self.defer_acquire_fence {
            self.finish_acquire_fence(timeout_ns).map_err(|error| match error {
                // This call already acquired the image. Require a new
                // swapchain before retrying instead of losing that ownership.
                vk::Result::TIMEOUT => crate::SurfaceError::Outdated,
                other => map_host_device_oom_and_lost_err(other).into(),
            })?;
        }''')
change('''impl NativeSwapchain {
    pub(crate) fn as_raw(&self) -> vk::SwapchainKHR {''', '''impl NativeSwapchain {
    fn finish_acquire_fence(&mut self, timeout_ns: u64) -> Result<(), vk::Result> {
        if self.acquire_fence_pending {
            let fence = self.fence.expect("pending acquire must own a fence");
            unsafe {
                self.device.raw.wait_for_fences(&[fence], true, timeout_ns)?;
                self.device.raw.reset_fences(&[fence])?;
            }
            self.acquire_fence_pending = false;
        }
        Ok(())
    }

    pub(crate) fn as_raw(&self) -> vk::SwapchainKHR {''')

owner.write_text(source, encoding='utf-8')
