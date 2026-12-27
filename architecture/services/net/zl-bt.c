/* zl-bt: zl-btd ka CLI.
 *   zl-bt                    halat aur mile hue devices
 *   zl-bt power on|off | name NAAM | discoverable on|off | scan | scan-stop   (root)
 * Env: ZL_BT_SOCK */
#include "zl_bt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	char cmd[300], out[8192];
	if (argc == 1) snprintf(cmd, sizeof cmd, "STATUS");
	else if (argc == 3 && !strcmp(argv[1], "power")) snprintf(cmd, sizeof cmd, "POWER %s", argv[2]);
	else if (argc == 3 && !strcmp(argv[1], "discoverable")) snprintf(cmd, sizeof cmd, "DISCOVERABLE %s", argv[2]);
	else if (argc >= 3 && !strcmp(argv[1], "name")) { int o = snprintf(cmd, sizeof cmd, "NAME"); for (int i = 2; i < argc && o < (int)sizeof cmd; i++) o += snprintf(cmd + o, sizeof cmd - (size_t)o, " %s", argv[i]); }
	else if (argc == 2 && !strcmp(argv[1], "scan")) snprintf(cmd, sizeof cmd, "SCAN");
	else if (argc == 2 && !strcmp(argv[1], "scan-stop")) snprintf(cmd, sizeof cmd, "SCAN_STOP");
	else { fprintf(stderr, "zl-bt\nzl-bt power on|off | name NAAM | discoverable on|off | scan | scan-stop\n"); return 2; }
	int e = zl_bt_cmd(getenv("ZL_BT_SOCK"), cmd, out, sizeof out);
	fputs(out, e ? stderr : stdout);
	if (out[0] && out[strlen(out) - 1] != '\n') fputc('\n', e ? stderr : stdout);
	return e ? 1 : 0;
}
