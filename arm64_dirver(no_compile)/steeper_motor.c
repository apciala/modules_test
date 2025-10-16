#include <linux/module.h>
#include <linux/init.h>
#include <linux/gpio.h>
#include <linux/interrupt.h>
#include <linux/irq.h>
#include <linux/irqdomain.h>
#include <linux/i2c.h>
#include <linux/slab.h>
#ifdef CONFIG_OF_GPIO
#include <linux/of_platform.h>
#endif
#include <linux/of_gpio.h>
#include <linux/kernel.h>
#include <linux/delay.h>
#include <linux/workqueue.h>
#include <linux/kthread.h>
#include <linux/miscdevice.h>
#include <linux/types.h>
#include <linux/fs.h>
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/init.h>
#include <linux/cdev.h>
#include <linux/interrupt.h>
#include <linux/delay.h>
#include <linux/time.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <asm/uaccess.h>
#include <asm/io.h>
#include <linux/slab.h>
#include <asm/param.h>
#include <linux/platform_device.h>
#include <linux/hrtimer.h>
#include <linux/jiffies.h>
#include <linux/workqueue.h>

#define DRIVER_NAME     "motor"

#define DEFAULT_CLOCK_PERIODS    1000000000UL
#define DEFAULT_FREQUENCE    1000//Hz
#define DEFAULT_MICROS  8//细分数
#define DEFAULT_STEP_ANGLE    9//18  //步距角 1.8*10

typedef enum
{
    MODE_CONTINUOUS = 0,
    MODE_INTERRUPTED = 1,
}EN_MOTOR_MODE;

// int timer_period = 2000;
static struct delayed_work ms_queue_work;

struct motor_info_t {
    unsigned int step_gpio;
    unsigned int step_val;
    unsigned int dir_gpio;
    unsigned int en_gpio;
    unsigned int optocoupler_gpio;
    unsigned int frequency;
    unsigned int pulses;
    unsigned long duty_cycle;
    EN_MOTOR_MODE motor_mode;
    int irq;
    struct delayed_work work;
};

static struct hrtimer m_timer;
ktime_t m_kt;
int timer_counters = 0;

struct motor_info_t *g_pmotor_info = NULL;

static DECLARE_WAIT_QUEUE_HEAD(motor_stop_waitq);

static int motor_stop_trigger = 0;
static int motor_stop_state = 0;

typedef struct MOTOR_W_DATA{
    int data;
    int ex_data;
}MOTOR_W_DATA_T;

#define MOTOR_IOCTL_MAGIC            'x'
#define MOTOR_GET_DATA       _IOR(MOTOR_IOCTL_MAGIC, 1, MOTOR_W_DATA_T)
#define MOTOR_SET_WORKING    _IOW(MOTOR_IOCTL_MAGIC, 2, MOTOR_W_DATA_T)
#define MOTOR_SET_SPEED      _IOW(MOTOR_IOCTL_MAGIC, 3, MOTOR_W_DATA_T)
#define MOTOR_SET_ANGLE      _IOW(MOTOR_IOCTL_MAGIC, 4, MOTOR_W_DATA_T)
#define MOTOR_SET_DIR        _IOW(MOTOR_IOCTL_MAGIC, 5, MOTOR_W_DATA_T)
#define MOTOR_SET_MODE       _IOW(MOTOR_IOCTL_MAGIC, 6, MOTOR_W_DATA_T)

static int motor_open(struct inode *inode, struct file *filp)
{
    return 0;
}

int motor_release(struct inode *inode, struct file *filp)
{
    return 0;
}

/**
 * @brief 设置电机启停
 * 
 * @param w_data 
 * @return int 
 */
static int motor_set_working(struct MOTOR_W_DATA w_data)
{
    int val = !!w_data.data;
    gpio_set_value(g_pmotor_info->en_gpio, val);

    return 0;
}

/**
 * @brief 设置电机转向
 * 
 * @param w_data 
 * @return int 
 */
static int motor_set_dir(struct MOTOR_W_DATA w_data)
{
    int val = !!w_data.data;
    gpio_set_value(g_pmotor_info->dir_gpio, val);

    return 0;
}

/**
 * @brief 设置电机转角
 * 
 * @param w_data 
 * @return int 
 */
