"""Collect a conservative Cargo.lock-wide notice superset, executing no crates.

All source archives are checked against the project's Cargo.lock checksums.
The inventory intentionally includes non-Windows/build-only packages rather than
claiming binary-level linked-crate discovery. Fail closed on missing legal text.
Requires Python 3.11+ (tomllib).
"""
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import tarfile
import tomllib
import urllib.request
from concurrent.futures import ThreadPoolExecutor
def get(url,sha):
    if url.startswith('https://static.crates.io/crates/'):
        cargo=Path(os.environ.get('CARGO_HOME',str(Path.home()/'.cargo')))
        for archive in (cargo/'registry/cache').glob('*/'+url.rsplit('/',1)[1]):
            data=archive.read_bytes()
            if len(data)<=64*1024*1024 and hashlib.sha256(data).hexdigest()==sha:
                return data
    with urllib.request.urlopen(url,timeout=90) as r:data=r.read(64*1024*1024+1)
    if len(data)>64*1024*1024 or hashlib.sha256(data).hexdigest()!=sha:raise ValueError('notice source checksum/size mismatch: '+url)
    return data

def collect_package(p):
    name,version=p['name'],p['version']
    if not re.fullmatch(r'[A-Za-z0-9_-]+',name) or not re.fullmatch(r'[A-Za-z0-9.+_-]+',version):raise ValueError('invalid registry identity')
    if p.get('source')!='registry+https://github.com/rust-lang/crates.io-index':raise ValueError('unsupported notice source: '+name)
    url=f'https://static.crates.io/crates/{name}/{name}-{version}.crate'
    data=get(url,p['checksum']);legal=[];metadata={};vcs={}
    with tarfile.open(fileobj=io.BytesIO(data),mode='r:gz') as tar:
        for m in tar:
            path=PurePosixPath(m.name)
            if not m.isfile():continue
            if path.is_absolute() or '..' in path.parts or m.size>4*1024*1024:raise ValueError('unsafe notice archive')
            if str(path)==f'{name}-{version}/.cargo_vcs_info.json':vcs=json.loads(tar.extractfile(m).read())
            if str(path)==f'{name}-{version}/Cargo.toml':metadata=tomllib.loads(tar.extractfile(m).read().decode('utf-8'))['package']
            if any(t in path.name.lower() for t in ['license','licence','copying','copyright','notice']) and path.suffix.lower() not in {'.rs','.c','.cpp','.py','.sh'}:
                raw=tar.extractfile(m).read();text=raw.decode('utf-8')
                if text.strip():legal.append((m.name,text))
    if not legal:
        # Some workspace crates omit inherited root licenses from .crate files.
        # The verified archive binds both repository and exact source commit.
        repo=metadata.get('repository','').removesuffix('.git').rstrip('/')
        commit=vcs.get('git',{}).get('sha1','')
        if not re.fullmatch(r'https://github.com/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+',repo) or not re.fullmatch('[0-9a-f]{40}',commit):
            raise ValueError('missing legal texts and unbound upstream: '+name)
        base=repo.removeprefix('https://github.com/')
        # Curated recovery inventory was verified against exact Git tree/blob IDs.
        # Raw, SHA256-pinned texts avoid unauthenticated GitHub API rate limits
        # on shared Actions runner IPs; unknown upstreams fail closed.
        pins=json.loads(Path(__file__).with_name('ci_vulkan_legal_pins.json').read_text())
        entries=pins.get(f'{base}@{commit}')
        cc0_exception=name=='hexf-parse' and version=='0.2.1' and metadata.get('license')=='CC0-1.0'
        if entries is None and not cc0_exception:raise ValueError('unreviewed upstream legal recovery: '+name)
        parents=set(PurePosixPath(vcs.get('path_in_vcs','')).parents)|{PurePosixPath('.'),PurePosixPath(vcs.get('path_in_vcs',''))}
        for filename,sha in (entries or {}).items():
            path=PurePosixPath(filename)
            if path.is_absolute() or '..' in path.parts or path.parent not in parents:raise ValueError('invalid pinned legal path')
            raw=get(f'https://raw.githubusercontent.com/{base}/{commit}/{filename}',sha)
            if not raw.strip() or len(raw)>4*1024*1024:raise ValueError('empty/oversized upstream legal blob')
            legal.append((f'{repo}/blob/{commit}/{filename}',raw.decode('utf-8')))
    if not legal and name=='hexf-parse' and version=='0.2.1' and metadata.get('license')=='CC0-1.0':
        # This exact crate/upstream declares CC0 in Cargo.toml but ships no
        # legalcode file. Preserve its bound author attribution and full CC0.
        url_cc0='https://raw.githubusercontent.com/spdx/license-list-data/v3.27.0/text/CC0-1.0.txt'
        legal.append((url_cc0,get(url_cc0,'a2010f343487d3f7618affe54f789f5487602331c0a8d03f49e9a7c547cf0499').decode('utf-8')))
    if not legal:raise ValueError(f'no legal texts after upstream recovery: {name}-{version}')
    return {'name':name,'version':version,'url':url,'sha256':p['checksum'],'license':metadata.get('license',''),'authors':metadata.get('authors',[]),'texts':sorted(legal)}

