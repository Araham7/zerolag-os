// zl_service.h: zl-init ke saath chalne wali service ke liye chhota helper (header-only, C)
//
// Manifest mein [budget] after_ready = true ho to zl-init service ko pehle normal scheduler pe
// chalata hai. Service apni taiyaari kare (config, buffers, threads), phir zl_service_ready()
// bulaye. Tab zl-init us thread pe DL/FIFO budget lagata hai, to startup budget mein nahi ginta.
//
//   int main(void) {
//       setup();                 // load, allocate, open devices
//       zl_service_ready();      // [memory] lock = true ho to yahan mlockall bhi
//       for (;;) { work(); sched_yield(); }   // DL: har period ka kaam
//   }
//
// Budget us thread pe lagta hai jo zl_service_ready() bulata hai (apna RT thread).
// zl-init ke bina chalao (ZL_READY_FD nahi) to ye kuch nahi karta, 0 deta hai.
#ifndef ZL_SERVICE_H
#define ZL_SERVICE_H
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

static inline int zl_service_ready(void)
{
	const char *lock = getenv("ZL_MEMORY_LOCK");
	if (lock && !strcmp(lock, "1") && mlockall(MCL_CURRENT | MCL_FUTURE))
		return -errno;              // lock nahi hua: zl-init ko ready mat bhejo, service khud dekhe
	const char *fds = getenv("ZL_READY_FD");
	if (!fds) return 0;
	int fd = atoi(fds);
	char msg[32];
	int n = snprintf(msg, sizeof(msg), "ready %ld\n", (long)syscall(SYS_gettid));
	ssize_t w = write(fd, msg, n);
	close(fd);
	return w == n ? 0 : -EIO;
}
#endif
