#!/bin/bash

# Get the list of container task PIDs (skip header line)
ctr_pids=$(ctr t ls | awk 'NR>1 {print $2}')
ctr_num=$(ctr t ls | awk 'NR>1' | wc -l)

# Initialize arrays and sum variables
ctr_rss_sum=0
ctr_shim_rss_sum=0
declare -a ctr_rss_list
declare -a ctr_shim_rss_list

for ctr_pid in $ctr_pids; do
    # Get VmRSS (resident memory) of the container process
    rss=$(grep VmRSS /proc/$ctr_pid/status | awk '{print $2}')
    ctr_rss_list+=($rss)

    # Get the shim PID (parent process of container)
    shim_pid=$(ps -o ppid= -p $ctr_pid | awk '{print $1}')
    shim_rss=$(grep VmRSS /proc/$shim_pid/status | awk '{print $2}')
    ctr_shim_rss_list+=($shim_rss)
done

# Print and sum container VmRSS values
echo "Container VmRSS (container count: $ctr_num):"
for rss in "${ctr_rss_list[@]}"; do
    echo "$rss"
    ctr_rss_sum=$((ctr_rss_sum + rss))
done

# Print and sum shim VmRSS values
echo "Shim VmRSS (container count: $ctr_num):"
for shim_rss in "${ctr_shim_rss_list[@]}"; do
    echo "$shim_rss"
    ctr_shim_rss_sum=$((ctr_shim_rss_sum + shim_rss))
done

# Output total memory usage in KB
echo "Total container VmRSS: $ctr_rss_sum KB"
echo "Total shim VmRSS: $ctr_shim_rss_sum KB"
