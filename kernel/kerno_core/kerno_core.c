// SPDX-License-Identifier: GPL-2.0
/*
 * kerno_core.c - KernoAI Ring-0 Kernel Bridge & Process Protection Module
 *
 * Exposes /dev/kerno to bind the userspace AI supervisor (kerno-daemon)
 * directly to the kernel, blocks termination signals (SIGKILL/SIGTERM/SIGSTOP)
 * aimed at the protected AI daemon, and prevents module unloading once locked.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/kprobes.h>
#include <linux/sched/signal.h>
#include <linux/mutex.h>
#include <linux/atomic.h>
#include <linux/capability.h>
#include <linux/jiffies.h>

#include "kerno_core.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("KernoAI");
MODULE_DESCRIPTION("KernoAI Ring-0 AI Supervisor Protection & Telemetry Bridge");
MODULE_VERSION("0.1");

static DEFINE_MUTEX(kerno_lock);
static pid_t protected_pid = 0;
static bool module_locked = false;
static atomic64_t blocked_signals = ATOMIC64_INIT(0);

/*
 * Kprobe pre-handler on do_send_sig_info(int sig, struct kernel_siginfo *info,
 *                                        struct task_struct *p, enum pid_type type)
 *
 * On x86_64:
 *   di = sig
 *   si = info
 *   dx = p (target task_struct *)
 *   cx = type
 */
static int handler_pre_send_sig(struct kprobe *kp, struct pt_regs *regs)
{
#ifdef CONFIG_X86_64
	int sig = (int)regs->di;
	struct task_struct *p = (struct task_struct *)regs->dx;
	pid_t target_pid;

	target_pid = READ_ONCE(protected_pid);
	if (target_pid <= 0 || !p)
		return 0;

	if (p->tgid == target_pid) {
		if (sig == SIGKILL || sig == SIGTERM || sig == SIGSTOP || sig == SIGTSTP) {
			/* Neutralize signal by turning it into signal 0 (null check) */
			regs->di = 0;
			atomic64_inc(&blocked_signals);
			pr_warn_ratelimited("kerno_core: blocked signal %d targeting protected AI supervisor (pid=%d)\n",
					    sig, target_pid);
		}
	}
#endif
	return 0;
}

static struct kprobe kp_send_sig = {
	.symbol_name = "do_send_sig_info",
	.pre_handler = handler_pre_send_sig,
};

static long kerno_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	int32_t pid_arg;
	long ret = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;

	mutex_lock(&kerno_lock);
	switch (cmd) {
	case KERNO_IOC_REGISTER_PID:
		if (protected_pid != 0) {
			ret = -EEXIST;
			break;
		}
		if (copy_from_user(&pid_arg, (void __user *)arg, sizeof(pid_arg))) {
			ret = -EFAULT;
			break;
		}
		if (pid_arg <= 0) {
			ret = -EINVAL;
			break;
		}
		WRITE_ONCE(protected_pid, (pid_t)pid_arg);
		pr_info("kerno_core: registered protected AI supervisor pid=%d\n", protected_pid);
		break;

	case KERNO_IOC_LOCK_MODULE:
		if (!module_locked) {
			if (!try_module_get(THIS_MODULE)) {
				ret = -EBUSY;
				break;
			}
			module_locked = true;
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
	unsigned long uptime_sec = jiffies_to_msecs(jiffies) / 1000;

	if (*ppos > 0)
		return 0;

	len = scnprintf(status, sizeof(status),
			"{\"protected_pid\":%d,\"module_locked\":%s,\"blocked_signals\":%lld,\"uptime_sec\":%lu}\n",
			READ_ONCE(protected_pid),
			module_locked ? "true" : "false",
			atomic64_read(&blocked_signals),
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

	ret = register_kprobe(&kp_send_sig);
	if (ret < 0) {
		pr_err("kerno_core: register_kprobe(do_send_sig_info) failed (%d)\n", ret);
		misc_deregister(&kerno_miscdev);
		return ret;
	}

	pr_info("kerno_core: initialized /dev/%s with Ring-0 signal protection\n", KERNO_DEVICE_NAME);
	return 0;
}

static void __exit kerno_core_exit(void)
{
	unregister_kprobe(&kp_send_sig);
	misc_deregister(&kerno_miscdev);
	pr_info("kerno_core: unloaded\n");
}

module_init(kerno_core_init);
module_exit(kerno_core_exit);
