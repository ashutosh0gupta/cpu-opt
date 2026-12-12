"""Build a fake /sys + /proc tree to test "cpu-opt topo" on machines you do not have.

  python3 tests/fakesys.py /tmp/fake-epyc epyc     # 2 x EPYC 7763, 8 CCDs per socket, SMT, NPS4
  python3 tests/fakesys.py /tmp/fake-hybrid hybrid # Core i9-13900K: P-cores + E-core clusters
  python3 tests/fakesys.py /tmp/fake-snc snc       # Xeon with SNC2: L3 spans 2 NUMA nodes
  python3 tests/fakesys.py /tmp/fake-cat cat       # 2 x 10 cores like the E5-2660 v2, but with L3 CAT
                                                   # and a resctrl folder (for --l3-slices); CPUs 0-19
                                                   # exist here too, so sweeps run on the real cores
  python3 tests/fakesys.py /tmp/fake-cs cat-sliced # the same, with L3 slices that root gave to cores:
                                                   # slice0-4, each 4 of 20 ways for 2 cores per socket
  CPU_OPT_SYSROOT=/tmp/fake-epyc ./cpu-opt topo
"""
import os, sys

def w(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, "w").write(str(text) + "\n")

def fmt(cpus):
    cpus = sorted(cpus); out = []; i = 0
    while i < len(cpus):
        j = i
        while j + 1 < len(cpus) and cpus[j + 1] == cpus[j] + 1: j += 1
        out.append(str(cpus[i]) if i == j else f"{cpus[i]}-{cpus[j]}"); i = j + 1
    return ",".join(out)

def build(root, model, vendor, cpus, caches, nodes, node_mem_kb, devices, types=None, flags=""):
    """cpus: {cpu: (pkg, core_id)}; caches: list of (level, type, size, fn cpu->shared set);
    nodes: {node: set}; devices: list of (bdf, class, vendor, root_bus, numa, name)"""
    base = f"{root}/sys/devices/system/cpu"
    w(f"{base}/online", fmt(cpus))
    # cache ids, numbered per level in order of each cache's first CPU, as Linux does
    ids = [sorted({min(fn(c)) for c in cpus}) for (_, _, _, fn) in caches]
    for c, (pkg, core) in cpus.items():
        t = f"{base}/cpu{c}/topology"
        w(f"{t}/physical_package_id", pkg); w(f"{t}/core_id", core); w(f"{t}/die_id", 0)
        for i, (lvl, typ, size, fn) in enumerate(caches):
            d = f"{base}/cpu{c}/cache/index{i}"
            w(f"{d}/level", lvl); w(f"{d}/type", typ); w(f"{d}/size", size); w(f"{d}/shared_cpu_list", fmt(fn(c)))
            w(f"{d}/id", ids[i].index(min(fn(c))))
        f = f"{base}/cpu{c}/cpufreq"
        w(f"{f}/cpuinfo_min_freq", 1500000); w(f"{f}/cpuinfo_max_freq", 3700000)
        w(f"{f}/scaling_governor", "performance"); w(f"{f}/scaling_driver", "acpi-cpufreq")
    w(f"{base}/cpufreq/boost", 1)
    for n, ncpus in nodes.items():
        d = f"{root}/sys/devices/system/node/node{n}"
        w(f"{d}/cpulist", fmt(ncpus))
        w(f"{d}/meminfo", f"Node {n} MemTotal:       {node_mem_kb} kB\nNode {n} MemFree:        {node_mem_kb // 2} kB")
        dist = [10 if m == n else (12 if cpus[min(nodes[m])][0] == cpus[min(ncpus)][0] else 32) for m in sorted(nodes)]
        w(f"{d}/distance", " ".join(map(str, dist)))
    w(f"{root}/proc/cpuinfo", f"processor\t: 0\nvendor_id\t: {vendor}\nmodel name\t: {model}\nflags\t\t: fpu sse2 {flags}\n")
    w(f"{root}/proc/meminfo", f"MemTotal:       {node_mem_kb * len(nodes)} kB")
    if types:
        for pmu, kind in (("cpu_core", "P"), ("cpu_atom", "E")):
            w(f"{root}/sys/devices/{pmu}/cpus", fmt([c for c, k in types.items() if k == kind]))
    os.makedirs(f"{root}/sys/bus/pci/devices", exist_ok=True)
    for bdf, cls, ven, bus, numa, name in devices:
        real = f"{root}/sys/devices/pci0000:{bus:02x}/0000:{bus:02x}:01.0/{bdf}"
        w(f"{real}/class", cls); w(f"{real}/vendor", ven); w(f"{real}/device", "0x1234")
        w(f"{real}/numa_node", numa)
        w(f"{real}/local_cpulist", fmt(nodes[numa]) if numa >= 0 else fmt(cpus))
        w(f"{real}/current_link_speed", "16.0 GT/s PCIe"); w(f"{real}/current_link_width", 16)
        w(f"{real}/max_link_speed", "16.0 GT/s PCIe"); w(f"{real}/max_link_width", 16)
        if cls.startswith("0x02"): os.makedirs(f"{real}/net/{name}", exist_ok=True)
        if cls.startswith("0x0108"): os.makedirs(f"{real}/nvme/{name}", exist_ok=True)
        os.symlink(real, f"{root}/sys/bus/pci/devices/{bdf}")

