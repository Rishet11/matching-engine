#!/usr/bin/env python3
"""Write machine / toolchain details next to the benchmark results (results/system.json)."""
import json
import os
import platform
import re
import subprocess
import sys


def sh(cmd):
    try:
        return subprocess.run(cmd, shell=True, capture_output=True, text=True, timeout=20).stdout.strip()
    except Exception:
        return ""


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "results", "system.json")
    build = sys.argv[2] if len(sys.argv) > 2 else os.path.join(root, "build")
    lscpu = {}
    for line in sh("lscpu").splitlines():
        if ":" in line:
            k, v = line.split(":", 1)
            lscpu[k.strip()] = v.strip()
    flags = lscpu.get("Flags", "").split()
    cache = {}
    cc = {}
    cmakecache = os.path.join(build, "CMakeCache.txt")
    if os.path.exists(cmakecache):
        for line in open(cmakecache):
            m = re.match(r"(CMAKE_BUILD_TYPE|CMAKE_CXX_FLAGS|CMAKE_CXX_FLAGS_RELEASE|CMAKE_CXX_COMPILER|ME_NATIVE|CMAKE_COMMAND):\w+=(.*)", line.strip().replace("CMAKE_COMMAND:INTERNAL", "CMAKE_COMMAND:X"))
            if m:
                cc[m.group(1)] = m.group(2)
    mem = re.search(r"MemTotal:\s+(\d+) kB", open("/proc/meminfo").read())
    info = {
        "label": "AMD EPYC 7003 cloud VM (8 vCPU, KVM)",
        "cpu_model": lscpu.get("Model name"),
        "vcpus": lscpu.get("CPU(s)"),
        "threads_per_core": lscpu.get("Thread(s) per core"),
        "cores_per_socket": lscpu.get("Core(s) per socket"),
        "hypervisor": lscpu.get("Hypervisor vendor"),
        "l1d": lscpu.get("L1d cache"),
        "l2": lscpu.get("L2 cache"),
        "l3": lscpu.get("L3 cache"),
        "cpu_flags_of_interest": [f for f in ("constant_tsc", "nonstop_tsc", "tsc_known_freq", "avx2", "bmi2", "rdtscp", "popcnt") if f in flags],
        "memory_gb": round(int(mem.group(1)) / 1024 / 1024, 1) if mem else None,
        "kernel": platform.release(),
        "os": sh("lsb_release -ds") or platform.platform(),
        "compiler": sh("g++ --version | head -1"),
        "cmake": sh("%s --version | head -1" % cc.get("CMAKE_COMMAND", "cmake")),
        "build_type": cc.get("CMAKE_BUILD_TYPE"),
        "cxx_flags_release": cc.get("CMAKE_CXX_FLAGS_RELEASE"),
        "march_native": cc.get("ME_NATIVE"),
        "extra_flags": "-march=native -Wall -Wextra ...; Release = -O3 -DNDEBUG",
        "transparent_hugepage": sh("cat /sys/kernel/mm/transparent_hugepage/enabled"),
        "clocksource": sh("cat /sys/devices/system/clocksource/clocksource0/current_clocksource"),
        "date_utc": sh("date -u +%FT%TZ"),
        "git_commit": sh("git -C %s rev-parse --short HEAD" % os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
    }
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    with open(out, "w") as f:
        json.dump(info, f, indent=2)
    print(json.dumps(info, indent=2))


if __name__ == "__main__":
    main()