static int motor_set_angle(struct MOTOR_W_DATA w_data)
{
    if (NULL == g_pmotor_info)
    {
        printk("[%s:%d] wwm debug failed !\n", __func__, __LINE__);
        return -1;
    }
    g_pmotor_info->pulses = w_data.data*10*DEFAULT_MICROS/DEFAULT_STEP_ANGLE * 2;
    gpio_set_value(g_pmotor_info->en_gpio, 0);
    printk("[%s:%d] wwm debug pulses = %d\n", __func__, __LINE__, g_pmotor_info->pulses);
    
    return 0;
}

/**
 * @brief 设置电机转速(转/分钟)
 * 
 * @param w_data 
 * @return int 
 */
static int motor_set_speed(struct MOTOR_W_DATA w_data)
{   
    if (NULL == g_pmotor_info)
    {
        printk("[%s:%d] wwm debug failed !\n", __func__, __LINE__);
        return -1;
    } 
    g_pmotor_info->frequency = w_data.data * 360 / 60 * DEFAULT_MICROS * 10 / DEFAULT_STEP_ANGLE;
    g_pmotor_info->duty_cycle = DEFAULT_CLOCK_PERIODS / (g_pmotor_info->frequency*2);
    printk("[%s:%d] wwm debug frequency = %d, duty_cycle = %lu\n", __func__, __LINE__,
             g_pmotor_info->frequency,
             g_pmotor_info->duty_cycle);
    m_kt = ktime_set(0, g_pmotor_info->duty_cycle);
    return 0;
}

static int motor_set_mode(struct MOTOR_W_DATA w_data)
{
    int ret = -1;

    if (NULL == g_pmotor_info)
    {
        printk("[%s:%d] wwm debug failed !\n", __func__, __LINE__);
        return -1;
    }
    switch (w_data.data)
    {
        case MODE_CONTINUOUS:
        case MODE_INTERRUPTED:
            g_pmotor_info->motor_mode = w_data.data;
            ret = 0;
            break;
        
        default:
            break;
    }

    return ret;
}
static void moter_gen_pwm(void)
{
    if (0 == g_pmotor_info->step_val)
    {
        g_pmotor_info->step_val = 1;
    }
    else
    {
        g_pmotor_info->step_val = 0;
    }
    gpio_set_value(g_pmotor_info->step_gpio, g_pmotor_info->step_val);
}
/**
 * @brief 定时器回调函数
 * ktime_set(const long secs, const unsigned long nsecs)
 * @param pdata 
 * @return int 
 */
static enum hrtimer_restart hrtimer_handle(struct hrtimer *timer)
{
    /* 设置定时器超时时间 */ 
    timer_counters++;
    if (timer_counters % 500 == 0)
    {
        // printk("wwm debug -----> %s enter, timer_counters = %d\n", __func__, timer_counters);
        timer_counters = 0;        
    }

    // printk("wwm debug -----> %s enter\n", __func__);
    hrtimer_forward(timer, timer->base->get_time(), m_kt);
    // m_kt = ktime_set(0, g_pmotor_info->duty_cycle);
    // hrtimer_forward_now(timer, m_kt);
    if (MODE_CONTINUOUS == g_pmotor_info->motor_mode)
    {
        //连续转
        moter_gen_pwm();
    }
    else
    {
        //转到某个角度停下
        if (g_pmotor_info->pulses > 0)
        {
            g_pmotor_info->pulses--;

            moter_gen_pwm();

            if (0 == g_pmotor_info->pulses)
            {
                gpio_set_value(g_pmotor_info->en_gpio, 1);
                motor_stop_state = 1;
                motor_stop_trigger = 1;
                wake_up_interruptible(&motor_stop_waitq);
				printk("[%s:%d] wwm debug turning angles completed !\n", __func__, __LINE__);
            }
        }
    }
    /* 该参数重新启动定时器 */
    return HRTIMER_RESTART;
}

/**
 * @brief 初始化定时器
 * 
 */
