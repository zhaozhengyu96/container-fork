package main

import (
	"fmt"
	"os"
	"time"

	"github.com/russross/blackfriday/v2"
)

func main() {
	iterations := 1000
	startedAt := time.Now()
	for i := 0; i < iterations; i++ {
		var file = fmt.Sprintf("./testdata/markdown/sample%d.md", i % 5 + 1)
		_, err := os.Stat("./testdata")
		if err != nil {
			file = fmt.Sprintf("/code/testdata/markdown/sample%d.md", i % 5 + 1)
		}

		input, _ := os.ReadFile(file)
		_ = blackfriday.Run(input, blackfriday.WithNoExtensions())
	}
	elapsed := time.Since(startedAt)
	fmt.Printf("%6d iterations = %3.3fs\n", iterations, elapsed.Seconds())

	msec := time.Now().UnixNano() / 1000000
	file, _ := os.OpenFile("/log.txt", os.O_WRONLY | os.O_APPEND, 0666)
	file.WriteString(fmt.Sprintf("retTime: %v\n", msec))
	file.Close()
	fmt.Println("retTime: ", msec)

	for {
		time.Sleep(time.Second)
	}
}
