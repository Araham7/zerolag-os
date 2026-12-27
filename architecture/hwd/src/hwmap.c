/* hwmap.c: hwmap.toml ka chhota parser (TOML ka hissa: [node."/hw/x"], key = "str" | number | true/false,
 * inline table { ... } ko chhod deta hai). Galat node log ke saath chhoda jaata hai, baaki chalte hain. */
#include "zl_hw.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *trim(char *s)
{
	while (*s == ' ' || *s == '\t') s++;
	char *e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
	return s;
}

/* "#" comment hatao, par quotes ke andar nahi */
static void strip_comment(char *s)
{
	int q = 0;
	for (; *s; s++) { if (*s == '"') q = !q; else if (*s == '#' && !q) { *s = 0; return; } }
}

static int unquote(char *dst, size_t cap, const char *v)
{
	size_t l = strlen(v);
	if (l < 2 || v[0] != '"' || v[l - 1] != '"' || l - 2 >= cap) return -1;
	memcpy(dst, v + 1, l - 2); dst[l - 2] = 0;
	return 0;
}

static int finish(struct zl_hw_node_cfg *c, int line)
{
	const char *why = NULL;
	int gpiod = !strcmp(c->subsystem, "gpiod");
	if (gpiod && !c->rate_hz_max) c->rate_hz_max = 1000;   /* gpio: max events/s (ring ka hisaab), sampling nahi */
	if (strncmp(c->path, "/hw/", 4) || strlen(c->path) < 5) why = "naam /hw/ se shuru hona chahiye";
	else if (strcmp(c->subsystem, "sim") && strcmp(c->subsystem, "gpiod")) why = "subsystem = \"sim\" ya \"gpiod\"";
	else if (c->format <= 0) why = "format chahiye (vec3_f32, f32, pcm_s16_48k, pcm_s16_48k_stereo, gps, gpio)";
	else if (gpiod && (!c->chip[0] || c->format != ZL_FMT_GPIO)) why = "gpiod ke liye chip aur format = \"gpio\" chahiye";
	else if (!c->rate_hz_max || c->rate_hz_max > 100000) why = "rate_hz_max 1 .. 100000";
	else if (c->slots && (c->slots < 2 || (c->slots & (c->slots - 1)))) why = "slots 2 ki power";
	else if (!strcmp(c->subsystem, "sim") && c->format == ZL_FMT_GPIO) why = "gpio format sirf gpiod ke saath";
	else if (!strcmp(c->subsystem, "sim") && !c->signal[0]) why = "sim ke liye signal chahiye (sine3, const, tone, gps, motion_gyro, motion_accel, replay)";
	else if (!strcmp(c->signal, "replay") && !c->file[0]) why = "replay ke liye file chahiye";
	if (why) { fprintf(stderr, "hwmap: node %s (line %d): %s, chhoda\n", c->path[0] ? c->path : "?", line, why); return -1; }
	if (!c->slots) {                   /* ~1 s ki history, 64 .. 4096 */
		uint32_t s = 64; while (s < c->rate_hz_max && s < 4096) s <<= 1;
		c->slots = s;
	}
	return 0;
}

