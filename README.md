# cpu-opt

Finds out **why** a program slows down when you run many copies of it at once, and runs your jobs
pinned to cores in the placement that gives the most throughput. No root needed, no dependencies
(Python 3.8+).

```bash
./cpu-opt topo                                   # draw the system: sockets, caches, cores, memory, devices
./cpu-opt topo --bandwidth                       # ...and measure memory bandwidth per socket
./cpu-opt sweep -- ./myjob input.dat             # measure and explain
./cpu-opt run --jobs jobs.txt --from cpu-opt-results/<timestamp>   # run a job list as recommended
```

## Seeing the system: `topo`

`topo` draws the machine as a tree, from sockets down to cores, with memory, caches, clocks and the
devices attached to each part. On this machine:

```
2 × Intel(R) Xeon(R) CPU E5-2660 v2 @ 2.20GHz
  Cores    20 physical, 20 hardware threads (SMT off)
  Clock    1.2–3.0 GHz · base 2.20 GHz · governor ondemand (intel_cpufreq) · turbo on
  Memory   62.8 GB · 1 NUMA node for 2 sockets: memory is interleaved across sockets, ...
  Caches   L1d 32 KB per core · L1i 32 KB per core · L2 256 KB per core · L3 25 MB per socket

Machine  20 cores · CPUs 0-19
├─ Socket 0 · L3 25 MB  10 cores · CPUs 0-9
│  ◇ NIC eno1*: I350 Gigabit Network Connection · PCI 01:00.0
│  [ 0] [ 1] [ 2] [ 3] [ 4] [ 5] [ 6] [ 7] [ 8] [ 9]
└─ Socket 1 · L3 25 MB  10 cores · CPUs 10-19
   ◆ GPU 0*: Tesla K40m · 11 GB · PCI 82:00.0
     PCIe Gen1 x8 (max Gen3 x16) — narrower than possible: ...
   [10] [11] [12] [13] [14] [15] [16] [17] [18] [19]
```

Levels, from largest to smallest; a level is drawn only where it splits the CPUs, and levels covering
the same CPUs are merged into one line (here socket = L3):

| level | shown as | example |
|---|---|---|
| socket | `Socket N` | every multi-socket server |
| NUMA node | `NUMA node N · memory (free)` | AMD NPS2/NPS4, Intel SNC, multi-socket with interleaving off |
| die | `Die N` | CPUs that report several dies per package |
| L3 group | `L3 group N (CCX) · size` | AMD CCX/CCD: 8 cores (Zen 3+) or 4 (Zen 2) sharing an L3 |
| L2 cluster | `L2 cluster N · size` | Intel E-core clusters: 4 cores sharing an L2 |
| core | `[cpu|sibling]` cells | one cell per physical core, its hardware threads joined by `|` |

Below the tree: the NUMA distance matrix (more than one node), GPU-to-GPU links (several NVIDIA GPUs),
memory slots (run `sudo cpu-opt topo`: uses dmidecode), whether hardware counters are usable, and the
CPUs that `sweep`/`run` would pick. `cpu-opt topo --json` prints the same as JSON.

### Memory bandwidth

`cpu-opt topo --bandwidth` measures memory bandwidth for each socket in a few seconds. On each socket it runs one
core alone and then all cores at once, and finally it runs every socket together. Each core repeatedly copies a
block much larger than the L3 cache, and the GB/s figures count bytes read plus bytes written. On this machine:

```
Memory bandwidth  (measured: each core copies 100 MB blocks; GB/s counts bytes read + written)
                 1 core   all cores   per core
  socket 0          6.1        23.0        2.3   (10 cores)
  socket 1          2.9        15.7        1.6   (10 cores)
  all sockets         -        19.5        1.0   (20 cores)
  note: socket 1 gets 32% less bandwidth than socket 0: memory-bound jobs run slower there. ...
```

The expected peak is the number of memory channels in use × the memory speed (MT/s) × 8 bytes. It needs the list
of memory slots, which only root can read (`sudo cpu-opt topo`). When the slot names show the channel
(`P1-DIMMA1`, `P0_Node0_Channel0_Dimm0`), topo prints the peak under "Memory slots" and adds an "expected peak"
column to the table, for example `socket 1  expected peak 25.6 GB/s: 2 of 4 channels used × 1600 MT/s × 8 bytes`.
A copy loop stays well below the peak. Compare sockets with each other rather than with the peak. Measure on an
idle machine, because other programs lower the numbers.

