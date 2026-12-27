/* zl-power: zl-powerd ka CLI.  zl-power (halat) | zl-power screen on|off (root). Env: ZL_POWER_SOCK */
#include "zl_power.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv)
{
	char cmd[64], out[4096];
	if (argc == 1) snprintf(cmd, sizeof cmd, "STATUS");
	else if (argc == 3 && !strcmp(argv[1], "screen")) snprintf(cmd, sizeof cmd, "SCREEN %s", argv[2]);
	else { fprintf(stderr, "zl-power\nzl-power screen on|off\n"); return 2; }
	int e = zl_power_cmd(getenv("ZL_POWER_SOCK"), cmd, out, sizeof out);
	fputs(out, e ? stderr : stdout); if (out[0] && out[strlen(out) - 1] != '\n') fputc('\n', e ? stderr : stdout);
	return e ? 1 : 0;
}
