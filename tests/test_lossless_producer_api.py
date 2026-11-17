"""Producer/control clients do not import the SIF/IRX session implementation."""
from pathlib import Path
import hashlib,shutil,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]
class ProducerApi(unittest.TestCase):
 def test_unchanged_class_and_method_bodies(self):
  runtime=ROOT/'upstream/runtime/runtime/src/iop'
  for name,expected in [('native_lossless_stream.hpp','3d86f1d339a52fd6ec0336861fc3d7eb185b487be6c319e977d37b0f954e1fa3'),('native_lossless_stream.cpp','16cd8ee03460bb29c735df25c9b2598755d9b2fd9c234e73f9ef517ade4eceda')]:
   source=(runtime/name).read_text();body=source[source.index('namespace ps2::iop::native_music {'):]
   self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),expected)
  self.assertNotIn('#include "native_cri_session.hpp"',(runtime/'native_lossless_stream.hpp').read_text())
  for path in (runtime/'native_lossless_stream.cpp',ROOT/'tests/native_lossless_stream_cpu.cpp',ROOT/'tests/native_music_stream_schedule_cpu.cpp'):
   self.assertIn('#include "native_cri_session.hpp"',path.read_text())

 def test_layout_matches_previous_dependency_form(self):
  runtime=ROOT/'upstream/runtime/runtime/src/iop'
  vendor=ROOT/'third_party/bozo_native_irx/include'
  current=(runtime/'native_lossless_stream.hpp').read_text()
  legacy=current.replace('namespace ps2::iop::native_cri { class Session; }\n\n','',1)
  legacy=legacy.replace('#pragma once\n','#pragma once\n#include "native_cri_session.hpp"\n',1)
  self.assertEqual(hashlib.sha256(legacy.encode()).hexdigest(),'3633dac3eb4f9214a04b8bc0c7bb9b5dc38488b75bfe11669a4fe76d3fdcb5ee')
  with tempfile.TemporaryDirectory() as td:
   td=Path(td);(td/'legacy.hpp').write_text(legacy)
   outputs=[]
   for header in ('native_lossless_stream.hpp','legacy.hpp'):
    (td/'layout.cpp').write_text('#include "'+header+'"\n#include <iostream>\nint main(){using S=ps2::iop::native_music::LosslessStream;std::cout<<sizeof(S)<<" "<<alignof(S)<<" "<<sizeof(S::Identity)<<" "<<alignof(S::Identity)<<" "<<int(S::State::LostLease); }\n')
    exe=td/'layout'
    subprocess.run(['g++','-std=c++20','-I'+str(td),'-I'+str(runtime),'-I'+str(vendor),str(td/'layout.cpp'),'-o',str(exe)],check=True)
    outputs.append(subprocess.check_output([str(exe)],text=True))
   self.assertEqual(*outputs)

 def test_actual_control_header_without_session_guest_headers(self):
  runtime=ROOT/'upstream/runtime/runtime/src/iop'
  with tempfile.TemporaryDirectory() as td:
   td=Path(td)
   for name in ('native_cri_session.hpp','native_lossless_music.hpp','sif.hpp','bozo/native/compiled_libraries.h','ps2/cpu.hpp','ps2/memory.hpp'):
    p=td/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('#error forbidden-session-implementation\n')
   for name in ('native_lossless_stream.hpp','native_music_source.hpp','native_music_source_block.hpp','native_game_music_control.hpp'):
    shutil.copyfile(runtime/name,td/name)
   (td/'consumer.cpp').write_text(r'''
#include "native_game_music_control.hpp"
#include <type_traits>
using namespace ps2::iop;
using S=native_music::LosslessStream;
using C=native_music::GameMusicControl;
static_assert(std::is_constructible_v<S,native_cri::Session&,native_music::PcmSource&>);
static_assert(!std::is_copy_constructible_v<S>);
static_assert(std::is_same_v<decltype(&S::begin),bool(S::*)(native_music::TrackKey,std::uint32_t)>);
static_assert(std::is_same_v<decltype(&S::source_identity),std::optional<S::Identity>(S::*)()const>);
static_assert(std::is_same_v<decltype(&C::apply),C::Result(C::*)(std::uint32_t,std::uint64_t,C::Control)>);
C::Result observe(C& control,std::uint32_t handle,std::uint64_t epoch) {
 return control.apply(handle,epoch,C::Control::Pause);
}
''')
   command=['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsyntax-only','-I'+str(td),str(td/'consumer.cpp')]
   subprocess.run(command,check=True)
   # Ensure the poison really rejects the former transitive Session import.
   header=td/'native_lossless_stream.hpp';header.write_text('#include "native_cri_session.hpp"\n'+header.read_text())
   rejected=subprocess.run(command,capture_output=True,text=True)
   self.assertNotEqual(rejected.returncode,0)
   self.assertIn('forbidden-session-implementation',rejected.stderr)
if __name__=='__main__':unittest.main()
