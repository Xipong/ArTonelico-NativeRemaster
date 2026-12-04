"""Device list labels retain distinct Unicode identities in the bounded game menu."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def test_native_unicode_audio_choices():
    code = r'''
#include "audio_output_device.hpp"
#include <cassert>
int main() {
    using namespace ps2sound;
    const auto choices=output_choices({"Наушники 音楽","長い名前","Ёжик Щука","duplicate","duplicate"});
    assert(choices.size()==4 && choices.front().empty());
    assert(output_choice_label(choices,"Наушники 音楽")=="#2/3: Naushniki ??");
    assert(output_choice_label(choices,"Ёжик Щука")=="#1/3: Yozhik Shchuka");
    assert(output_choice_label(choices,"長い名前")!=output_choice_label(choices,"Наушники 音楽"));
    assert(output_choice_label(choices,"gone").starts_with("Missing: "));
}
'''
    with tempfile.TemporaryDirectory() as folder:
        src=Path(folder)/'choices.cpp';src.write_text(code)
        exe=Path(folder)/'choices'
        subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/host'),str(src),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
