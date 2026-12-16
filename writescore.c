#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <string.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include "my_ioctl.h"

static int thread_flag = 1, score_flag;

void *thread_func(void *arg) {
    int ret;
    int fd = *(int *)arg;
    char pitch[] = {'C','D','E','F','G','A','B','C','D','E','F','G','A','B','C'};
    while(thread_flag) {
        if (score_flag == 0)    continue;
        int dist;
        ret = read(fd, &dist, sizeof(dist));
        if(ret == -1) {
            printf("error: %s (%d)\n", strerror(errno), __LINE__);
            pthread_exit(NULL);
        }
        if (dist > 14 || dist < 0)	continue;
        if (score_flag == 0)    continue;
        printf("%c ", pitch[dist]);
        fflush(stdout);
    }
    pthread_exit(NULL);
}

int main(int argc, char *argv[])
{
	int fd = atoi(argv[1]);
    int pipefd = atoi(argv[2]);
    int sfd = open("score.txt", O_RDWR | O_CREAT | O_TRUNC, 0644);
    pthread_t thread_id;

    int cmd;

    if (sfd < 0) {
        perror("sfd open");
        return 1;
    }

    if(dup2(sfd, STDOUT_FILENO) < 0) {
        perror("dup2");
        close(sfd);
        return 1;
    }

    close(sfd);
    int ret;
    ret = pthread_create(&thread_id, NULL, thread_func, &fd);
    if(ret != 0) {
		perror("pthread_create");
		return EXIT_FAILURE;
	}


    while(1) {
        if (read(pipefd, &cmd, sizeof(int)) <= 0) {
            break;
        }

        switch (cmd) {
        case 0:
            thread_flag = 0;
            printf("\n");
            fflush(stdout);
            kill(getpid(), SIGTERM);
            break;
        case 1:
            ioctl(fd, MY_IOCTL_CMD_RECORD_ON);
            score_flag = 1;
            break;
        case 2:
            ioctl(fd,MY_IOCTL_CMD_RECORD_OFF);
            score_flag = 0;
            break;
        case 3:
            printf("\n");
            fflush(stdout);
            break;
        }
    }

    pthread_join(thread_id, NULL);
    close(fd);
    close(pipefd);

	return EXIT_SUCCESS;
}
