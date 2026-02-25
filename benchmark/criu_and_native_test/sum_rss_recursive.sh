#!/bin/bash

# 获取所有容器主进程 PID（跳过表头）
# container_pids=$(ctr t ls | awk 'NR>1 {print $2}')
# 从 containerd 获取容器主进程 PID
ctr_pids=$(ctr t ls | awk 'NR>1 {print $2}')

# 从 runc 获取容器主进程 PID（跳过表头，获取 pid 列）
runc_pids=$(runc list | awk 'NR>1 {print $2}')

# 合并两个来源的 PID
container_pids=$(echo -e "${ctr_pids}\n${runc_pids}" | sort -u)
echo $container_pids

# 定义函数：递归统计某个进程及其所有后代的 VmRSS
get_total_rss() {
    local pid=$1
    local rss=0

    if [ -d "/proc/$pid" ]; then
        local self_rss=$(grep VmRSS /proc/$pid/status 2>/dev/null | awk '{print $2}')
        rss=$((rss + ${self_rss:-0}))
    fi

    local children=$(pgrep -P "$pid")
    for child in $children; do
        rss=$((rss + $(get_total_rss $child)))
    done

    echo $rss
}

echo -e "Container PID\tContainer RSS (KB)\tShim PID\tShim RSS (KB)"

for pid in $container_pids; do
    # 递归统计容器进程树的 RSS
    total_rss=$(get_total_rss "$pid")

    # 查找对应的 shim 进程（假设名为 containerd-shim，匹配父子关系）
    shim_pid=$(ps -o ppid= -p $pid | awk '{print $1}')
    if [ -n "$shim_pid" ] && [ -d "/proc/$shim_pid" ]; then
        shim_rss=$(grep VmRSS /proc/$shim_pid/status 2>/dev/null | awk '{print $2}')
    else
        shim_rss="N/A"
        shim_pid="N/A"
    fi

    echo -e "$pid\t\t$total_rss\t\t$shim_pid\t\t$shim_rss"
done