static void motor_hrtimer_init(void)
{
    #ifdef DEFAULT_FREQUENCE
    g_pmotor_info->duty_cycle = DEFAULT_CLOCK_PERIODS / (DEFAULT_FREQUENCE*2);
    #else
    if (g_pmotor_info->frequency == 0)
    {
        g_pmotor_info->frequency = DEFAULT_FREQUENCE;
    }
    g_pmotor_info->duty_cycle = DEFAULT_CLOCK_PERIODS / (g_pmotor_info->frequency*2);
    #endif
    printk("wwm debug %s enter.\n", __func__);
    // m_kt = ktime_set(0, g_pmotor_info->duty_cycle);

    /* hrtimer定时器初始化 */
    hrtimer_init(&m_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
    m_timer.function = hrtimer_handle;
    // m_kt = ktime_set(1, 0);
    // m_kt = ktime_set(timer_period / 1000, (timer_period % 1000) * 1000000);
    m_kt = ktime_set(0, g_pmotor_info->duty_cycle);
    /* hrtimer启动 */
    // hrtimer_start(&m_timer, m_kt, HRTIMER_MODE_REL);
}

static long motor_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    // struct MOTOR_R_DATA data;
    struct MOTOR_W_DATA w_data;
    // mutex_lock(&gchip->i2c_lock);
    /*
#define MOTOR_GET_DATA       _IOR(MOTOR_IOCTL_MAGIC, 1, long)
#define MOTOR_SET_WORKING    _IOW(MOTOR_IOCTL_MAGIC, 2, long)
#define MOTOR_SET_SPEED      _IOW(MOTOR_IOCTL_MAGIC, 3, long)
#define MOTOR_SET_ANGLE      _IOW(MOTOR_IOCTL_MAGIC, 4, long)
#define MOTOR_SET_DIR        _IOW(MOTOR_IOCTL_MAGIC, 5, long)
#define MOTOR_SET_MODE       _IOW(MOTOR_IOCTL_MAGIC, 6, long)
    */
    printk("[%s: %d]MOTOR_GET_DATA = %lu\n", __func__, __LINE__, MOTOR_SET_WORKING);
    switch(cmd){
        case MOTOR_SET_WORKING:
            if(copy_from_user((void*)&w_data, (void __user*)arg, sizeof(struct MOTOR_W_DATA)))
            {
                printk("[%s:%d] MOTOR_SET_WORKING copy_from_user error\n", __func__, __LINE__);
                // mutex_unlock(&gchip->i2c_lock);
                return -EFAULT;
            }
            printk("[%s:%d] MOTOR_SET_WORKING-----> data = %d\n",  __func__, __LINE__, w_data.data);
            motor_set_working(w_data);
            break;

         case MOTOR_SET_DIR:
            if(copy_from_user((void*)&w_data, (void __user*)arg, sizeof(struct MOTOR_W_DATA)))
            {
                printk("[%s:%d] MOTOR_SET_DIR copy_from_user error\n", __func__, __LINE__);
                // mutex_unlock(&gchip->i2c_lock);
                return -EFAULT;
            }
            printk("[%s:%d] MOTOR_SET_DIR-----> data = %d\n",  __func__, __LINE__, w_data.data);
            motor_set_dir(w_data);
            break;

         case MOTOR_SET_ANGLE:
            if(copy_from_user((void*)&w_data, (void __user*)arg, sizeof(struct MOTOR_W_DATA)))
            {
                printk("[%s:%d] MOTOR_SET_ANGLE copy_from_user error\n", __func__, __LINE__);
                // mutex_unlock(&gchip->i2c_lock);
                return -EFAULT;
            }
            printk("[%s:%d] MOTOR_SET_ANGLE-----> data = %d\n",  __func__, __LINE__, w_data.data);
            motor_set_angle(w_data);
            break;

         case MOTOR_SET_SPEED:
            if(copy_from_user((void*)&w_data, (void __user*)arg, sizeof(struct MOTOR_W_DATA)))
            {
                printk("[%s:%d] MOTOR_SET_SPEED copy_from_user error\n", __func__, __LINE__);
                // mutex_unlock(&gchip->i2c_lock);
                return -EFAULT;
            }
            printk("[%s:%d] MOTOR_SET_SPEED-----> data = %d\n",  __func__, __LINE__, w_data.data);
            motor_set_speed(w_data);
            break;

        case MOTOR_SET_MODE:
             if(copy_from_user((void*)&w_data, (void __user*)arg, sizeof(struct MOTOR_W_DATA)))
            {
                printk("[%s:%d] MOTOR_SET_MODE copy_from_user error\n", __func__, __LINE__);
                // mutex_unlock(&gchip->i2c_lock);
                return -EFAULT;
            }
            printk("[%s:%d] MOTOR_SET_MODE-----> data = %d\n",  __func__, __LINE__, w_data.data);
            motor_set_mode(w_data);
            break;

        default:
            printk("MOTOR_ioctl cmd:0x%x error\n",cmd);
            break;    
    }
    // mutex_unlock(&gchip->i2c_lock);
    return 0;
}

