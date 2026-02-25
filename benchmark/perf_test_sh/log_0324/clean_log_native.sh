awk '
/create_time code_load_time total_time\(ms\)/ {
    capture = 1;
    data = "";  # 清空数据
    next;
}
capture == 1 && /^[0-9]+ [0-9]+ [0-9]+$/ {
    data = data $0 "\n";  # 累积多行数据
    next;
}
/Completed:/ {
    capture = 0;
    test_name = substr($0, index($0, $2));  # 提取完整的 benchmark 名称
    print "Benchmark:", test_name;
    print data;
    print "--------------------";
}' $1

