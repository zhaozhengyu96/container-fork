package main

import (
	"github.com/urfave/cli"
)

var reuseCommand = cli.Command{
	Name:  "reuse",
	Usage: "reuse make a container reused",
	ArgsUsage: `<container-id> 

Where "<container-id>" is the name for the instance of the container.

EXAMPLE:
For example, if the container id is "ubuntu01" the following will send a "reuse"
signal to the init process of the "ubuntu01" container:

       # runc reuse ubuntu01 `,

	Action: func(context *cli.Context) error {
		if err := checkArgs(context, 1, exactArgs); err != nil {
			return err
		}
		container, err := getContainer(context)
		if err != nil {
			return err
		}

		s, err := container.Status()
		if s.String() != "recycled" {
			return nil
		}

		return container.Reuse()
	},
}
