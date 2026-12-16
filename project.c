#include <linux/init.h>
#include <linux/module.h>
#include <linux/types.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/errno.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <linux/ioport.h>
#include <asm/io.h>
#include <linux/interrupt.h>
#include <linux/gpio.h>
#include <linux/pwm.h>
#include <linux/spinlock.h>

#include "my_ioctl.h"

#define MAX_BUF 26

static unsigned int device_major = 120;
static unsigned int device_minor_start = 4;
static unsigned int device_minor_count = 1;
static dev_t devt;
static struct cdev *my_cdev;

#define RP1_PERI_BASE		0x1f00000000UL
#define TRIG_GPIO		27
#define LED_GPIO		17

/* IO_BANK0 */
#define IO_PHY_BASE		(RP1_PERI_BASE + 0xd0000)
#define IO_PHY_SIZE		0x100
#define IO_GPIOn_CTRL(n)	(0x004 + (n) * 8)

/* SYS_RIO0 */
#define RIO_PHY_BASE		(RP1_PERI_BASE + 0xe0000)
#define RIO_PHY_SIZE		0x4000
#define RIO_SET_OUT		0x2000
#define RIO_SET_OE		0x2004
#define RIO_CLR_OUT		0x3000
#define RIO_CLR_OE		0x3004

/* PADS_BANK0 */
#define PADS_PHY_BASE		(RP1_PERI_BASE + 0xf0000)
#define PADS_PHY_SIZE		0x100
#define PADS_GPIOn(n)		(0x04 + (n) * 4)

#define CONF_REQUEST_MEM_REGION_EN 0

static volatile unsigned long io_base;
static volatile unsigned long rio_base;
static volatile unsigned long pads_base;
#if CONF_REQUEST_MEM_REGION_EN
static struct resource *io_mem;
static struct resource *rio_mem;
static struct resource *pads_mem;
#endif

#define GPIO_BASE 569
#define GPIO_ECHO 20
#define GPIO_KEY 16
int irq_key, irq_hcsr04;
static int irq_key_enabled = 0, irq_hcsr04_enabled = 0;

#include <linux/platform_device.h>
#define HCSR04_DEVICE_NAME "my_hcsr04"
#define BUZZER_DEVICE_NAME "my_buzzer"

#include <linux/version.h>
#include <linux/mod_devicetable.h>
#include <linux/property.h>

static resource_size_t io_phy_base;
static resource_size_t io_phy_size;
static resource_size_t rio_phy_base;
static resource_size_t rio_phy_size;
static resource_size_t pads_phy_base;
static resource_size_t pads_phy_size;
static int irq;

#include <linux/sched.h>
#include <linux/wait.h>
static DECLARE_WAIT_QUEUE_HEAD(key_waitqueue);
static DECLARE_WAIT_QUEUE_HEAD(hcsr04_waitqueue);
static DECLARE_WAIT_QUEUE_HEAD(dist_waitqueue);
static int key_flag, hcsr04_flag;
static int key_isr_count, hcsr04_isr_count;
static int dist_us;
static int dist_scale_num;
static int dist_flag;
static int record_enabled;

static struct pwm_device *buzzer_pwm;

spinlock_t my_spinlock;

static int buzzer_on(int freq)
{
	struct pwm_state state;

	if(freq <= 0) {
		return -EINVAL;
	}

	pwm_init_state(buzzer_pwm, &state);
	state.period = NSEC_PER_SEC / freq;
	state.duty_cycle = state.period / 2;
	state.enabled = true;

	return pwm_apply_might_sleep(buzzer_pwm, &state);
}

static void buzzer_off(void)
{
	struct pwm_state state;

	pwm_init_state(buzzer_pwm, &state);
	state.duty_cycle = 0;
	state.enabled = false;
	pwm_apply_might_sleep(buzzer_pwm, &state);
}

static void hcsr04_init(void)
{
	iowrite32((0x1 << TRIG_GPIO), (void *)(rio_base + RIO_CLR_OUT));
	iowrite32((0x1 << TRIG_GPIO), (void *)(rio_base + RIO_SET_OE));
	iowrite32((ioread32((void *)(io_base + IO_GPIOn_CTRL(TRIG_GPIO))) & ~((0xf << 12) | (0x1f << 0))) | (0x5 << 0), (void *)(io_base + IO_GPIOn_CTRL(TRIG_GPIO)));
	iowrite32((ioread32((void *)(pads_base + PADS_GPIOn(TRIG_GPIO))) & ~(0x1 << 7)) | (0x1 << 6), (void *)(pads_base + PADS_GPIOn(TRIG_GPIO)));
}

