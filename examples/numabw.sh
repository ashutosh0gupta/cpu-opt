#!/bin/sh
# Bandwidth matrix: CPUs of each socket reading/writing the memory of each NUMA node,
# with 1, 2, 4 ... all cores of the socket. Shows whether one socket's memory is slower
# (e.g. a different number of DIMMs per socket).
#   sh examples/numabw.sh [MB_PER_THREAD] [REPS]
# Needs: make -C examples numabw.   No root needed.
dir=$(dirname "$0")
bin="$dir/numabw"
mb=${1:-256}
reps=${2:-5}
[ -x "$bin" ] || { echo "build first: make -C $dir numabw"; exit 1; }

sys=/sys/devices/system
sockets=$(cat $sys/cpu/cpu[0-9]*/topology/physical_package_id | sort -nu)
nodes=$(ls -d $sys/node/node[0-9]* 2>/dev/null | sed 's/.*node//' | sort -n)
set -- $nodes
if [ $# -le 1 ]; then
    echo "Only one NUMA node: memory is interleaved across sockets (BIOS 'node interleaving' on)"
    echo "or the machine has one socket. Each socket's DIMMs cannot be measured separately; the"
    echo "runs below use the default policy (node -1). Turn node interleaving off to see each socket."
    nodes=-1
fi

# one hardware thread per physical core, per socket
cpus_of_socket() {
    for c in $sys/cpu/cpu[0-9]*; do
        [ "$(cat $c/topology/physical_package_id)" = "$1" ] || continue
        id=${c##*cpu}
        first=$(sed 's/[,-].*//' $c/topology/thread_siblings_list)
        [ "$first" = "$id" ] && echo "$id"
    done | sort -n
}

printf "%-8s %-6s %-8s %10s %10s  %s\n" socket node threads "read GB/s" "triad GB/s" "pages on node"
for s in $sockets; do
    all=$(cpus_of_socket "$s")
    total=$(echo "$all" | wc -l)
    counts=""
    t=1
    while [ $t -lt "$total" ]; do counts="$counts $t"; t=$((t * 2)); done
    counts="$counts $total"
    for m in $nodes; do
        for t in $counts; do
            list=$(echo "$all" | head -n "$t" | paste -sd, -)
            out=$("$bin" "$list" "$m" "$mb" "$reps") || { echo "  failed: socket $s node $m"; continue; }
            set -- $out
            printf "%-8s %-6s %-8s %10s %10s  %s\n" "$s" "$m" "$1" "$2" "$3" "$4"
        done
    done
done
