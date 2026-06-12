#ifndef DATASAFEBOX_CMD_CLI_SRC_KERNEL_TRAMMEL_DEV_H_
#define DATASAFEBOX_CMD_CLI_SRC_KERNEL_TRAMMEL_DEV_H_

#include <linux/ioctl.h>
#include <linux/types.h>

// NOLINTBEGIN

#define TRAMMEL_IOCTL_MAGIC 't'

#define TRAMMEL_PATH_MAX 4096
#define TRAMMEL_HASH_LEN 32

struct trammel_ioctl_add_domain {
  __u32 path_len;
  char path[TRAMMEL_PATH_MAX];
};

struct trammel_ioctl_remove_domain {
  __s32 domain_id;
};

struct trammel_ioctl_add_whitelist {
  __u32 path_len;
  char path[TRAMMEL_PATH_MAX];
  __u8 hash[TRAMMEL_HASH_LEN];
};

struct trammel_ioctl_add_proc_whitelist {
  __s32 domain_id;
  __u32 path_len;
  char path[TRAMMEL_PATH_MAX];
  __u8 hash[TRAMMEL_HASH_LEN];
};

struct trammel_ioctl_remove_proc_whitelist {
  __s32 domain_id;
  __u32 path_len;
  char path[TRAMMEL_PATH_MAX];
  __u8 hash[TRAMMEL_HASH_LEN];
};

#define TRAMMEL_IOCTL_ADD_DOMAIN _IOW(TRAMMEL_IOCTL_MAGIC, 1, struct trammel_ioctl_add_domain)
#define TRAMMEL_IOCTL_REMOVE_DOMAIN _IOW(TRAMMEL_IOCTL_MAGIC, 2, struct trammel_ioctl_remove_domain)
#define TRAMMEL_IOCTL_ADD_WHITELIST _IOW(TRAMMEL_IOCTL_MAGIC, 3, struct trammel_ioctl_add_whitelist)
#define TRAMMEL_IOCTL_ADD_PROC_WHITELIST \
  _IOW(TRAMMEL_IOCTL_MAGIC, 4, struct trammel_ioctl_add_proc_whitelist)
#define TRAMMEL_IOCTL_REMOVE_PROC_WHITELIST \
  _IOW(TRAMMEL_IOCTL_MAGIC, 5, struct trammel_ioctl_remove_proc_whitelist)
#define TRAMMEL_IOCTL_UNPIN _IO(TRAMMEL_IOCTL_MAGIC, 6)

int trammel_dev_init(void);
void trammel_dev_exit(void);

// NOLINTEND

#endif  // DATASAFEBOX_CMD_CLI_SRC_KERNEL_TRAMMEL_DEV_H_
