/* zl-flutter: Flutter ka apna chhota embedder, seedha zl-display pe (koi Wayland/X nahi).
 *
 *   zl-flutter --assets DIR/flutter_assets --icu icudtl.dat [--size WxH]
 *
 * Flutter engine (libflutter_engine.so, BSD license, build ke waqt fetch-flutter.sh se aata hai)
 * software renderer se har frame ek BGRA buffer deta hai (raster thread pe). Hum use ek staging
 * copy mein rakhte hain aur main thread khaali zl-display buffer mein daal ke COMMIT karta hai,
 * taaki socket sirf ek thread se chale. Touch zl-display ke INPUT se Flutter pointer event banta hai.
 * Platform task runner apna hai: Flutter ke platform tasks bhi isi main loop mein chalte hain.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include "flutter_embedder.h"
#include "zl/display.h"

static struct zl_display dpy;
static struct zl_surface surf;
static FlutterEngine engine;
static pthread_t main_thread;
static int wake_fd = -1;

/* Raster thread -> main thread: sabse naya frame. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t *stage;              /* w*h pixels */
static int stage_ready;
static uint64_t stage_input_ts;
static uint64_t last_input_ts;       /* aakhri touch ka compositor timestamp */
static unsigned frames_sent;

/* Vsync: engine "agla frame kab?" poochta hai (vsync_callback, kisi bhi thread se). Hum jawab tab
 * dete hain jab pichhla frame screen pe aa chuka ho (zl-display FRAME_DONE), taaki Flutter
 * compositor ke asli flip ke saath chale. */
static intptr_t vsync_baton;          /* 0 = koi sawal nahi */
static int frame_in_flight;           /* commit kiya, FRAME_DONE abhi nahi aaya */
static uint64_t commit_ns;

/* ---- platform task runner (chhoti time-sorted list) ---- */
struct task { FlutterTask t; uint64_t when; };
static struct task *tasks; static size_t ntasks, cap;

static void wake(void) { uint64_t one = 1; (void)!write(wake_fd, &one, sizeof one); }

static bool on_main(void *ud) { (void)ud; return pthread_equal(pthread_self(), main_thread); }

static void post_task(FlutterTask t, uint64_t target_ns, void *ud)
{
	(void)ud;
	pthread_mutex_lock(&lock);
	if (ntasks == cap) { cap = cap ? cap * 2 : 64; tasks = realloc(tasks, cap * sizeof *tasks); }
	tasks[ntasks++] = (struct task){ t, target_ns };   /* FlutterEngineGetCurrentTime = monotonic ns */
	pthread_mutex_unlock(&lock);
	wake();
}

/* Jo tasks ka time aa gaya unhe chalao; agle task tak kitna (ms) rukna hai, -1 = koi nahi. */
static int run_due_tasks(void)
{
	for (;;) {
		uint64_t now = FlutterEngineGetCurrentTime(), next = UINT64_MAX;
		struct task due = { 0 }; int found = 0;
		pthread_mutex_lock(&lock);
		for (size_t i = 0; i < ntasks; i++) {
			if (tasks[i].when <= now) { due = tasks[i]; tasks[i] = tasks[--ntasks]; found = 1; break; }
			if (tasks[i].when < next) next = tasks[i].when;
		}
		pthread_mutex_unlock(&lock);
		if (!found) return next == UINT64_MAX ? -1 : (int)((next - now) / 1000000 + 1);
		FlutterEngineRunTask(engine, &due.t);
	}
}

/* ---- renderer: raster thread pe chalta hai ---- */
static bool present(void *ud, const void *pixels, size_t row_bytes, size_t height)
{
	(void)ud;
	if (height > surf.h) height = surf.h;
	pthread_mutex_lock(&lock);
	for (size_t y = 0; y < height; y++)
		memcpy(stage + y * surf.w, (const uint8_t *)pixels + y * row_bytes, surf.w * 4);
	stage_ready = 1;
	stage_input_ts = last_input_ts;
	last_input_ts = 0;
	pthread_mutex_unlock(&lock);
	wake();
	return true;
}

/* Main thread: staging frame ko khaali buffer mein daal ke commit. */
static void flush_stage(void)
{
	pthread_mutex_lock(&lock);
	if (!stage_ready) { pthread_mutex_unlock(&lock); return; }
	int idx; uint32_t *px = zl_surface_buffer(&surf, &idx);
	if (!px) { pthread_mutex_unlock(&lock); return; }   /* RELEASE aane pe dobara */
	memcpy(px, stage, (size_t)surf.w * surf.h * 4);
	uint64_t ts = stage_input_ts;
	stage_ready = 0;
	pthread_mutex_unlock(&lock);
	zl_surface_commit(&dpy, &surf, idx, 0, 0, surf.w, surf.h, ts);
	frame_in_flight = 1;
	commit_ns = FlutterEngineGetCurrentTime();
	if (frames_sent++ == 0) { printf("zl-flutter: pehla frame bheja\n"); fflush(stdout); }
}

/* ---- input ---- */
static int finger_down;
static void on_input(void *ctx, int x, int y, int down, uint64_t ts)
{
	(void)ctx;
	FlutterPointerEvent e = {
		.struct_size = sizeof e, .x = x, .y = y, .device = 1,
		.device_kind = kFlutterPointerDeviceKindTouch,
		.timestamp = (size_t)(FlutterEngineGetCurrentTime() / 1000),
	};
	if (down && !finger_down) e.phase = kDown;
	else if (down) e.phase = kMove;
	else if (finger_down) e.phase = kUp;
	else return;
	finger_down = down;
	pthread_mutex_lock(&lock);
	last_input_ts = ts;
	pthread_mutex_unlock(&lock);
	FlutterEngineSendPointerEvent(engine, &e, 1);
}

