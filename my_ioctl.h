#include <linux/ioctl.h>

#define MY_IOCTL_MAGIC 'k'

#define MY_IOCTL_CMD_RECORD_ON   _IOR(MY_IOCTL_MAGIC, 1, int)
#define MY_IOCTL_CMD_RECORD_OFF  _IOR(MY_IOCTL_MAGIC, 2, int)