package main

import (
	"fmt"
	"os"
	"time"
)

func main() {
	fmt.Println("Hello, world")
	msec := time.Now().UnixNano() / 1000000
	file, _ := os.OpenFile("/log.txt", os.O_WRONLY | os.O_APPEND, 0666)
	file.WriteString(fmt.Sprintf("retTime: %v\n", msec))
	file.Close()
	fmt.Println("retTime: ", msec)

	for {
		time.Sleep(time.Second)
	}
}
