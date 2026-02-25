package main

import (
	"github.com/urfave/cli"
)

var recycleCommand = cli.Command{
	Name:  "recycle",
	Usage: "recycle make a container recyceld",
	ArgsUsage: `<container-id> 

Where "<container-id>" is the name for the instance of the container.

EXAMPLE:
For example, if the container id is "ubuntu01" the following will send a "RECYCLE"
signal to the init process of the "ubuntu01" container:

       # runc recycle ubuntu01 `,
	Flags: []cli.Flag{
	},

	Action: func(context *cli.Context) error {
		if err := checkArgs(context, 1, exactArgs); err != nil {
			return err
		}
		container, err := getContainer(context)
		if err != nil {
			return err
		}
		s, err := container.Status()
		if s.String() == "recycled" {
			return nil
		}

		return container.Recycle()
	},
}
