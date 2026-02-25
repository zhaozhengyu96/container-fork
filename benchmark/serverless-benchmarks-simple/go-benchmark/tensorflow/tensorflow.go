package main

import (
	tf "github.com/galeone/tensorflow/tensorflow/go"
	"github.com/galeone/tensorflow/tensorflow/go/op"
	"fmt"
	"time"
	"os"
)

func main() {
	s := op.NewScope()
	c := op.Const(s, "Hello from TensorFlow version " + tf.Version())
	graph, err := s.Finalize()
	if err != nil {
		panic(err)
	}

	sess, err := tf.NewSession(graph, nil)
	if err != nil {
		panic(err)
	}

	msec := time.Now().UnixNano() / 1000000
	file, _ := os.OpenFile("/log.txt", os.O_WRONLY | os.O_APPEND, 0666)
	file.WriteString(fmt.Sprintf("retTime: %v\n", msec))
	file.Close()
	fmt.Println("retTime: ", msec)

	for {
		time.Sleep(time.Second)
	}

	_, err = sess.Run(nil, []tf.Output{c}, nil)
	if err != nil {
		panic(err)
	}
}