static void hcsr04_trig_high(void)
{
	iowrite32((0x1 << TRIG_GPIO), (void *)(rio_base + RIO_SET_OUT));
}

static void hcsr04_trig_low(void)
{
	iowrite32((0x1 << TRIG_GPIO), (void *)(rio_base + RIO_CLR_OUT));
}

static void hcsr04_interrupt_init(void)
{
	iowrite32((ioread32((void *)(pads_base + PADS_GPIOn(GPIO_ECHO))) & ~(0x3 << 2)) | (0x1 << 6), (void *)(pads_base + PADS_GPIOn(GPIO_ECHO)));
}

static void led_init(void)
{
	iowrite32((0x1 << LED_GPIO), (void *)(rio_base + RIO_CLR_OUT));
	iowrite32((0x1 << LED_GPIO), (void *)(rio_base + RIO_SET_OE));
	iowrite32((ioread32((void *)(io_base + IO_GPIOn_CTRL(LED_GPIO))) & ~((0xf << 12) | (0x1f << 0))) | (0x5 << 0), (void *)(io_base + IO_GPIOn_CTRL(LED_GPIO)));
	iowrite32((ioread32((void *)(pads_base + PADS_GPIOn(LED_GPIO))) & ~(0x1 << 7)) | (0x1 << 6), (void *)(pads_base + PADS_GPIOn(LED_GPIO)));
}

static void led_on(void)
{
	iowrite32((0x1 << LED_GPIO), (void *)(rio_base + RIO_SET_OUT));
}

static void led_off(void)
{
	iowrite32((0x1 << LED_GPIO), (void *)(rio_base + RIO_CLR_OUT));
}

static void key_interrupt_init(void)
{
	iowrite32((ioread32((void *)(pads_base + PADS_GPIOn(GPIO_KEY))) & ~(0x3 << 2)) | (0x1 << 6), (void *)(pads_base + PADS_GPIOn(GPIO_KEY)));
}

static long device_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	int ret = 0;
	unsigned long flags;

	printk("devtest: device_ioctl (minor = %d)\n", iminor(filp->f_path.dentry->d_inode));
	switch(cmd) {
		case MY_IOCTL_CMD_RECORD_ON:
			spin_lock_irqsave(&my_spinlock, flags);
			record_enabled = 1;
			dist_flag = 0;
			spin_unlock_irqrestore(&my_spinlock, flags);		
			break;
		case MY_IOCTL_CMD_RECORD_OFF:
			spin_lock_irqsave(&my_spinlock, flags);
			record_enabled = 0;
			dist_flag = 0;
			spin_unlock_irqrestore(&my_spinlock, flags);
			break;

		default:
			printk("devtest: unknown command\n");
			ret = -EINVAL;
			break;
	}

	return ret;
}

static ssize_t device_read(struct file *filp, char __user *buf, size_t count, loff_t *f_pos)
{
	int ret;
	unsigned long flags;
	int data;
	int r_e;

	ret = wait_event_interruptible(dist_waitqueue, dist_flag != 0);
	if (ret)	return ret;

	spin_lock_irqsave(&my_spinlock, flags);
	data = dist_scale_num;
	dist_flag = 0;
	r_e = record_enabled;
	spin_unlock_irqrestore(&my_spinlock, flags);

	if(r_e) {
		if (copy_to_user(__user buf, &data, sizeof(data))) {
			return -EFAULT;
		}
	}


	printk("devtest: device_read (minor = %d)\n", iminor(filp->f_path.dentry->d_inode));
	
	return sizeof(data);
}

static ssize_t device_write(struct file *filp, const char __user *buf, size_t count, loff_t *f_pos)
{
	printk("devtest: device_write (minor = %d)\n", iminor(filp->f_path.dentry->d_inode));
	return 0;
}

