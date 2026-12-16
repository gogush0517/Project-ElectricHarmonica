#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <sys/ioctl.h>
#include <signal.h>
#include <sys/wait.h>
#include "my_ioctl.h"

#define DEV_NAME "/dev/myhcsr04"
#define RBUF_MAX 100

int main(int argc, char *argv[])
{
	int fd;
	pid_t pid_temp;

	fd = open(DEV_NAME, O_RDWR);
	if(fd == -1) {
		printf("apptest: %s (%d)\n", strerror(errno), __LINE__);
		return EXIT_FAILURE;
	}
	printf("apptest: %s opened\n", DEV_NAME);

	char cmd[10];
	int cmd_num;
	int pipefd[2];
	pipe(pipefd);

	pid_temp = fork();
	if(pid_temp == -1) {
		return EXIT_FAILURE;
	}
	else if (pid_temp == 0) {	// child
		close(pipefd[1]);

		char fd_str[5];
		char pipefd_str[5];
		sprintf(fd_str, "%d", fd);
		sprintf(pipefd_str, "%d", pipefd[0]);

		execl("./writescore", "./writescore", fd_str, pipefd_str, NULL);
		return EXIT_FAILURE;
	}
	else {		// parent
		close(pipefd[0]);
		while(fgets(cmd, sizeof(cmd), stdin)) {
			if (strcmp(cmd, "exit\n") == 0) {
				cmd_num = 0;
				write(pipefd[1], &cmd_num, sizeof(cmd_num));
				break;
			}
			else if (strcmp(cmd, "on\n") == 0) {
				cmd_num = 1;
			}
			else if (strcmp(cmd, "off\n") == 0) {
				cmd_num = 2;
			}
			else if (strcmp(cmd, "n\n") == 0) {
				cmd_num = 3;
			}
			else {
				continue;
			}
			write(pipefd[1], &cmd_num, sizeof(cmd_num));
		}
	}
	waitpid(pid_temp, NULL, 0);

	close(pipefd[1]);
	close(fd);
	printf("\napptest: %s closed\n", DEV_NAME);

	return EXIT_SUCCESS;
}
