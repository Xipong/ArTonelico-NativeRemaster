from pathlib import Path
import sys


file = Path(sys.argv[1]) / 'native/hal/src/device.rs'
source = file.read_text(encoding='utf-8')
old = '''        adapter
            .raw
            .open(required, &limits, &wgt::MemoryHints::Performance)'''
new = '''        let memory_hints = device_memory_hints(adapter.info.backend);
        adapter
            .raw
            .open(required, &limits, &memory_hints)'''
if source.count(old) != 1:
    raise ValueError('HAL open call changed')
anchor = '''#[no_mangle]
pub unsafe extern "C" fn at1HalOpenDevice('''
helper = '''fn device_memory_hints(backend: wgt::Backend) -> wgt::MemoryHints {
    if cfg!(target_os = "windows") && backend == wgt::Backend::Vulkan {
        const MIB: u64 = 1024 * 1024;
        let selected = std::env::var("AT1_VULKAN_MEMORY_HINT_QA");
        let hint = match selected.as_deref() {
            Ok("usage") => wgt::MemoryHints::MemoryUsage,
            Ok("small") => wgt::MemoryHints::Manual {
                suballocated_device_memory_block_size: 32 * MIB..128 * MIB,
            },
            Ok("performance") | Err(_) => return wgt::MemoryHints::Performance,
            Ok(other) => {
                eprintln!("[at1-vulkan-memory] unknown QA hint={other:?}; using performance");
                return wgt::MemoryHints::Performance;
            }
        };
        eprintln!("[at1-vulkan-memory] QA hint={hint:?}");
        return hint;
    }
    wgt::MemoryHints::Performance
}

'''
if source.count(anchor) != 1:
    raise ValueError('HAL open declaration changed')
file.write_text(source.replace(old, new).replace(anchor, helper + anchor), encoding='utf-8', newline='\n')
