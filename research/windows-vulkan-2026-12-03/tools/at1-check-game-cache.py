from hashlib import sha256
import json
from pathlib import Path
import sys

checkout = Path(sys.argv[1])
generated = Path(sys.argv[2])
shared_archive = Path(sys.argv[3])
sys.path.insert(0, str(checkout / 'tools'))
from build_windows import game_inputs

actual = game_inputs(generated, checkout / 'upstream/runtime')
shared_digest = sha256(shared_archive.read_bytes()).hexdigest()
print('shared archive', shared_digest)
for path in map(Path, sys.argv[4:]):
    receipt = json.loads(path.read_text(encoding='utf-8-sig'))
    previous = receipt['game_inputs']
    print(path, receipt.get('runtime_revision'), receipt.get('build_cache', {}).get('libps2game.a'))
    for kind in ('generated_files', 'runtime_headers'):
        left, right = actual[kind], previous[kind]
        changed = sorted(key for key in left.keys() | right.keys() if left.get(key) != right.get(key))
        print(kind, len(changed), changed[:22])
