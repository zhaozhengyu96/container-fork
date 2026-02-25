#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

int exec_flag = 0;

void my_handler(int signum)
{
	exec_flag = 1;
}

int main()
{
	char *args[] = {"./dummy-trenv", NULL};
	char *fdstr;
	char env[50];
	struct sigaction sa;

	// try to talk with runc
	fdstr = getenv("AGENTFIFOFD");
	if (fdstr) {
		sprintf(env, "AGENTFIFOFD=%s", fdstr);
	}

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = my_handler;
	sa.sa_flags = 0;
	sigaction(SIGUSR1, &sa, NULL);

	for (;;) {
		pause();

		if (exec_flag) {
			clearenv();
			putenv(env);
			execv(args[0], args);
			// should never return!!!
		}
	}

	return 0;
}
