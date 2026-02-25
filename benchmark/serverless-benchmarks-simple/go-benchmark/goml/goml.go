package main

import (
	"fmt"
	"time"
	"os"

	"github.com/kujenga/goml/lin"
	"github.com/kujenga/goml/mnist"
	"github.com/kujenga/goml/neural"
)

type testCase struct {
	name   string
	inputs lin.Frame
	labels lin.Frame
}


func predictionTestOneHot(m *neural.MLP, inputs, labels lin.Frame, threshold float32) {
	results := make([]bool, len(labels))
	for i, predictionOH := range m.Predict(inputs) {
		prediction := predictionOH.MaxVal()
		label := labels[i].MaxVal()

		results[i] = prediction == label
	}

	var score float32
	for _, r := range results {
		if r {
			score += 1.0
		}
	}
	score = score / float32(len(results))

	fmt.Println("score = ", score)
}

func MLPMultiLayerFashionMNIST() {
	dataset, err := mnist.Read("./testdata/mnist-fashion")
	if err != nil {
		dataset, err = mnist.Read("/code/testdata/mnist-fashion")
	}

	// Observed to not get much better with additional epochs with the
	// limited training data set we are using.
	const epochs = 1

	m := neural.MLP{
		LearningRate: 0.1,
		Layers: []*neural.Layer{
			// Input
			{Name: "input", Width: 28 * 28},
			// Hidden
			{Name: "hidden1", Width: 100},
			// Output
			{Name: "output", Width: 10},
		},
	}

	// NOTE: Dataset size is limited to speed up tests.
	loss, _ := m.Train(epochs, dataset.TrainInputs[:100], dataset.TrainLabels[:100])
	fmt.Println("loss = ", loss)

	msec := time.Now().UnixNano() / 1000000
	file, _ := os.OpenFile("/log.txt", os.O_WRONLY | os.O_APPEND, 0666)
	file.WriteString(fmt.Sprintf("retTime: %v\n", msec))
	file.Close()
	fmt.Println("retTime: ", msec)

	for {
		time.Sleep(time.Second)
	}

	// Validate against the fashion test set
	predictionTestOneHot(&m,
		dataset.TestInputs,
		dataset.TestLabels,
		// Hovers around 0.73, maybe up to ~0.76 with more training and
		// the full dataset. See scores here for reference, this about
		// on par with other perceptrons:
		// fashion-mnist.s3-website.eu-central-1.amazonaws.com/
		0.7,
	)
}

func main() {
	MLPMultiLayerFashionMNIST()
}
