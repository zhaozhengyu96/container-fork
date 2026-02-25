log_dir=$1
for file in "$log_dir"/*.log; do
    awk 'NR>1 {print $3}' "$file" | sort -nr | head -n1
done
