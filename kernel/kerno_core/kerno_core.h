#ifndef _KERNO_CORE_H
#define _KERNO_CORE_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <sys/ioctl.h>
#include <stdint.h>
#endif

#define KERNO_DEVICE_NAME "kerno"
#define KERNO_DEVICE_PATH "/dev/kerno"

#define KERNO_IOC_MAGIC 'K'

/* Register the calling process as the protected AI supervisor */
#define KERNO_IOC_REGISTER_PID _IOW(KERNO_IOC_MAGIC, 1, int32_t)

/* Hold a module reference so ordinary rmmod requests fail while the daemon runs. */
#define KERNO_IOC_LOCK_MODULE  _IO(KERNO_IOC_MAGIC, 2)

#endif /* _KERNO_CORE_H */
