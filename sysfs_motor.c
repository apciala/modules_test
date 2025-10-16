#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/sysfs.h>
#include <linux/kobject.h>
#include <linux/stat.h>

static int motor_speed = 0;
static bool motor_running = false;
static struct kobject *motor_kobj;

// 读取 running
static ssize_t running_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
    return sprintf(buf, "%d\n", motor_running);
}

// 写入 running
static ssize_t running_store(struct kobject *kobj, struct kobj_attribute *attr,
                             const char *buf, size_t count)
{
    int val;
    if (kstrtoint(buf, 10, &val))
        return -EINVAL;

    motor_running = (val != 0);
    pr_info("[motor_demo] Motor %s\n", motor_running ? "started" : "stopped");
    return count;
}

// 读取 speed
static ssize_t speed_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
    return sprintf(buf, "%d\n", motor_speed);
}

// 写入 speed
static ssize_t speed_store(struct kobject *kobj, struct kobj_attribute *attr,
                           const char *buf, size_t count)
{
    int val;
    if (kstrtoint(buf, 10, &val))
        return -EINVAL;

    motor_speed = val;
    pr_info("[motor_demo] Motor speed set to %d\n", motor_speed);
    return count;
}

// 定义属性（注意：这里权限安全设置为 0644）
static struct kobj_attribute running_attr = __ATTR(running, 0644, running_show, running_store);
static struct kobj_attribute speed_attr   = __ATTR(speed,   0644, speed_show,   speed_store);

static int __init motor_init(void)
{
    int ret;

    motor_kobj = kobject_create_and_add("motor_demo", kernel_kobj);
    if (!motor_kobj)
        return -ENOMEM;

    ret = sysfs_create_file(motor_kobj, &running_attr.attr);
    if (ret)
        goto err_out;

    ret = sysfs_create_file(motor_kobj, &speed_attr.attr);
    if (ret)
        goto err_out;

    // 动态修改权限为 0666
    sysfs_chmod_file(motor_kobj, &running_attr.attr, 0666);
    sysfs_chmod_file(motor_kobj, &speed_attr.attr,   0666);

    pr_info("[motor_demo] sysfs node created at /sys/kernel/motor_demo\n");
    return 0;

err_out:
    kobject_put(motor_kobj);
    return ret;
}

static void __exit motor_exit(void)
{
    if (motor_kobj) {
        sysfs_remove_file(motor_kobj, &running_attr.attr);
        sysfs_remove_file(motor_kobj, &speed_attr.attr);
        kobject_put(motor_kobj);
    }
    pr_info("[motor_demo] sysfs node removed.\n");
}

MODULE_LICENSE("GPL");
MODULE_AUTHOR("hh learning");
MODULE_DESCRIPTION("Motor demo using sysfs with auto chmod 0666");

module_init(motor_init);
module_exit(motor_exit);
