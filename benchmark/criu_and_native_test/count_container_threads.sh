#!/bin/bash

# 获取 containerd 管理的容器及其主进程 PID
containers=$(ctr containers list -q)

echo "Container ID       Process Count      Thread Count"

for container_id in $containers; do
  # 获取容器任务的主进程 PID
  pid=$(ctr tasks ps "$container_id" | awk 'NR>1 {print $2}')
  
  if [ -z "$pid" ]; then
    echo "$container_id       N/A              N/A"
    continue
  fi

  # 初始化计数器
  process_count=0
  thread_count=0

  # 递归函数：统计子进程和线程
  function count_processes_and_threads {
    local current_pid=$1

    # 统计当前进程的线程数
    thread_count=$((thread_count + $(ls /proc/$current_pid/task 2>/dev/null | wc -l)))

    # 统计当前进程及其子进程
    process_count=$((process_count + 1))

    # 获取子进程
    children=$(cat /proc/$current_pid/children 2>/dev/null)
    for child_pid in $children; do
      count_processes_and_threads $child_pid
    done
  }

  # 调用递归函数
  count_processes_and_threads "$pid"

  # 输出结果
  echo "$container_id       $process_count              $thread_count"
done