root, kind = sys.argv[1], sys.argv[2]
if kind == "epyc":      # 2 x 64 cores, SMT2, 8 CCDs of 8 cores per socket, NPS4
    cpus = {}
    for s in range(2):
        for k in range(64):
            cpus[s * 64 + k] = (s, k); cpus[128 + s * 64 + k] = (s, k)
    sib = lambda c: {c % 128, c % 128 + 128}
    ccd = lambda c: {x for b in range((c % 128) // 8 * 8, (c % 128) // 8 * 8 + 8) for x in (b, b + 128)}
    nodes = {n: {x for b in range(n * 16, n * 16 + 16) for x in (b, b + 128)} for n in range(8)}
    build(root, "AMD EPYC 7763 64-Core Processor", "AuthenticAMD", cpus,
          [(1, "Data", "32K", sib), (1, "Instruction", "32K", sib), (2, "Unified", "512K", sib), (3, "Unified", "32768K", ccd)],
          nodes, 64 * 1024 * 1024,
          [("0000:41:00.0", "0x030200", "0x10de", 0x40, 1, "gpu"), ("0000:c1:00.0", "0x030200", "0x10de", 0xc0, 5, "gpu"),
           ("0000:21:00.0", "0x020000", "0x15b3", 0x20, 0, "ens1f0"), ("0000:e1:00.0", "0x010802", "0x144d", 0xe0, 7, "nvme0")])
elif kind == "hybrid":  # 8 P-cores with HT (0-15), 16 E-cores in 4 clusters of 4 sharing L2 (16-31)
    cpus = {c: (0, c // 2 * 4) for c in range(16)}
    cpus.update({c: (0, 32 + (c - 16)) for c in range(16, 32)})
    sib = lambda c: {c - c % 2, c - c % 2 + 1} if c < 16 else {c}
    l2 = lambda c: sib(c) if c < 16 else set(range(16 + (c - 16) // 4 * 4, 16 + (c - 16) // 4 * 4 + 4))
    types = {c: "P" if c < 16 else "E" for c in range(32)}
    build(root, "13th Gen Intel(R) Core(TM) i9-13900K", "GenuineIntel", cpus,
          [(1, "Data", "48K", sib), (1, "Instruction", "32K", sib), (2, "Unified", "2048K", l2), (3, "Unified", "36864K", lambda c: set(range(32)))],
          {0: set(range(32))}, 64 * 1024 * 1024,
          [("0000:01:00.0", "0x030000", "0x10de", 0x00, -1, "gpu")], types)
elif kind == "snc":     # 1 socket, 8 cores, SNC2: 2 NUMA nodes, L3 spans the whole socket
    cpus = {c: (0, c) for c in range(8)}
    one = lambda c: {c}
    build(root, "Intel(R) Xeon(R) Platinum 8480+", "GenuineIntel", cpus,
          [(1, "Data", "48K", one), (2, "Unified", "2048K", one), (3, "Unified", "107520K", lambda c: set(range(8)))],
          {0: set(range(4)), 1: set(range(4, 8))}, 32 * 1024 * 1024, [])
elif kind in ("cat", "cat-sliced"):     # like the 2 x E5-2660 v2 (CPUs 0-19, one 25 MB L3 per socket) but with L3 CAT
    cpus = {c: (c // 10, c % 10) for c in range(20)}
    one = lambda c: {c}
    sock = lambda c: set(range(c // 10 * 10, c // 10 * 10 + 10))
    build(root, "Intel(R) Xeon(R) CPU E5-2660 v2 @ 2.20GHz (simulated with CAT)", "GenuineIntel", cpus,
          [(1, "Data", "32K", one), (1, "Instruction", "32K", one), (2, "Unified", "256K", one), (3, "Unified", "25600K", sock)],
          {0: set(range(20))}, 64 * 1024 * 1024, [], flags="cat_l3 rdt_a")
    r = f"{root}/sys/fs/resctrl"
    w(f"{r}/info/L3/cbm_mask", "fffff"); w(f"{r}/info/L3/min_cbm_bits", 1); w(f"{r}/info/L3/num_closids", 16)
    w(f"{r}/info/last_cmd_status", "ok"); w(f"{r}/schemata", "L3:0=fffff;1=fffff"); w(f"{r}/tasks", "")
    if kind == "cat-sliced":                    # what an admin would set up, see README "Slices set by root"
        for j in range(5):
            m = format(0xf << (4 * j), "x")
            w(f"{r}/slice{j}/schemata", f"L3:0={m};1={m}")
            w(f"{r}/slice{j}/cpus_list", fmt({2 * j, 2 * j + 1, 10 + 2 * j, 11 + 2 * j}))
            w(f"{r}/slice{j}/tasks", "")
