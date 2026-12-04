"""Relocated Windows fixture helpers use supplied toolchains and fail explicitly."""
import importlib.util
from pathlib import Path
import shutil
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


@pytest.fixture
def relocated(tmp_path, monkeypatch):
    monkeypatch.setattr(sys, 'path', sys.path.copy())
    project = tmp_path / 'relocated checkout'
    for name in ('tools/windows_toolchain.py', 'tests/vulkan_test_support.py'):
        destination = project / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / name, destination)
    for key in ('AT1_WORKSPACE', 'AT1_SDK_ROOT', 'AT1_WINDOWS_CXX', 'AT1_VULKAN_ROOT', 'AT1_WINDOWS_POWERSHELL'):
        monkeypatch.delenv(key, raising=False)
    monkeypatch.setenv('PATH', '')
    return project


def fixture_tools(project, monkeypatch):
    compiler = load('windows_toolchain', project / 'tools/windows_toolchain.py')
    monkeypatch.setitem(sys.modules, 'windows_toolchain', compiler)
    fixture = load('vulkan_fixture', project / 'tests/vulkan_test_support.py')
    return compiler, fixture


def test_relocated_helpers_import_without_windows_sdk(relocated, monkeypatch):
    compiler, fixture = fixture_tools(relocated, monkeypatch)
    assert compiler.SDK_ROOT == relocated / 'toolchains'
    assert compiler.DEFAULT_CXX.is_relative_to(relocated)
    assert fixture.VULKAN.is_relative_to(relocated)
    assert fixture.R == relocated / 'upstream/runtime/runtime'
    with pytest.raises(RuntimeError, match='AT1_WINDOWS_CXX or AT1_SDK_ROOT'):
        fixture.require_windows_fixture()


def test_explicit_sdk_compiler_vulkan_and_powershell_are_used(relocated, tmp_path, monkeypatch):
    sdk = tmp_path / 'shared sdk'
    cxx = tmp_path / 'compiler path' / 'clang++.exe'
    shell = tmp_path / 'shell path' / 'powershell.exe'
    vulkan = tmp_path / 'vulkan sdk'
    for path in (cxx, shell, vulkan / 'include/at1/vulkan.h', vulkan / 'lib/at1_vulkan.dll', vulkan / 'lib/libat1_vulkan.dll.a'):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b'prerequisite fixture')
    for key, path in (('AT1_SDK_ROOT', sdk), ('AT1_WINDOWS_CXX', cxx), ('AT1_VULKAN_ROOT', vulkan), ('AT1_WINDOWS_POWERSHELL', shell)):
        monkeypatch.setenv(key, str(path))
    compiler, fixture = fixture_tools(relocated, monkeypatch)
    assert compiler.SDK_ROOT == sdk
    assert fixture.COMPILER == cxx
    assert fixture.VULKAN == vulkan
    assert fixture.require_windows_fixture() == str(shell)
    (vulkan / 'lib/at1_vulkan.dll').unlink()
    with pytest.raises(RuntimeError, match='Windows Vulkan fixture SDK is missing lib/at1_vulkan.dll'):
        fixture.require_windows_fixture()


def test_workspace_and_path_discovery_need_no_personal_directory(relocated, tmp_path, monkeypatch):
    workspace = tmp_path / 'shared workspace'
    commands = tmp_path / 'commands'
    commands.mkdir()
    for name in ('clang++.exe', 'powershell.exe'):
        path = commands / name
        path.write_text('#!/bin/sh\nexit 0\n')
        path.chmod(0o755)
    monkeypatch.setenv('AT1_WORKSPACE', str(workspace))
    monkeypatch.setenv('PATH', str(commands))
    compiler, _ = fixture_tools(relocated, monkeypatch)
    assert compiler.SDK_ROOT == workspace / 'toolchains'
    assert compiler.require_compiler() == commands / 'clang++.exe'
    assert compiler.powershell_command() == str(commands / 'powershell.exe')
    (commands / 'powershell.exe').unlink()
    with pytest.raises(RuntimeError, match='AT1_WINDOWS_POWERSHELL'):
        compiler.powershell_command()
