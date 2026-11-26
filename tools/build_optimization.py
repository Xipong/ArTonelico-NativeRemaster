"""Compiler optimization inputs shared by both ordinary Windows build routes.

Profiles are compiler inputs, not an untracked file behind a fixed flag. Keep
their bytes in the workspace identity, publish their digest, and compile from a
content-addressed snapshot so changing a profile at the same path rebuilds code.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import hashlib
from pathlib import Path
import shutil
import tempfile


FORMAT = 'at1-build-optimization-v1'


def digest(path: Path) -> str:
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def add_arguments(parser: argparse.ArgumentParser) -> None:
    parser.add_argument('--lto', choices=('off', 'thin'), default='off',
                        help='link-time optimization for player/native/game code (default: off)')
    pgo = parser.add_mutually_exclusive_group()
    pgo.add_argument('--pgo-generate', type=Path, metavar='DIRECTORY',
                     help='instrument the ordinary player; write LLVM profiles to this persistent directory')
    pgo.add_argument('--pgo-use', type=Path, metavar='FILE.profdata',
                     help='optimize with merged LLVM instrumentation data; bind the exact profile bytes')


@dataclass(frozen=True)
class Optimization:
    lto: str = 'off'
    generate: Path | None = None
    profile: Path | None = None
    profile_sha256: str | None = None

    @classmethod
    def from_arguments(cls, args: argparse.Namespace) -> 'Optimization':
        lto = getattr(args, 'lto', 'off')
        generate = getattr(args, 'pgo_generate', None)
        profile = getattr(args, 'pgo_use', None)
        if lto not in ('off', 'thin'):
            raise ValueError('LTO must be off or thin')
        if generate is not None and profile is not None:
            raise ValueError('PGO generation and use are mutually exclusive')
        if generate is not None:
            generate = Path(generate).resolve()
            if generate.exists() and not generate.is_dir():
                raise ValueError('PGO output must be a directory')
        if profile is not None:
            profile = Path(profile).resolve(strict=True)
            if not profile.is_file() or profile.stat().st_size == 0:
                raise ValueError('PGO use requires a nonempty merged LLVM profile file')
        return cls(lto, generate, profile, digest(profile) if profile else None)

    def identity(self) -> dict:
        result = {'format': FORMAT, 'lto': self.lto, 'pgo': 'off'}
        if self.generate is not None:
            result.update(pgo='generate', output=str(self.generate), counter_update='atomic')
        elif self.profile is not None:
            result.update(pgo='use', profile_sha256=self.profile_sha256)
        return result

    def receipt(self) -> dict:
        result = {'identity': self.identity()}
        if self.profile is not None:
            result['profile_input'] = str(self.profile)
        return result

    def cache_identity(self) -> dict:
        # Preserve the existing ordinary-build workspace. Its command flags are
        # unchanged; opt-in configurations get distinct retained object graphs.
        return {} if self.identity() == Optimization().identity() else {'optimization': self.identity()}

    def verify(self, snapshot: Path | None = None) -> None:
        if self.profile is not None:
            if digest(self.profile) != self.profile_sha256:
                raise ValueError('PGO profile changed during the build')
            if snapshot is not None and digest(snapshot) != self.profile_sha256:
                raise ValueError('PGO compile snapshot changed during the build')

    def stage_profile(self, directory: Path) -> Path | None:
        if self.profile is None:
            return None
        self.verify()
        directory = Path(directory)
        directory.mkdir(parents=True, exist_ok=True)
        target = directory / (self.profile_sha256 + '.profdata')
        if target.is_file() and not target.is_symlink() and digest(target) == self.profile_sha256:
            return target
        # Never expose half-written compiler input, including when two caller
        # processes prepare the same immutable profile concurrently.
        with tempfile.NamedTemporaryFile(prefix='.pgo-', dir=directory, delete=False) as stream:
            temporary = Path(stream.name)
            try:
                with self.profile.open('rb') as original:
                    shutil.copyfileobj(original, stream)
            except BaseException:
                stream.close()
                temporary.unlink(missing_ok=True)
                raise
        try:
            if digest(temporary) != self.profile_sha256:
                raise ValueError('PGO profile changed while staging compiler input')
            temporary.replace(target)
        finally:
            temporary.unlink(missing_ok=True)
        return target

    def cmake_options(self, snapshot: Path | None = None, path_string=str) -> list[str]:
        if self.profile is not None and snapshot is None:
            raise ValueError('PGO use requires its staged profile')
        # Clear every option explicitly: a retained CMake graph must not keep
        # instrumentation after the caller switches back to an ordinary build.
        return [
            '-DAT1_LTO=' + self.lto,
            '-DAT1_PGO_GENERATE=' + (path_string(self.generate) if self.generate else ''),
            '-DAT1_PGO_USE=' + (path_string(snapshot) if snapshot else ''),
            '-DAT1_PGO_SHA256=' + (self.profile_sha256 or ''),
        ]
