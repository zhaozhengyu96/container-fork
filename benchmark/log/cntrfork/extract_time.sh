for log in "$1"/*.log; do
    grep "Total Time spent:" "$log" | awk '{print $4 / 1000}'
done