static int device_open(struct inode *inode, struct file *filp)
{
	printk("devtest: device_open (minor = %d)\n", iminor(inode));
	return 0;
}

static int device_release(struct inode *inode, struct file *filp)
{
	printk("devtest: device_release\n");
	return 0;
}



static const struct file_operations my_fops = {
	.owner = THIS_MODULE,
	.open = device_open,
	.release = device_release,
	.read = device_read,
	.write = device_write,
	.unlocked_ioctl = device_ioctl,
};

irqreturn_t key_isr(int irq, void *dev_id)
{
	key_isr_count++;

	if(key_isr_count % 2 == 1) {	// 누를 때 (falling edge)
		led_on();

		key_flag = 0;

		printk("devtest: key_isr(): key_isr_count = %d\n", key_isr_count);

		return IRQ_WAKE_THREAD;
	}
	else {					// 뗄 때 (rising edge)
		led_off();
		key_flag = 1;
		wake_up_interruptible(&key_waitqueue);

		printk("devtest: key_isr(): key_isr_count = %d\n", key_isr_count);
		
		key_isr_count = 0;
		return IRQ_HANDLED;
	}
}

irqreturn_t thread_fn(int irq, void *dev_id) {
	printk("thread_fn() called\n");

	// hcsr04_flag를 0으로 초기화 및 기타 변수 초기화 (구현 필요)
	hcsr04_isr_count = 0;
	hcsr04_flag = 0;
	// 10us 이상 트리거 신호를 high로 유지한 후 low로 전환 (구현 필요)
	hcsr04_trig_high();
	usleep_range(10, 20);
	hcsr04_trig_low();

	// Interruptible sleep 상태에서 hcsr04_flag가 0이 아닌 경우까지 대기
	// 인터럽트 핸들러에서 hcsr04_flag를 1로 설정하고 wake_up_interruptible(&hcsr04_waitqueue);를 호출하면 깨어남
	
	printk("devtest: waiting hcsr04 event\n");
	if (wait_event_interruptible(hcsr04_waitqueue, hcsr04_flag != 0)) {
		printk("devtest: interrupted\n");
		return -ERESTARTSYS;
	}
	printk("devtest: awoken!\n");

	static const int scale[] = { 262, 294, 330, 349, 392, 440, 494, 523, 587, 659, 698, 784, 880, 988, 1046 };
	unsigned long flags;

	spin_lock_irqsave(&my_spinlock, flags);
	dist_scale_num = dist_us/250;
	dist_flag = 1;
	spin_unlock_irqrestore(&my_spinlock, flags);
	wake_up_interruptible(&dist_waitqueue);

	buzzer_on(scale[dist_scale_num]);

	if (wait_event_interruptible(key_waitqueue, key_flag != 0)) {
		printk("devtest: interrupted\n");
		return -ERESTARTSYS;
	}
	buzzer_off();
	key_isr_count = 0;
	printk("distance is %d us (%dcm)\n", dist_us, dist_us/58);

	return IRQ_HANDLED;
}

irqreturn_t hcsr04_isr(int irq, void *dev_id)
{
	/* Implement code */

	// 필요한 변수 선언 (구현 필요)
	static ktime_t t1, t2;

	// 인터럽트 발생 시 isr_count를 1 증가시킴
	hcsr04_isr_count++;

	// isr_count를 보고 rising edge인지 falling edge인지 판단하고, 측정 시작/종료 및 거리 계산 수행 (구현 필요)
	// 참고: ktime_get() 함수를 사용하여 현재 시간을 가져올 수 있음
	// 참고: hcsr04_flag를 1로 설정하고 wake_up_interruptible(&hcsr04_waitqueue);를 호출하여 대기 중인 프로세스를 깨움

	if(hcsr04_isr_count % 2 == 1) {	// Rising edge
		t1 = ktime_get();
	}
	else {	// Falling edge
		unsigned long flags;

		t2 = ktime_get();

		spin_lock_irqsave(&my_spinlock, flags);
		dist_us = ktime_to_us(ktime_sub(t2, t1));
		hcsr04_flag = 1;
		spin_unlock_irqrestore(&my_spinlock, flags);

		wake_up_interruptible(&hcsr04_waitqueue);
	}

	printk("devtest: hcsr04_isr(): isr_count = %d\n", hcsr04_isr_count);

	return IRQ_HANDLED;
}