Devices (GPUs, NICs, InfiniBand, NVMe, RAID) appear in the group they are attached to. The socket comes
from the firmware's NUMA information when there is any. Without it (one NUMA node, as on this machine),
it is inferred from the PCI root bus number, marked `*`: multi-socket servers split bus numbers evenly
between sockets (with 2 sockets, 0x00-0x7f is socket 0 and 0x80-0xff socket 1). GPU numbers are
nvidia-smi's (CUDA) indices.

To see how other machines are drawn, build a simulated one:

```bash
python3 tests/fakesys.py /tmp/fake-epyc epyc      # also: hybrid, snc
CPU_OPT_SYSROOT=/tmp/fake-epyc ./cpu-opt topo
```

## How it works

`sweep` runs your command alone, then 2, 4, … N copies at once, in two placements:

* **packed**: fill one socket (L3 cache) before using the next;
* **spread**: alternate between sockets, and within a socket between L3 groups (CCX/CCD), so copies
  share an L3 and a memory link as little as possible;
* **os** (optional, `--layouts packed,spread,os`): no pinning, Linux decides.

Every copy is pinned to its own core(s). For each run it records wall time, CPU time, context switches,
I/O wait, memory pressure, swapping, thread counts and the actual clock frequency. It then splits each
slowdown into three factors that multiply up to the total:

| factor | meaning | how it is measured |
|---|---|---|
| **clock** | cores run at a lower frequency (turbo drops as more cores are busy) | frequency of the busy cores |
| **cache/mem** | each copy needs more CPU cycles for the same work: competing for L3 cache, memory bandwidth or the inter-socket link | what remains; confirmed by IPC and LLC misses when hardware counters are available |
| **waiting** | time not spent running: I/O, locks, swapping, more threads than cores | wall time ÷ CPU time, plus iowait, context switches, pressure stall info |

When the copies fill every core, packed and spread give out the same groups of cores, so that run is done
once: the plan says `skipped: spread at 20 copies — same cores as packed`, and the report shows the row
as `= packed (same cores, not rerun)`.

Comparing packed and spread then shows **where** the cache/memory contention is:

* spread faster → contention inside one socket/L3 → spread copies out;
* both equally slow → machine-wide memory bandwidth → only running fewer copies helps.

Finally it prints the throughput curve (jobs per minute against the number of copies) and recommends
how many copies to run and how. Often that is fewer than the number of cores.

## Examples (this machine: 2 × Xeon E5-2660 v2, 10 cores and 25 MB L3 per socket)

`examples/` has three test programs (`make -C examples`), one for each kind of contention:

| program | result |
|---|---|
| `compute` (registers only) | 20 copies: 1.08× slower, entirely **clock** (2.8 → 2.6 GHz). No contention; use all cores. |
| `membw` (streams 480 MB) | 20 copies: 9× slower, **cache/mem**, same in both layouts → machine-wide memory bandwidth. 4 copies already give 89% of the maximum throughput. |
| `ompmix` (OpenMP: serial + compute + memory) | see "Multi-threaded jobs" below |
| `cachechase` (4 MB working set) | packed 10 copies: 4× slower, spread: 1.45×. Contention in the **L3**: 10 spread copies give **2× the throughput of 20 copies**. |

## Multi-threaded jobs

Give each copy several cores with `--cores-per-job K`. Each copy gets K cores inside one L3 group
(socket/CCX), and `OMP_NUM_THREADS`, `OPENBLAS_NUM_THREADS`, `MKL_NUM_THREADS` … are set to K, so
OpenMP/BLAS programs start K threads. A program with its own thread option gets the number through
`{k}`, e.g. `cpu-opt sweep --cores-per-job 1,2,4 -- ./sim --threads {k}`.

Give a list to find the best split of the machine, e.g. many small copies or a few big ones:

```bash
./cpu-opt sweep --cores-per-job 1,2,4,10 -- ./examples/ompmix
```

For each job size it runs one copy alone and then as many copies as fit, and adds a comparison:

```
JOB SIZES COMPARED
  One copy alone (how well the program uses more threads):
    cores   wall s  speedup efficiency busy cores  threads
        1     6.90    1.00×       100%        1.0        1
        2     4.02    1.72×        86%        1.9        2
        4     2.69    2.57×        64%        3.4        4
       10     1.81    3.81×        38%        7.4       10
  Best throughput for each job size (all copies running together):
      1 core × 20 copies  packed       92.3 jobs/min   100%  ##############################
     2 cores × 10 copies  packed       88.3 jobs/min    96%  #############################
     4 cores × 5 copies   spread       83.1 jobs/min    90%  ###########################
    10 cores × 2 copies   spread       61.8 jobs/min    67%  ####################
```

`ompmix` has a serial part, so one copy gains little from 10 threads; many small copies give the
most throughput, while bigger copies give each result sooner. The recommendation lists job sizes within
10% of the best together with how long each job then takes.