#if 0
#ifdef CONFIG_COMPAT
/* ioctl - I/O control */
static long motor_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *arg64 = compat_ptr(arg);
	int result = 0;

	if (!file->f_op || !file->f_op->unlocked_ioctl) {
		printk(KERN_ERR "file->f_op or file->f_op->unlocked_ioctl is null\n");
		return -ENOTTY;
	}
    printk("[%s: %d]MOTOR_GET_DATA = %lu\n", __func__, __LINE__, MOTOR_SET_WORKING);    
	switch (cmd) {
	case MOTOR_SET_WORKING:
		if (file->f_op->unlocked_ioctl)
			result = file->f_op->unlocked_ioctl(file, MOTOR_SET_WORKING, (unsigned long)arg64);
		break;

	case MOTOR_SET_DIR:
		if (file->f_op->unlocked_ioctl)
			result = file->f_op->unlocked_ioctl(file, MOTOR_SET_DIR, (unsigned long)arg64);
		break;

	case MOTOR_SET_ANGLE:
		if (file->f_op->unlocked_ioctl)
			result = file->f_op->unlocked_ioctl(file, MOTOR_SET_ANGLE, (unsigned long)arg64);
		break;

	case MOTOR_SET_SPEED:
		if (file->f_op->unlocked_ioctl)
			result = file->f_op->unlocked_ioctl(file, MOTOR_SET_SPEED, (unsigned long)arg64);
		break;

	case MOTOR_SET_MODE:
		if (file->f_op->unlocked_ioctl)
			result = file->f_op->unlocked_ioctl(file, MOTOR_SET_MODE, (unsigned long)arg64);
		break;

	default:
        printk("[%s: %d]Unsupport cmd = %u\n", __func__, __LINE__, cmd);
		break;
	}

	return result;
}
#endif
#endif


static unsigned int motor_poll(struct file *filp, struct poll_table_struct *wait)  
{  
    unsigned int mask = 0;
    // printk("[%s:%d] enter.\n", __func__, __LINE__);
    poll_wait(filp, &motor_stop_waitq, wait);
    //set mask
    if(motor_stop_trigger)  {
        printk("[%s:%d] motor_stop_trigger.\n", __func__, __LINE__);
        mask |= POLLIN | POLLRDNORM;
    }
    // printk("[%s:%d] exit.\n", __func__, __LINE__);
    return mask;
}

static ssize_t motor_read(struct file *filp, char __user *buffer, size_t size, loff_t *off)  
{  
    size_t rel_size = 0;
    printk("[%s:%d] enter.\n", __func__, __LINE__);
    wait_event_interruptible(motor_stop_waitq, motor_stop_trigger);

    // if (motor_stop_trigger && size>=sizeof(int))
    // {
    //     *(int*)buffer = motor_stop_state;
    //     rel_size = sizeof(int);
    //     printk("[%s:%d] motor_stop_trigger.\n", __func__, __LINE__);
    // }
	rel_size = copy_to_user(buffer, &motor_stop_state, 4);
    motor_stop_state = 0;
    motor_stop_trigger = 0;
    printk("[%s:%d] copy_to_user[%lu]exit.\n", __func__, __LINE__, rel_size);
    return rel_size;
}

static struct file_operations motor_fops =
{
    .owner = THIS_MODULE,
    .open = motor_open,
	.read 			= motor_read,
    .poll 			= motor_poll,
    .release = motor_release,
    .unlocked_ioctl = motor_ioctl,
    // #ifdef CONFIG_COMPAT
    // .compat_ioctl = motor_compat_ioctl,
    // #endif
};

static struct miscdevice motor_dev = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "motor",
    .fops = &motor_fops,
};

static void motor_htimer_start(void)
{
    /* hrtimer启动 */
    printk("wwm debug %s enter.\n", __func__);
    hrtimer_start(&m_timer, m_kt, HRTIMER_MODE_REL);
}

static void motor_work_func(struct work_struct *work)
{
    printk("wwm debug %s enter.\n", __func__);
    motor_htimer_start();
}

