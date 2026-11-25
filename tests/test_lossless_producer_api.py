"""Producer/control clients do not import the SIF/IRX session implementation."""
from pathlib import Path
import shutil,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]
class ProducerApi(unittest.TestCase):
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
