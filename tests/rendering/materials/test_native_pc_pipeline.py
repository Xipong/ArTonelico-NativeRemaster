"""Run the production PSO cache/builder with a recording HAL boundary."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tests"))
from cpp_source import scope


def test_native_pc_pipeline_identity(tmp_path):
    gpu = ROOT / "upstream/runtime/runtime/src/render/gpu"
    source = (gpu / "hwdraw.cpp").read_text()
    production = "\n".join(scope(source, name)+";" for name in (
        "struct RasterProgramKey", "struct RasterProgramSource", "struct RasterProgram {"))
    production += "\nstd::vector<RasterProgram> raster_programs;\nusing RasterParameters=std::array<std::uint32_t,AT1_HAL_RASTER_PARAMETER_WORDS>;\n"
    production += "\n".join(scope(source, name) for name in (
        "At1HalRenderPipeline raster_material(", "void compile_raster_programs(", "At1HalBlendFactor pc_factor(",
        "std::uint64_t pc_pipeline_key(", "At1HalRenderPipeline pc_pipeline_for(",
        "static void prepare_native_scene_pipelines("))
    (tmp_path / "native_pc_pipeline_production.inc").write_text(production)
    binary = tmp_path / "native-pc-pipeline"
    command = [*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O2",
               "-pthread", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
               "-I" + str(gpu), "-I" + str(ROOT / "native/hal/include"),
               "-I" + str(tmp_path),
               str(Path(__file__).with_name("native_pc_pipeline_cpu.cpp")), "-o", str(binary)]
    subprocess.run(command, check=True, timeout=60)
    result = subprocess.run([binary], text=True, capture_output=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "PASS native material pipeline identity" in result.stdout