static const struct of_device_id my_hcsr04_of_match[] = {
	{ .compatible = "my-hcsr04", },
	{ },
};
MODULE_DEVICE_TABLE(of, my_hcsr04_of_match);

static const struct of_device_id my_buzzer_of_match[] = {
	{ .compatible = "my-buzzer", },
	{ },
};
MODULE_DEVICE_TABLE(of, my_buzzer_of_match);

static int driver_probe(struct platform_device *pdev)
{
	int ret;
	struct resource *res;

	printk("devtest: device_init\n");

	devt = MKDEV(device_major, device_minor_start);
	ret = register_chrdev_region(devt, device_minor_count, "my_device");
	if(ret < 0) {
		printk("devtest: can't get major %d\n", device_major);
		goto err0;
	}

	my_cdev = cdev_alloc();
	my_cdev->ops = &my_fops;
	my_cdev->owner = THIS_MODULE;
	ret = cdev_add(my_cdev, devt, device_minor_count);
	if(ret) {
		printk("devtest: can't add device %d\n", devt);
		goto err1;
	}

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res) {
		printk("devtest: can't allocate resource\n");
		ret = -ENODEV;
		goto err9;
	}
	io_phy_base = res->start;
	io_phy_size = res->end - res->start;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 1);
	if (!res) {
		printk("devtest: can't allocate resource\n");
		ret = -ENODEV;
		goto err9;
	}
	rio_phy_base = res->start;
	rio_phy_size = res->end - res->start;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 2);
	if (!res) {
		printk("devtest: can't allocate resource\n");
		ret = -ENODEV;
		goto err9;
	}
	pads_phy_base = res->start;
	pads_phy_size = res->end - res->start;

	irq = platform_get_irq(pdev, 0);
	if (irq <= 0) {
		printk("devtest: can't find IRQ\n");
		ret = -ENODEV;
		goto err9;
	}

#if CONF_REQUEST_MEM_REGION_EN
	io_mem = request_mem_region(io_phy_base, io_phy_size, "io");
	if (io_mem == NULL) {
		printk("devtest: failed to get memory region\n");
		ret = -EIO;
		goto err2;
	}

	rio_mem = request_mem_region(rio_phy_base, rio_phy_size, "rio");
	if (rio_mem == NULL) {
		printk("devtest: failed to get memory region\n");
		ret = -EIO;
		goto err3;
	}

	pads_mem = request_mem_region(pads_phy_base, pads_phy_size, "pads");
	if (pads_mem == NULL) {
		printk("devtest: failed to get memory region\n");
		ret = -EIO;
		goto err4;
	}
#endif

	io_base = (unsigned long)ioremap(io_phy_base, io_phy_size);
	if (io_base == 0) {
		printk("devtest: ioremap error\n");
		ret = -EIO;
		goto err5;
	}

	rio_base = (unsigned long)ioremap(rio_phy_base, rio_phy_size);
	if (rio_base == 0) {
		printk("devtest: ioremap error\n");
		ret = -EIO;
		goto err6;
	}

	pads_base = (unsigned long)ioremap(pads_phy_base, pads_phy_size);
	if (pads_base == 0) {
		printk("devtest: ioremap error\n");
		ret = -EIO;
		goto err7;
	}

	led_init();
	spin_lock_init(&my_spinlock);

	key_interrupt_init();
	irq_key = gpio_to_irq(GPIO_BASE + GPIO_KEY);
	if(request_threaded_irq(irq_key, key_isr, thread_fn, IRQF_TRIGGER_FALLING | IRQF_TRIGGER_RISING, "key_int", NULL)) {
		printk("devtest: IRQ %d is not free\n", irq_key);
		ret = -EIO;
		goto err8;
	}
	printk("devtest: IRQ %d is enabled\n", irq_key);
	irq_key_enabled = 1;

	hcsr04_init();
	hcsr04_interrupt_init();

	irq_hcsr04 = irq;
	if(request_irq(irq_hcsr04, hcsr04_isr, 0, "hcsr04_int", NULL)) {
		printk("devtest: IRQ %d is not free\n", irq_hcsr04);
		ret = -EIO;
		goto err8;
	}
	printk("devtest: IRQ %d is enabled\n", irq_hcsr04);
	irq_hcsr04_enabled = 1;

	return 0;