Each section also checks the threads: how many of its cores one copy keeps busy, and how many threads
it starts. It warns when a copy hardly uses more than one core (single-threaded, or ignores
`OMP_NUM_THREADS`), or starts many more threads than it has cores. Copies whose cores have to span two
L3 groups (e.g. 5 × 4 cores on two 10-core sockets) are marked `split`.

## Sweep options

```
--counts 1,2,4,8-10    numbers of copies (default 1, powers of 2, cores per L3, all cores)
--layouts packed,spread,os
--cores-per-job K      CPUs per copy (for multi-threaded programs); also sets OMP_NUM_THREADS,
                       OPENBLAS_NUM_THREADS, MKL_NUM_THREADS ... to K (--no-thread-env to keep yours).
                       A list (1,2,4,10) compares job sizes.
--socket S             use only socket S's CPUs (e.g. 0, or 0,1); see "One socket at a time" below
--smt                  also use the second hardware thread of each core (SMT/Hyper-Threading). By
                       default every copy gets whole physical cores: otherwise packed would fill both
                       threads of every core in an L3 group before moving on, and packed vs spread
                       would also compare sharing a core, not only sharing an L3
--per-l3 N             at most N copies per L3 group; see "Sharing the L3" below
--l3-slices            also run shared-L3 placements with the L3 sliced between the copies (needs CAT + root)
--repeat R             repeat every run R times (results get steadier)
--cooldown S           pause between runs (default 2 s)
--timeout S            kill a run that takes longer
--keep-output          keep each copy's stdout (stderr is always kept in logs/)
--no-perf, --perf-events EV1,EV2
```

In the command, `{i}` is replaced by the copy number, `{n}` by the number of copies, `{k}` by the cores
per copy and `{cpus}` by the copy's CPU list, e.g. `cpu-opt sweep -- ./sim --seed {i} --out out{i}.dat`.
Arguments reach the program exactly as given (spaces, `$`, `*` included). For pipes or redirections, give
the whole command as one quoted string, which runs in the shell: `cpu-opt sweep -- './sim {i} > out{i}.txt'`. Use a representative input
that takes a few seconds or more. Very short runs are dominated by start-up and frequency noise.

Results go to `cpu-opt-results/<timestamp>/results.json`; `cpu-opt report <dir>` prints the analysis again.

## One socket at a time

`--socket N` limits a sweep (or `run`) to the CPUs of socket N, e.g. to compare the sockets or to plan
jobs for one socket while the other is used for something else:

```bash
cpu-opt sweep --socket 0 -- ./myjob input.dat
cpu-opt sweep --socket 1 -- ./myjob input.dat
cpu-opt run --jobs jobs.txt --from cpu-opt-results/<timestamp>    # stays on the swept socket
```

The other sockets are not independent: they share memory bandwidth, and with node interleaving on (one
NUMA node) every socket uses the memory of all sockets. On this machine, 10 `membw` copies on socket 0
took 5.6 s with socket 1 idle and 10.1 s with socket 1 running the same program; a cache-bound program
(`cachechase`) slowed down only 7%. So keep the other sockets idle during a per-socket sweep, and use a
whole-machine sweep to plan jobs that run on all sockets at once. Unpinned copies (`--layouts os`) also
stay on the chosen socket. `--socket` and `--smt` are saved with the results, and `run --from` uses them.

## Sharing the L3: `--per-l3` and `--l3-slices`

Copies that share an L3 cache can evict each other's data. There are two ways to limit that:

* **`--per-l3 N`** (works everywhere, no root): at most N copies per L3 group (socket, or CCX on AMD),
  so each copy gets a bigger share of the cache. Packed then fills N cores of an L3 group before moving to
  the next. `run` takes the same option, and `run --from` uses the sweep's value.
* **`--l3-slices`**: real cache partitioning. Copies that share an L3 each get their own equal part of
  it (a set of cache *ways*), so they cannot evict each other at all. `sweep --l3-slices` repeats every
  placement where copies share an L3 with the cache sliced (rows `packed-sliced`, `spread-sliced`) and
  compares: `shared/sliced wall 1.30 — sliced is faster` means the copies were evicting each other's data;
  slower means a copy needs more than its slice. The recommendation chooses slicing only if it gives at
  least 5% more throughput, and `run --l3-slices` (or `run --from`) applies it to a job list.

  This needs Intel Cache Allocation Technology (Xeon E5 v4 / Broadwell and later, some E5 v3) or AMD L3
  QoS (Zen 2 and later), the kernel's resctrl filesystem
  (`sudo mount -t resctrl resctrl /sys/fs/resctrl`), and root. `cpu-opt topo` says whether it is
  available. The rest of the machine keeps using the whole cache.