static int motor_probe(struct platform_device *pdev)
{
    int ret = 0;
    int gpio;
    int enable_value = 0;
    enum of_gpio_flags flag;
    struct motor_info_t *pmotor_info;
    struct device_node *motor_node = pdev->dev.of_node;
    long delay = 0;

    printk("[%s: %d] wwm debug enter\n", __func__, __LINE__);
    pmotor_info = devm_kzalloc(&pdev->dev, sizeof(struct motor_info_t *), GFP_KERNEL);
    if (!pmotor_info)
    {
        dev_err(&pdev->dev, "devm_kzalloc failed!\n");
        return -ENOMEM;
    }

    // motor step gpio
    gpio = of_get_named_gpio_flags(motor_node, "motor-step-gpio", 0, &flag);
    if (!gpio_is_valid(gpio)) 
    {
        dev_err(&pdev->dev, "motor-step-gpio: %d is invalid\n", gpio);
        return -ENODEV;
    }

    if (gpio_request(gpio, "motor-step-gpio"))
    {
        dev_err(&pdev->dev, "motor-step: %d request failed!\n", gpio);
        gpio_free(gpio);
        return -ENODEV;
    }

    pmotor_info->step_gpio = gpio;
    enable_value = (flag == OF_GPIO_ACTIVE_LOW) ? 0:1;
    gpio_direction_output(gpio, enable_value);
    printk("motor-step-gpio output: %d\n", enable_value);

    // motor dir gpio
    gpio = of_get_named_gpio_flags(motor_node, "motor-dir-gpio", 0, &flag);
    if (!gpio_is_valid(gpio))
    {
        dev_err(&pdev->dev, "motor-dir-gpio: %d is invalid\n", gpio);
        return -ENODEV;
    }

    if (gpio_request(gpio, "motor-dir-gpio"))
    {
        dev_err(&pdev->dev, "motor-dir-gpio: %d request failed!\n", gpio);
        gpio_free(gpio);
        return -ENODEV;
    }

    pmotor_info->dir_gpio = gpio;
    enable_value = (flag == OF_GPIO_ACTIVE_LOW) ? 0:1;
    gpio_direction_output(gpio, enable_value);

    // motor en gpio
    gpio = of_get_named_gpio_flags(motor_node, "motor-en-gpio", 0, &flag);
    if (!gpio_is_valid(gpio))
    {
        dev_err(&pdev->dev, "motor-en-gpio: %d is invalid\n", gpio);
        return -ENODEV;
    }

    if (gpio_request(gpio, "motor-en-gpio"))
    {
        dev_err(&pdev->dev, "motor-en-gpio: %d request failed!\n", gpio);
        gpio_free(gpio);
        return -ENODEV;
    }

    pmotor_info->en_gpio = gpio;
    enable_value = (flag == OF_GPIO_ACTIVE_LOW) ? 0:1;
    gpio_direction_output(gpio, enable_value);

    pmotor_info->motor_mode = MODE_CONTINUOUS; //电机连续转
    platform_set_drvdata(pdev, pmotor_info);
    g_pmotor_info = pmotor_info;
    

    motor_hrtimer_init();
    // _hrtimer_init();

    INIT_DELAYED_WORK(&ms_queue_work, motor_work_func);//创建工作队列

    ret = misc_register(&motor_dev);
     if (ret != 0)
    {
        printk("%s--> misc_register failed, ret = %d\n", __func__, ret);
        return ret;
    }

    delay = 10000;
    schedule_delayed_work(&ms_queue_work, delay); //设定delay时间后再次执行这个函数
    printk("[%s: %d] wwm debug ok\n", __func__, __LINE__);
    return 0;
}

static int motor_remove(struct platform_device *pdev)
{
    return 0;
}

static struct of_device_id motor_match_table[] = {
        { .compatible = "stepper-motor",},
        {},
};
 
static struct platform_driver motor_driver = {
    .driver = {
            .name = "motor",
            .owner = THIS_MODULE,
            .of_match_table = motor_match_table,
    },
    .probe = motor_probe,
    .remove = motor_remove,
};

static int motor_init(void)
{
    return platform_driver_register(&motor_driver);
}

// module_init(motor_init);
late_initcall(motor_init);
static void motor_exit(void)
{
    platform_driver_unregister(&motor_driver);
}
module_exit(motor_exit);
 
MODULE_DESCRIPTION("wuweiming motor GPIO support driver");
MODULE_LICENSE("GPL");