err8:
	iounmap((void *)pads_base);
err7:
	iounmap((void *)rio_base);
err6:
	iounmap((void *)io_base);
err5:

#if CONF_REQUEST_MEM_REGION_EN
	release_mem_region(pads_phy_base, pads_phy_size);
err4:
	release_mem_region(rio_phy_base, rio_phy_size);
err3:
	release_mem_region(io_phy_base, io_phy_size);
err2:
#endif

err9:
	cdev_del(my_cdev);
err1:
	unregister_chrdev_region(devt, device_minor_count);
err0:
	return ret;
}

static int driver_remove(struct platform_device *pdev)
{
	printk("devtest: device_exit\n");

	hcsr04_flag = 1;
	key_flag = 1;
	wake_up_interruptible(&hcsr04_waitqueue);
	wake_up_interruptible(&key_waitqueue);

	if(irq_key_enabled) {
		free_irq(irq_key, NULL);
		irq_key_enabled = 0;
	}
	if(irq_hcsr04_enabled) {
		free_irq(irq_hcsr04, NULL);
		irq_hcsr04_enabled = 0;
	}

	iounmap((void *)pads_base);
	iounmap((void *)rio_base);
	iounmap((void *)io_base);

#if CONF_REQUEST_MEM_REGION_EN
	release_mem_region(pads_phy_base, pads_phy_size);
	release_mem_region(rio_phy_base, rio_phy_size);
	release_mem_region(io_phy_base, io_phy_size);
#endif

	cdev_del(my_cdev);
	unregister_chrdev_region(devt, device_minor_count);

	return 0;
}

static int driver_suspend(struct platform_device *pdev, pm_message_t pm)
{
	return 0;
}

static int driver_resume(struct platform_device *pdev)
{
	return 0;
}

static int buzzer_probe(struct platform_device *pdev)
{
	{
		struct device *dev = &pdev->dev;

		buzzer_pwm = pwm_get(dev, NULL);
		if (IS_ERR(buzzer_pwm)) {
			printk("devtest: can't get PWM\n");
			return PTR_ERR(buzzer_pwm);
		}
	}

	buzzer_off();

	return 0;
}

static int buzzer_remove(struct platform_device *pdev)
{
	printk("devtest: device_exit\n");

	buzzer_off();
	pwm_put(buzzer_pwm);

	return 0;
}

static int buzzer_suspend(struct platform_device *pdev, pm_message_t pm)
{
	return 0;
}

static int buzzer_resume(struct platform_device *pdev)
{
	return 0;
}

static struct platform_driver my_platform_driver = {
	.probe          = driver_probe,
	.remove         = driver_remove,
	.suspend        = driver_suspend,
	.resume         = driver_resume,
	.driver         = {
		.name   = HCSR04_DEVICE_NAME,
		.owner  = THIS_MODULE,
		.of_match_table = my_hcsr04_of_match,
	},
};

static struct platform_driver buzzer_platform_driver = {
	.probe			= buzzer_probe,
	.remove			= buzzer_remove,
	.suspend		= buzzer_suspend,
	.resume			= buzzer_resume,
	.driver			= {
		.name 	= BUZZER_DEVICE_NAME,
		.owner	= THIS_MODULE,
		.of_match_table = my_buzzer_of_match,
	},
};

static int __init platform_device_init(void)
{
	int ret;

	printk("devtest: platform_device_init\n");

	ret = platform_driver_register(&my_platform_driver);
	if(ret) {
		printk("platform_driver_register failed (ret=%d)\n", ret);
		return ret;
	}

	ret = platform_driver_register(&buzzer_platform_driver);
	if(ret) {
		platform_driver_unregister(&my_platform_driver);
		printk("platform_driver_register failed (ret=%d)\n", ret);
		return ret;
	}

	return 0;
}

static void __exit platform_device_exit(void)
{
	printk("devtest: platform_device_exit\n");

	platform_driver_unregister(&buzzer_platform_driver);
	platform_driver_unregister(&my_platform_driver);
}

module_init(platform_device_init);
module_exit(platform_device_exit);

MODULE_LICENSE("GPL");
