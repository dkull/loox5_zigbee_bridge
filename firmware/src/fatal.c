/* Crash policy: log, stay reachable, then restart. */
#include <zephyr/fatal.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/reboot.h>

/* Long enough to read the crash log. */
#define RESTART_DELAY K_SECONDS(10)

static void restart(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	sys_reboot(SYS_REBOOT_COLD);
}

K_TIMER_DEFINE(restart_timer, restart, NULL);

/* Returning lets the kernel drop the thread. */
void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
	ARG_UNUSED(reason);
	ARG_UNUSED(esf);
	k_timer_start(&restart_timer, RESTART_DELAY, K_NO_WAIT);
}
