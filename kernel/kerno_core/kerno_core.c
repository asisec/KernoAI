// SPDX-License-Identifier: GPL-2.0
/*
 * kerno_core.c - KernoAI Ring-0 Kernel Bridge & Process Protection Module
 *
 * Exposes /dev/kerno for supervisor registration, status, and module locking.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/sched/signal.h>
#include <linux/mutex.h>
#include <linux/capability.h>
#include <linux/ktime.h>
#include <linux/pid.h>

#include "kerno_core.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("KernoAI");
MODULE_DESCRIPTION("KernoAI supervisor status bridge");
MODULE_VERSION("0.1");

static DEFINE_MUTEX(kerno_lock);
static pid_t protected_pid = 0;
static bool module_locked = false;
static bool protected_process_alive(pid_t pid)
{
	struct pid *pid_ref;
	struct task_struct *task;
	bool alive;

	pid_ref = find_get_pid(pid);
	if (!pid_ref)
		return false;

	rcu_read_lock();
	task = pid_task(pid_ref, PIDTYPE_PID);
	alive = task != NULL;
	rcu_read_unlock();
	put_pid(pid_ref);
	return alive;
}

static long kerno_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	int32_t pid_arg;
	long ret = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;

	mutex_lock(&kerno_lock);
	switch (cmd) {
	case KERNO_IOC_REGISTER_PID:
		if (copy_from_user(&pid_arg, (void __user *)arg, sizeof(pid_arg))) {
			ret = -EFAULT;
			break;
		}
		if (pid_arg <= 0) {
			ret = -EINVAL;
			break;
		}
		if (pid_arg != task_tgid_vnr(current)) {
			ret = -EINVAL;
			break;
		}
		if (protected_pid > 0 && protected_process_alive(protected_pid)) {
			ret = -EEXIST;
			break;
		}
		WRITE_ONCE(protected_pid, task_tgid_nr(current));
		pr_info("kerno_core: registered protected AI supervisor pid=%d\n", protected_pid);
		break;

	case KERNO_IOC_LOCK_MODULE:
		if (!module_locked) {
			if (!try_module_get(THIS_MODULE)) {
				ret = -EBUSY;
				break;
			}
			WRITE_ONCE(module_locked, true);
			pr_info("kerno_core: module locked in Ring 0 (rmmod disabled)\n");
		}
		break;

	default:
		ret = -ENOTTY;
		break;
	}
	mutex_unlock(&kerno_lock);

	return ret;
}

static ssize_t kerno_read(struct file *file, char __user *buf, size_t count, loff_t *ppos)
{
	char status[256];
	int len;
	unsigned long long uptime_sec = ktime_get_boottime_seconds();

	if (*ppos > 0)
		return 0;

	len = scnprintf(status, sizeof(status),
			"{\"supervisor_pid\":%d,\"module_locked\":%s,\"uptime_sec\":%llu}\n",
			READ_ONCE(protected_pid),
			READ_ONCE(module_locked) ? "true" : "false",
			uptime_sec);

	if (count < len)
		return -EINVAL;

	if (copy_to_user(buf, status, len))
		return -EFAULT;

	*ppos += len;
	return len;
}

static const struct file_operations kerno_fops = {
	.owner          = THIS_MODULE,
	.read           = kerno_read,
	.unlocked_ioctl = kerno_ioctl,
};

static struct miscdevice kerno_miscdev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name  = KERNO_DEVICE_NAME,
	.fops  = &kerno_fops,
	.mode  = 0644,
};

static int __init kerno_core_init(void)
{
	int ret;

	ret = misc_register(&kerno_miscdev);
	if (ret) {
		pr_err("kerno_core: failed to register /dev/%s (%d)\n", KERNO_DEVICE_NAME, ret);
		return ret;
	}

	pr_info("kerno_core: initialized /dev/%s status bridge\n", KERNO_DEVICE_NAME);
	return 0;
}

static void __exit kerno_core_exit(void)
{
	misc_deregister(&kerno_miscdev);
	pr_info("kerno_core: unloaded\n");
}

module_init(kerno_core_init);
module_exit(kerno_core_exit);
