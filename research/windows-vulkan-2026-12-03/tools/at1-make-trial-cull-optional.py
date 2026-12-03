from pathlib import Path

owner = Path('upstream/runtime/runtime/src/render/gpu/hwdraw.cpp')
source = owner.read_text()
before = '    if (!replay && native && pc.pass_count>1 && path==WorldPath::field && !clipped &&'
after = '''    static const bool trial_scissor_culling=[] {
        const char *value=std::getenv("AT1_WORLD_SCISSOR_CULL_QA");
        return value && std::string_view(value)=="1";
    }();
    if (trial_scissor_culling && !replay && native && pc.pass_count>1 && path==WorldPath::field && !clipped &&'''
if source.count(before) != 1:
    raise ValueError('expected one authored multipass draw gate')
owner.write_text(source.replace(before, after))