def prepare(out):
    out=Path(out)
    if out.exists():raise ValueError('notice output must be fresh')
    root=Path(__file__).resolve().parents[1]
    lock=(root/'native/hal/Cargo.lock').read_bytes()
    packages=tomllib.loads(lock.decode('utf-8'))['package']
    local=[p for p in packages if 'source' not in p]
    if len(local)!=1 or local[0]['name']!='at1-vulkan-hal':
        raise ValueError('unexpected unbound local HAL package')
    if any(p['name'] in ('wgpu-core','wgpu-native','wgpu','wgpu-hal','wgpu-types') for p in packages):
        raise ValueError('native Vulkan must not depend on WebGPU crates')
    with ThreadPoolExecutor(max_workers=4) as pool:
        records=list(pool.map(collect_package,[p for p in packages if 'source' in p]))
    hal=next(r for r in records if r['name']=='naga')
    chunks=['Ar tonelico native Vulkan 1.3 renderer (ash, Naga and gpu-allocator).\n'
            'Dependencies bound by native/hal/Cargo.lock, including build/other-platform crates.\n'
            'The Rust standard library is MIT OR Apache-2.0, copyright The Rust Project Developers.\n'
            'No claim of exact linked-crate selection.\n']
    for r in records:
        chunks.append('\n'+'='*72+'\n'+json.dumps({k:v for k,v in r.items() if k!='texts'},ensure_ascii=False,indent=2)+'\n')
        for name,text in r['texts']:chunks.append('\n--- '+name+' ---\n'+text+'\n')
    header_root=root/'licenses/hal'
    for name in ('LICENSE.MIT','LICENSE.BSD-3-Clause'):
        chunks.append('\n--- C ABI declarations: '+name+' ---\n'+(header_root/name).read_text()+'\n')
    out.mkdir(parents=True)
    for name in ('LICENSE.MIT','LICENSE.APACHE'):
        text=next(text for path,text in hal['texts'] if PurePosixPath(path).name==name)
        (out/(name+'.txt')).write_text(text,encoding='utf-8')
    (out/'NOTICE.txt').write_text(''.join(chunks),encoding='utf-8')
    manifest={'implementation':'at1-vulkan-hal','cargo_lock_sha256':hashlib.sha256(lock).hexdigest(),
              'packages':[{k:v for k,v in r.items() if k!='texts'} for r in records]}
    (out/'source-inventory.txt').write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
    return len(records)
if __name__=='__main__':
    import sys
    print('verified notice packages:',prepare(sys.argv[1]))
