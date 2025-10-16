#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/cdev.h>

#define DEVICE_NAME "motor_demo"

static int motor_speed = 0;
static bool motor_running = false;

static struct cdev motor_cdev;
static dev_t dev_num;

// 写入命令，比如 "start" "stop" "speed 300"
static ssize_t motor_write(struct file *file, const char __user *buf, size_t len, loff_t *off)
{
    char cmd[32] = {0};

    if (len > sizeof(cmd) - 1)
        len = sizeof(cmd) - 1;

    if (copy_from_user(cmd, buf, len))
        return -EFAULT;

    if (strncmp(cmd, "start", 5) == 0) {
        motor_running = true;
        pr_info("[motor_demo] Motor started\n");
    } else if (strncmp(cmd, "stop", 4) == 0) {
        motor_running = false;
        pr_info("[motor_demo] Motor stopped\n");
    } else if (sscanf(cmd, "speed %d", &motor_speed) == 1) {
        pr_info("[motor_demo] Motor speed set to %d\n", motor_speed);
    } else {
        pr_info("[motor_demo] Unknown command: %s\n", cmd);
    }

    return len;
}

// 读取当前状态
static ssize_t motor_read(struct file *file, char __user *buf, size_t len, loff_t *off)
{
    char msg[64];
    int ret;

    if (*off > 0)
        return 0;

    ret = snprintf(msg, sizeof(msg),
                   "running=%d speed=%d\n", motor_running, motor_speed);

    if (copy_to_user(buf, msg, ret))
        return -EFAULT;

    *off = ret;
    return ret;
}

static struct file_operations fops = {
    .owner = THIS_MODULE,
    .write = motor_write,
    .read  = motor_read,
};

static int __init motor_init(void)
{
    alloc_chrdev_region(&dev_num, 0, 1, DEVICE_NAME);
    cdev_init(&motor_cdev, &fops);
    cdev_add(&motor_cdev, dev_num, 1);
    pr_info("[motor_demo] Module loaded. Device: /dev/motor_demo\n");
    return 0;
}

static void __exit motor_exit(void)
{
    cdev_del(&motor_cdev);
    unregister_chrdev_region(dev_num, 1);
    pr_info("[motor_demo] Module unloaded.\n");
}

MODULE_LICENSE("GPL");
MODULE_AUTHOR("hh learning");
MODULE_DESCRIPTION("A simple virtual motor driver");

module_init(motor_init);
module_exit(motor_exit);
