from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import hashlib
import json
import os
import pathlib
import subprocess
import time
from typing import Dict, List, Set, Tuple


@dataclass(frozen=True)
class ModuleUnit:
    name: str
    header_path: pathlib.Path
    source_path: pathlib.Path
    deps: Tuple[str, ...]


@dataclass
class BuildStats:
    total_modules: int
    cache_hits: int
    cache_misses: int
    compile_ms: float
    link_ms: float
    total_ms: float
    bin_path: pathlib.Path
    bin_bytes: int
    cache_bytes_after: int
    evictions: int


def sha256_bytes(parts: List[bytes]) -> str:
    h = hashlib.sha256()
    for p in parts:
        h.update(len(p).to_bytes(8, "little"))
        h.update(p)
    return h.hexdigest()


class GlobalBuildCache:
    def __init__(self, cache_dir: pathlib.Path, max_bytes: int = 128 * 1024 * 1024):
        self.cache_dir = cache_dir
        self.obj_dir = cache_dir / "objects"
        self.bin_dir = cache_dir / "bins"
        self.meta_path = cache_dir / "lru.json"
        self.max_bytes = max_bytes
        self.obj_dir.mkdir(parents=True, exist_ok=True)
        self.bin_dir.mkdir(parents=True, exist_ok=True)
        self.meta: Dict[str, Dict[str, int]] = self._load_meta()
        self.clock = max((v["tick"] for v in self.meta.values()), default=0)

    def _load_meta(self) -> Dict[str, Dict[str, int]]:
        if self.meta_path.is_file():
            return json.loads(self.meta_path.read_text())
        return {}

    def _save_meta(self) -> None:
        tmp = self.meta_path.with_suffix(".tmp")
        tmp.write_text(json.dumps(self.meta))
        tmp.replace(self.meta_path)

    def _touch(self, rel_key: str, size: int) -> None:
        self.clock += 1
        self.meta[rel_key] = {"tick": self.clock, "size": size}

    def total_bytes(self) -> int:
        return sum(v["size"] for v in self.meta.values())

    def enforce_cap(self, pinned: Set[str]) -> int:
        evictions = 0
        while self.total_bytes() > self.max_bytes:
            candidates = [(v["tick"], k) for k, v in self.meta.items() if k not in pinned]
            if not candidates:
                break
            candidates.sort()
            _, victim = candidates[0]
            p = self.cache_dir / victim
            if p.exists():
                p.unlink()
            del self.meta[victim]
            evictions += 1
        self._save_meta()
        return evictions

    def build_c_project(
        self,
        modules: List[ModuleUnit],
        include_dir: pathlib.Path,
        opt_flag: str = "-O0",
        extra_flags: Tuple[str, ...] = (),
        compiler: str = "clang",
        workers: int = 8,
    ) -> BuildStats:
        t0 = time.perf_counter()
        iface_hashes: Dict[str, bytes] = {}
        for m in modules:
            iface_hashes[m.name] = sha256_bytes([m.header_path.read_bytes()]).encode()

        obj_keys: Dict[str, Tuple[str, pathlib.Path, ModuleUnit]] = {}
        misses: List[Tuple[str, pathlib.Path, ModuleUnit]] = []
        pinned: Set[str] = set()
        hits = 0
        flag_bytes = [f.encode() for f in extra_flags]

        for m in modules:
            dep_sig = [f"{d}:".encode() + iface_hashes[d] for d in sorted(m.deps)]
            key = sha256_bytes(
                [compiler.encode(), opt_flag.encode()]
                + flag_bytes
                + [m.header_path.read_bytes(), m.source_path.read_bytes()]
                + dep_sig
            )
            obj_path = self.obj_dir / f"{key}.o"
            rel = f"objects/{key}.o"
            pinned.add(rel)
            obj_keys[m.name] = (rel, obj_path, m)
            if obj_path.is_file():
                hits += 1
                self._touch(rel, obj_path.stat().st_size)
            else:
                misses.append((rel, obj_path, m))

        def compile_one(item: Tuple[str, pathlib.Path, ModuleUnit]) -> Tuple[str, int]:
            rel, out_obj, mod = item
            tmp_obj = out_obj.with_suffix(f".{os.getpid()}.tmp.o")
            cmd = [
                compiler,
                "-std=c17",
                opt_flag,
                *extra_flags,
                "-c",
                "-I",
                str(include_dir),
                str(mod.source_path),
                "-o",
                str(tmp_obj),
            ]
            res = subprocess.run(cmd, text=True, capture_output=True)
            if res.returncode != 0:
                raise RuntimeError(f"compile failed for {mod.name}: {res.stderr}")
            tmp_obj.replace(out_obj)
            return rel, out_obj.stat().st_size

        t_comp0 = time.perf_counter()
        if misses:
            if len(misses) == 1 or workers <= 1:
                for item in misses:
                    rel, sz = compile_one(item)
                    self._touch(rel, sz)
            else:
                with ThreadPoolExecutor(max_workers=min(workers, len(misses))) as pool:
                    for rel, sz in pool.map(compile_one, misses):
                        self._touch(rel, sz)
        t_comp1 = time.perf_counter()

        ordered_objs = [obj_keys[m.name][1] for m in modules]
        bin_key = sha256_bytes([compiler.encode(), opt_flag.encode()] + flag_bytes + [p.name.encode() for p in ordered_objs])
        bin_path = self.bin_dir / bin_key
        bin_rel = f"bins/{bin_key}"
        pinned.add(bin_rel)

        t_link0 = time.perf_counter()
        if not bin_path.is_file():
            tmp_bin = bin_path.with_suffix(f".{os.getpid()}.tmp")
            cmd = [compiler, opt_flag, *extra_flags] + [str(o) for o in ordered_objs] + ["-o", str(tmp_bin)]
            res = subprocess.run(cmd, text=True, capture_output=True)
            if res.returncode != 0:
                raise RuntimeError(f"link failed: {res.stderr}")
            tmp_bin.replace(bin_path)
        bin_size = bin_path.stat().st_size
        self._touch(bin_rel, bin_size)
        t_link1 = time.perf_counter()

        evictions = self.enforce_cap(pinned)
        t1 = time.perf_counter()

        return BuildStats(
            total_modules=len(modules),
            cache_hits=hits,
            cache_misses=len(misses),
            compile_ms=(t_comp1 - t_comp0) * 1000.0,
            link_ms=(t_link1 - t_link0) * 1000.0,
            total_ms=(t1 - t0) * 1000.0,
            bin_path=bin_path,
            bin_bytes=bin_size,
            cache_bytes_after=self.total_bytes(),
            evictions=evictions,
        )