static void on_frame_done(void *ctx, uint64_t ts) { (void)ctx; (void)ts; frame_in_flight = 0; }

static void on_vsync_request(void *ud, intptr_t baton)
{
	(void)ud;
	pthread_mutex_lock(&lock);
	vsync_baton = baton;
	pthread_mutex_unlock(&lock);
	wake();
}

/* Main thread: sawal hai aur screen khaali hai (ya 50 ms se FRAME_DONE nahi aaya) to jawab do. */
static int answer_vsync(void)
{
	uint64_t now = FlutterEngineGetCurrentTime();
	if (frame_in_flight && now - commit_ns < 50000000ull) return 0;
	pthread_mutex_lock(&lock);
	intptr_t b = vsync_baton; vsync_baton = 0;
	pthread_mutex_unlock(&lock);
	if (!b) return 0;
	frame_in_flight = 0;
	FlutterEngineOnVsync(engine, b, now, now + dpy.period_ns);
	return 1;
}

/* Dart ke debugPrint yahan aate hain. "zl-flutter-widget kind "name" x y w h" (window ke andar)
 * ko screen ki jagah wali "zl-ui: widget ..." line banao, baaki waise hi chhap do. */
static int widget_idx;
static void on_log(const char *tag, const char *msg, void *ud)
{
	(void)tag; (void)ud;
	char kind[32], name[64]; int x, y, w, h;
	if (sscanf(msg, "zl-flutter-widget %31s \"%63[^\"]\" %d %d %d %d", kind, name, &x, &y, &w, &h) == 6)
		printf("zl-ui: widget %d %s \"%s\" at %d %d %d %d\n", widget_idx++, kind, name,
		       x + surf.x, y + surf.y, w, h);
	else
		printf("%s\n", msg);
	fflush(stdout);
}

int main(int argc, char **argv)
{
	const char *assets = "/opt/zl/flutter/flutter_assets", *icu = "/opt/zl/flutter/icudtl.dat";
	unsigned w = 480, h = 720;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--assets") && i + 1 < argc) assets = argv[++i];
		else if (!strcmp(argv[i], "--icu") && i + 1 < argc) icu = argv[++i];
		else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%ux%u", &w, &h);
		else { fprintf(stderr, "use: zl-flutter [--assets DIR] [--icu FILE] [--size WxH]\n"); return 2; }
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	main_thread = pthread_self();
	wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

	if (zl_display_connect(&dpy, NULL)) { perror("zl-flutter: zl-display"); return 1; }
	if (w > dpy.screen_w) w = dpy.screen_w;
	if (h > dpy.screen_h) h = dpy.screen_h;
	if (zl_surface_create(&dpy, &surf, (dpy.screen_w - w) / 2, (dpy.screen_h - h) / 2, w, h)) {
		fprintf(stderr, "zl-flutter: surface nahi bani\n"); return 1;
	}
	stage = calloc((size_t)w * h, 4);
	printf("zl-flutter: surface %ux%u at %d,%d\n", w, h, surf.x, surf.y);

	FlutterRendererConfig rc = { .type = kSoftware,
		.software = { .struct_size = sizeof(FlutterSoftwareRendererConfig), .surface_present_callback = present } };
	FlutterTaskRunnerDescription platform = {
		.struct_size = sizeof platform, .identifier = 1,
		.runs_task_on_current_thread_callback = on_main, .post_task_callback = post_task };
	FlutterCustomTaskRunners runners = { .struct_size = sizeof runners, .platform_task_runner = &platform };
	/* Debug VM service ko loopback chahiye, jo phone ke init mein nahi: band rakho. */
	const char *eargs[] = { "zl-flutter", "--disable-vm-service" };
	FlutterProjectArgs pa = {
		.struct_size = sizeof pa, .assets_path = assets, .icu_data_path = icu,
		.command_line_argc = 2, .command_line_argv = eargs, .vsync_callback = on_vsync_request,
		.custom_task_runners = &runners, .log_message_callback = on_log,
	};
	FlutterEngineResult r = FlutterEngineRun(FLUTTER_ENGINE_VERSION, &rc, &pa, NULL, &engine);
	if (r != kSuccess) { fprintf(stderr, "zl-flutter: engine start nahi hua (%d)\n", r); return 1; }

	FlutterWindowMetricsEvent m = { .struct_size = sizeof m, .width = w, .height = h, .pixel_ratio = 1.0 };
	FlutterEngineSendWindowMetricsEvent(engine, &m);
	printf("zl-flutter: engine chal raha hai\n");

	struct zl_display_events ev = { .input = on_input, .frame_done = on_frame_done };
	for (;;) {
		int timeout = run_due_tasks();
		if (vsync_baton && frame_in_flight && (timeout < 0 || timeout > 50)) timeout = 50;
		struct pollfd p[2] = { { dpy.fd, POLLIN, 0 }, { wake_fd, POLLIN, 0 } };
		if (poll(p, 2, timeout) < 0 && errno != EINTR) break;
		if (p[1].revents) { uint64_t v; (void)!read(wake_fd, &v, sizeof v); }
		if (p[0].revents && zl_display_dispatch(&dpy, &surf, &ev) < 0) break;
		flush_stage();
		answer_vsync();
	}
	printf("zl-flutter: compositor chala gaya, %u frames bheje\n", frames_sent);
	FlutterEngineShutdown(engine);
	zl_display_close(&dpy, &surf);
	return 0;
}
