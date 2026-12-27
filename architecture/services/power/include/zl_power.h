/* zl_power.h: zl-powerd. RT CPUs ki bijli ka policy, kernel ke maujooda sysfs interfaces se (kernel
 * code nahi badalta):
 *   - jis RT CPU pe koi RT contract (zl-admitd) chal raha: gehri neend band (PM QoS resume latency
 *     "n/a", cpuidle ki gehri states disable) aur frequency sabse upar fix (cpufreq min = max)
 *   - contract nahi: sab wapas (kernel apne hisaab se sulaaye, frequency neeche aa sake) = battery
 *   - garmi: thermal zones padh ke throttling se pehle chetavni (zl-admitd 85 C pe soft apps kam karta)
 * Housekeeping CPUs ko nahi chhoota. Band hone pe har file ki purani value wapas.
 *
 * Control socket (SOCK_SEQPACKET, /run/zl/power.sock): STATUS (sab) | SCREEN on|off (root)
 */
#ifndef ZL_POWER_H
#define ZL_POWER_H
#include <stddef.h>
#define ZL_POWER_SOCK   "/run/zl/power.sock"
#define ZL_POWER_STATUS "/run/zl/power"
int zl_powerd_main(int argc, char **argv);
int zl_power_cmd(const char *sock, const char *cmd, char *out, size_t cap);
#endif
