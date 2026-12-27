/* zl-cap: zl-capd ka chhota CLI.
 *   zl-cap request NODE [RATE_HZ]   token maango (test ke liye: token milta hai, phir chhod deta hai)
 *   zl-cap revoke UID [NODE]        user ne ijazat waapas li (root, verify socket)
 * Socket: env ZL_CAP_APP_SOCK / ZL_CAP_VERIFY_SOCK, warna /run/zl/cap.sock, /run/zl/cap-verify.sock
 */
#include "zl_cap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *app = getenv("ZL_CAP_APP_SOCK"), *ver = getenv("ZL_CAP_VERIFY_SOCK");
	if (!app) app = ZL_CAP_APP_SOCK;
	if (!ver) ver = ZL_CAP_VERIFY_SOCK;
	if (argc >= 3 && !strcmp(argv[1], "request")) {
		int fd; struct zl_cap_grant g; char why[160];
		int e = zl_cap_request(app, argv[2], 0, argc > 3 ? (uint32_t)atoi(argv[3]) : 0, &fd, &g, why, sizeof why);
		if (e) { printf("ERR %s: %s\n", strerror(-e), why); return 1; }
		printf("OK token %llu, %u Hz tak, muddat %u ms (0 = jab tak app)\n", (unsigned long long)g.token_id, g.max_rate_hz, g.expires_ms);
		close(fd);
		return 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "revoke")) {
		int n = 0;
		int e = zl_cap_revoke(ver, (uid_t)atoi(argv[2]), argc > 3 ? argv[3] : "", &n);
		if (e) { printf("ERR %s\n", strerror(-e)); return 1; }
		printf("OK %d token waapas\n", n);
		return 0;
	}
	fprintf(stderr, "use: zl-cap request NODE [RATE_HZ] | revoke UID [NODE]\n");
	return 2;
}