`tests/fakesys.py ... cat` builds a simulated machine with a resctrl folder, to try `--l3-slices` without
the hardware (the copies run on the real cores; the cache is not actually sliced).

### Slices set by root

`--l3-slices` needs root every time. Instead, an admin can slice the L3 once, per core, and then
everyone's programs on those cores use the slices: no root and no options needed, only pinning, which
`cpu-opt run` does anyway.

```bash
sudo cpu-opt slices create 5     # every L3: its cores and cache ways split into 5 equal slices
cpu-opt slices                   # show them (no root needed)
sudo cpu-opt slices remove       # back to the whole L3 for everyone
```

On a machine like this one (2 sockets, 10 cores and 20 L3 ways each) `create 5` gives every 2 cores
their own 4 ways (~5 MB) of their socket's L3:

```
l3slice0: CPUs 0-1,10-11 — 4 of 20 ways (ways 0-3, ~5.0 MB)
l3slice1: CPUs 2-3,12-13 — 4 of 20 ways (ways 4-7, ~5.0 MB)
...
```

`create` mounts resctrl if needed, keeps both hardware threads of a core in one slice, shares out
uneven numbers fairly (10 cores and 20 ways in 3 slices: 4+3+3 cores, 7+7+6 ways) and replaces slices
it made before. It and `remove` only touch the groups it makes (`l3slice*`). `--dry-run` prints what
they would do. The slices apply to everything that runs on those cores, and disappear at reboot: to
keep them, add `@reboot /path/to/cpu-opt slices create 5` to root's crontab.

By hand, `create 5` is the same as:

```bash
sudo mount -t resctrl resctrl /sys/fs/resctrl
cd /sys/fs/resctrl
for j in 0 1 2 3 4; do
  sudo mkdir l3slice$j
  m=$(printf %x $(( 0xf << (4*j) )))
  echo "L3:0=$m;1=$m" | sudo tee l3slice$j/schemata                                     # ways 4j..4j+3
  echo "$((2*j)),$((2*j+1)),$((10+2*j)),$((11+2*j))" | sudo tee l3slice$j/cpus_list     # their cores
done
```

cpu-opt reads them without root:

* `topo` lists them (`slice0: CPUs 0-1,10-11 — 4 of 20 ways (ways 0-3, ~5.0 MB)`), also in `--json`.
* `sweep` prints them and warns that every run, the one copy alone included, used only its cores'
  slice, so the sweep measures copies inside the slices, not the cost of sharing the whole cache. The
  slices and each run's slice per copy are saved, and `report` shows them.
* `run` says which slice each job gets and which jobs share one:
  `slice0 in L3 0: 2 jobs (CPUs 0 1), sharing it; slice0 in L3 1: 2 jobs (CPUs 10 11), sharing it`.

`tests/fakesys.py ... cat-sliced` builds this setup on a simulated machine.

## Running jobs

`run` executes one shell command per line of a file (`#` lines are skipped), at most `--slots` at a
time. Each job is pinned to its own CPU set and the next job starts as soon as a slot is free.

```bash
cpu-opt run --jobs jobs.txt --slots 10 --layout spread [--cores-per-job K] [--socket N] [--smt] [--per-l3 N] [--l3-slices] [--log jobs.tsv]
cpu-opt run --jobs jobs.txt --from cpu-opt-results/20261210-101500    # use a sweep's recommendation
```

`{slot}`, `{job}`, `{k}` and `{cpus}` in a command are replaced. The exit code is 1 if any job failed.

## Hardware counters

With `perf` access the report also shows IPC, LLC misses per 1000 instructions (MPKI) and an estimate of
memory traffic. These show directly whether the cache/mem factor comes from cache misses or from
bandwidth. Ubuntu blocks this for normal users by default (`kernel.perf_event_paranoid=4`); an admin
can allow it until the next reboot with:

```bash
sudo sysctl kernel.perf_event_paranoid=1
```

Without counters, cache/mem is still measured, as what remains after clock and waiting.

## Notes for this machine

* **Only 1 NUMA node for 2 sockets**: the BIOS probably has *node interleaving* on, so memory is striped
  across both sockets and about half of all memory accesses cross the inter-socket link. This is why
  spreading does not help memory-bound programs here. With interleaving off (a BIOS setting), each
  socket gets its own local memory and spreading would add bandwidth.
* The `ondemand` governor and turbo make timings vary by a few percent; the report marks runs whose
  copies varied a lot.
* No hardware cache partitioning on this CPU (no `cat_l3` flag), so `--l3-slices` is not available here;
  placement, `--per-l3` and the number of concurrent copies are the controls.