int zl_hwmap_parse(const char *text, struct zl_hw_node_cfg *nodes, int max, int *n, int *errs)
{
	*n = 0; *errs = 0;
	char *buf = strdup(text);
	if (!buf) return -ENOMEM;
	struct zl_hw_node_cfg cur; int have = 0, bad = 0, start = 0, ln = 0;
	char *save;
	for (char *line = strtok_r(buf, "\n", &save); ; line = strtok_r(NULL, "\n", &save)) {
		ln++;
		int is_sec = 0;
		char *l = NULL;
		if (line) { strip_comment(line); l = trim(line); if (!*l) continue; is_sec = l[0] == '['; }
		if (!line || is_sec) {
			if (have) {
				if (!bad && !finish(&cur, start)) {
					int dup = 0;
					for (int i = 0; i < *n; i++) if (!strcmp(nodes[i].path, cur.path)) dup = 1;
					if (dup) { fprintf(stderr, "hwmap: %s do baar, doosra chhoda\n", cur.path); (*errs)++; }
					else if (*n < max) nodes[(*n)++] = cur;
					else { fprintf(stderr, "hwmap: %d se zyada nodes, %s chhoda\n", max, cur.path); (*errs)++; }
				} else (*errs)++;
			}
			have = 0; bad = 0;
			if (!line) break;
			/* [node."/hw/gyro"] */
			size_t L = strlen(l);
			memset(&cur, 0, sizeof cur); cur.cpu = -1; cur.loop = 1; cur.edge = 3; snprintf(cur.subsystem, sizeof cur.subsystem, "sim");
			if (strncmp(l, "[node.\"", 7) || L < 10 || strcmp(l + L - 2, "\"]") || L - 9 >= sizeof cur.path) {
				fprintf(stderr, "hwmap: line %d: section samjha nahi: %s\n", ln, l); (*errs)++; continue;
			}
			memcpy(cur.path, l + 7, L - 9); cur.path[L - 9] = 0;
			have = 1; start = ln;
			continue;
		}
		if (!have) { fprintf(stderr, "hwmap: line %d: [node.\"...\"] se pehle key\n", ln); (*errs)++; continue; }
		char *eq = strchr(l, '=');
		if (!eq) { fprintf(stderr, "hwmap: line %d: '=' nahi\n", ln); bad = 1; continue; }
		*eq = 0;
		char *k = trim(l), *v = trim(eq + 1);
		int ok = 1;
		if (!strcmp(k, "subsystem")) ok = !unquote(cur.subsystem, sizeof cur.subsystem, v);
		else if (!strcmp(k, "signal")) ok = !unquote(cur.signal, sizeof cur.signal, v);
		else if (!strcmp(k, "unit")) ok = !unquote(cur.unit, sizeof cur.unit, v);
		else if (!strcmp(k, "format")) { char f[32]; ok = !unquote(f, sizeof f, v) && (cur.format = zl_hw_format_parse(f)) > 0; }
		else if (!strcmp(k, "rate_hz_max")) cur.rate_hz_max = (uint32_t)strtoul(v, NULL, 10);
		else if (!strcmp(k, "slots")) cur.slots = (uint32_t)strtoul(v, NULL, 10);
		else if (!strcmp(k, "value")) cur.value = strtod(v, NULL);
		else if (!strcmp(k, "sensitive")) { if (!strcmp(v, "true")) cur.sensitive = 1; else if (strcmp(v, "false")) ok = 0; }
		else if (!strcmp(k, "cpu")) cur.cpu = atoi(v);
		else if (!strcmp(k, "fifo")) cur.fifo = atoi(v);
		else if (!strcmp(k, "file")) ok = !unquote(cur.file, sizeof cur.file, v);
		else if (!strcmp(k, "loop")) { if (!strcmp(v, "true")) cur.loop = 1; else if (!strcmp(v, "false")) cur.loop = 0; else ok = 0; }
		else if (!strcmp(k, "chip")) ok = !unquote(cur.chip, sizeof cur.chip, v);
		else if (!strcmp(k, "line")) cur.line = (uint32_t)strtoul(v, NULL, 10);
		else if (!strcmp(k, "direction")) { char d[16]; ok = !unquote(d, sizeof d, v) && (!strcmp(d, "input") || !strcmp(d, "output")); cur.output = ok && !strcmp(d, "output"); }
		else if (!strcmp(k, "edge")) { char d[16]; ok = !unquote(d, sizeof d, v); cur.edge = !strcmp(d, "rising") ? 1 : !strcmp(d, "falling") ? 2 : !strcmp(d, "both") ? 3 : 0; ok = ok && cur.edge; }
		else if (!strcmp(k, "bias")) { char d[16]; ok = !unquote(d, sizeof d, v); cur.bias = !strcmp(d, "pull-up") ? 1 : !strcmp(d, "pull-down") ? 2 : !strcmp(d, "disable") ? 3 : !strcmp(d, "as-is") ? 0 : -1; ok = ok && cur.bias >= 0; }
		else if (!strcmp(k, "active_low")) { if (!strcmp(v, "true")) cur.active_low = 1; else if (strcmp(v, "false")) ok = 0; }
		else if (!strcmp(k, "debounce_us")) cur.debounce_us = (uint32_t)strtoul(v, NULL, 10);
		else if (!strcmp(k, "set_uids")) ok = !unquote(cur.set_uids, sizeof cur.set_uids, v);
		else if (!strcmp(k, "match") || !strcmp(k, "rt_class") || !strcmp(k, "allowed")) { /* asli hardware ke liye, sim mein chhodo */ }
		else { fprintf(stderr, "hwmap: line %d: anjaan key %s (chhoda)\n", ln, k); }
		if (!ok) { fprintf(stderr, "hwmap: line %d: %s ki value galat\n", ln, k); bad = 1; }
	}
	free(buf);
	return 0;
}

int zl_hwmap_load(const char *path, struct zl_hw_node_cfg *nodes, int max, int *n)
{
	FILE *f = fopen(path, "re");
	if (!f) return -errno;
	char buf[32768];
	size_t l = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[l] = 0;
	int errs;
	return zl_hwmap_parse(buf, nodes, max, n, &errs);
}
