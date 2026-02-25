log_dir=$1

for log_file in "$log_dir"/*.log; do
    awk '/fork_time code_load_time total_time/ {found=1; count=0; next} found {count++; if (count==3) max=$3; if ($3 > max) max=$3} END {print max}' "$log_file"
done

