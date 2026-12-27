/* zl-net: zl-netd ka CLI.
 *   zl-net                 halat (har interface: state, IP, gateway, DNS, lease)
 *   zl-net down IFACE | up IFACE | renew IFACE   (root)
 * Env: ZL_NET_SOCK */
#include "zl_net.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	const char *sock = getenv("ZL_NET_SOCK");
	char cmd[64], out[4096];
	if (argc == 1) snprintf(cmd, sizeof cmd, "STATUS");
	else if (argc == 3 && (!strcmp(argv[1], "down") || !strcmp(argv[1], "up") || !strcmp(argv[1], "renew"))) {
		snprintf(cmd, sizeof cmd, "%s %s", argv[1], argv[2]);
		for (char *c = cmd; *c && *c != ' '; c++) *c = (char)toupper((unsigned char)*c);
	} else { fprintf(stderr, "zl-net\nzl-net down|up|renew IFACE\n"); return 2; }
	int e = zl_net_cmd(sock, cmd, out, sizeof out);
	fputs(out, e ? stderr : stdout);
	if (out[0] && out[strlen(out) - 1] != '\n') fputc('\n', e ? stderr : stdout);
	return e ? 1 : 0;
}
