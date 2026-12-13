// Loading screen (N-Modding build of NULD). A thread at a lower priority than the main one draws it while the main
// thread sleeps in the IOP reset, DHCP, the HTTP connects and the cover downloads: a perspective floor, the N-Modding
// logo (nmod_logo.h) with a glitch cut every 3 s, the status line with a blinking cursor, scanlines.
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <kernel.h>
#include "gfx.h"
#include "splash.h"
#include "nmod_logo.h"

#define BG 0x06070A
#define FG 0xE6E8EC
#define MUTED 0x8A919C
#define ACID 0xC8FF2E
#define BLUE 0x2B4BFF
#define PI 3.14159265f

static volatile int run, done, tid = -1;
static char msg[200];
const char *splash_ver = "1.0";
static unsigned char stack[0x8000] __attribute__((aligned(16)));

// ---- strokes: a point list, then gfx_stroke ----
static float px[160], py[160];
static int np;
static void P(float x, float y) { if (np < 160) px[np] = x, py[np] = y, np++; }
static void stroke(float t, unsigned c) { gfx_stroke(px, py, np, t, c); np = 0; }
static void seg(float x0, float y0, float x1, float y1, float t, unsigned c) { np = 0, P(x0, y0), P(x1, y1), stroke(t, c); }

// ---- vector text: the real logo fonts (logo_data.c) ----
static const vglyph *vfind(const vfont *f, char ch)
{
	for (int i = 0; i < f->n; i++)
		if (f->g[i].ch == ch) return &f->g[i];
	return NULL;
}
float splash_vtext_w(const vfont *f, float cap, float track, const char *s)
{
	float sc = cap / f->cap, w = 0;
	for (const char *p = s; *p; p++) {
		const vglyph *g = vfind(f, *p);
		w += (g ? g->adv : f->upm * 0.6f) * sc + (p[1] ? track * f->upm * sc : 0); // a space: 0.6 em
	}
	return w;
}
void splash_vtext(const vfont *f, float x, float base, float cap, float track, const char *s, unsigned rgb)
{
	float sc = cap / f->cap;
	for (const char *p = s; *p; p++) {
		const vglyph *g = vfind(f, *p);
		if (g) gfx_vmesh(g->v, g->nv, g->tri, g->ntri, g->ctr, g->nctr, x, base, sc, rgb);
		x += (g ? g->adv : f->upm * 0.6f) * sc + track * f->upm * sc;
	}
}

void splash_mark(float cx, float cy, float r, unsigned ring, unsigned slash)
{
	float t = r * 0.18f;
	np = 0;
	for (int i = -1; i <= 49; i++) P(cx + (r - t / 2) * cosf(i * 2 * PI / 48), cy + (r - t / 2) * sinf(i * 2 * PI / 48));
	stroke(t, ring);
	float d = r * 0.985f;
	seg(cx - d, cy + d, cx + d, cy - d, t, slash);
}

// ---- the N-Modding logo (tools/nmod_logo.py), 512x128 centred on (cx, cy); every theme's splash draws it ----
static int blink(float s) { return (int)(s * 1.9f) & 1; }
void splash_logo(float cx, float cy, float a)
{
	static int synced;
	if (a <= 0.01f) return;
	if (!synced) SyncDCache((void *)nmod_logo, (u8 *)nmod_logo + sizeof(nmod_logo)), synced = 1; // read by DMA
	gfx_alpha((int)(0x80 * (a > 1 ? 1 : a)));
	for (int t = 0; t < 2; t++) gfx_image_keyed(nmod_logo[t], 256, 128, (int)cx - 256 + t * 256, (int)cy - 64);
	gfx_alpha(0x80);
}
static void logo(float dx) { splash_logo(640 + dx, 300, 1); }

// ---- background ----
void splash_floor(float s, unsigned rgb, int amax)
{
	gfx_alpha(0x80), gfx_rect(0, 0, GFX_W, GFX_H, BG);
	const float cx = 640, yh = 432, k = 288; // y = yh + k / z
	float ph = fmodf(s * 0.9f, 1);
	for (int i = 0; i < 16; i++) { // across, scrolling towards the viewer; far ones fade before they crowd
		float z = i + 1 - ph;
		if (z < 0.5f) continue;
		float y = yh + k / z, a = amax * (1 - (z - 1) / 9);
		// a 1 px rect, not gfx_line: AA1 lines take their alpha from coverage, and a horizontal one has full
		// coverage, so the depth fade was lost and the far lines crowded bright at the horizon (PCSX2, 2026-11-03)
		if (a >= 2 && y < GFX_H) gfx_alpha((int)a), gfx_rect(0, (int)y, GFX_W, 1, rgb);
	}
	gfx_alpha(0x80);
	for (int i = -14; i <= 14; i++) // depth lines to the vanishing point
		gfx_line(cx + 300.f * i / 0.6f, yh + k / 0.6f, cx + 300.f * i / 10, yh + k / 10, rgb, amax, 0);
}
void splash_scan(void)
{
	gfx_alpha(0x09);
	for (int sy = 0; sy < GFX_H; sy += 3) gfx_rect(0, sy, GFX_W, 1, FG);
	gfx_alpha(0x80);
}

void splash_hud(int x, int y, int w, int h, int len, unsigned c)
{
	gfx_rect(x, y, len, 2, c), gfx_rect(x, y, 2, len, c);
	gfx_rect(x + w - len, y, len, 2, c), gfx_rect(x + w - 2, y, 2, len, c);
	gfx_rect(x, y + h - 2, len, 2, c), gfx_rect(x, y + h - len, 2, len, c);
	gfx_rect(x + w - len, y + h - 2, len, 2, c), gfx_rect(x + w - 2, y + h - len, 2, len, c);
}

void splash_draw(float s)
{
	float in = fmodf(s, 3);
	gfx_alpha(0x80);
	splash_floor(s, ACID, 0x40); // no wire sphere: the logo is an opaque picture on the plain background
	int cut = in < 0.18f || in > 2.9f; // a glitch every 3 s
	if (!cut) logo(0);
	else {
		static const signed char off[5] = {-10, 7, -4, 9, -6};
		int f = (int)(s * 60), top = 226, h = 148 / 5;
		for (int b = 0; b < 5; b++) {
			gfx_scissor(0, top + b * h, GFX_W - 1, top + (b + 1) * h - 1);
			logo(off[(b + f) % 5]);
		}
		gfx_scissor(0, top + 5 * h, GFX_W - 1, GFX_H - 1), logo(0);
		gfx_scissor(0, 0, GFX_W - 1, GFX_H - 1);
		if (in < 0.05f) gfx_alpha(0x0C), gfx_rect(0, 0, GFX_W, GFX_H, FG), gfx_alpha(0x80); // a 3-frame flash on the cut in
	}
	// status line(s), centred under the logo, the last with a cursor
	char line[200];
	const char *p = msg;
	int y = 486;
	for (int l = 0; l < 4 && *p; l++, y += 24) {
		const char *e = strchr(p, '\n');
		int n = e ? (int)(e - p) : (int)strlen(p);
		snprintf(line, sizeof(line), "%.*s", n, p);
		int w = gfx_text_width(&gfx_font_mono, line), x = 640 - w / 2;
		gfx_alpha(0x80), gfx_rect(x - 12, y - 4, w + 24 + (e ? 0 : 14), 24, BG);
		gfx_text(&gfx_font_mono, x, y, line, l ? MUTED : FG);
		if (!e && !blink(s)) gfx_rect(x + w + 4, y, 8, 16, ACID);
		p = e ? e + 1 : p + n;
	}
	// HUD corners and the edge labels
	splash_hud(24, 24, GFX_W - 48, GFX_H - 48, 28, ACID);
	gfx_tracking(1);
	char ver[24];
	snprintf(ver, sizeof(ver), "N-MODDING OPL · NULD %s", splash_ver);
	gfx_text(&gfx_font_mono, 64, 30, ver, MUTED);
	const char *r = "EE R5900 · 294.912 MHz";
	gfx_text(&gfx_font_mono, GFX_W - 64 - gfx_text_width(&gfx_font_mono, r), 30, r, MUTED);
	gfx_text(&gfx_font_mono, GFX_W - 64 - gfx_text_width(&gfx_font_mono, "SCPH-75001"), GFX_H - 44, "SCPH-75001", MUTED);
	gfx_tracking(0);
	splash_scan();
}

static void frame(float s) { gfx_begin(), splash_draw(s), gfx_end(), gfx_flip(); }

static void splash_thread(void *arg)
{
	(void)arg;
	clock_t t0 = clock();
	while (run) frame((float)(clock() - t0) / CLOCKS_PER_SEC);
	done = 1;
	ExitThread();
}

void splash_msg(const char *s) { snprintf(msg, sizeof(msg), "%s", s); } // ponytail: a torn line for one frame at worst

void splash_start(void)
{
	if (run) return;
	extern void *_gp;
	// under the main thread (0x60): it runs while the main one sleeps on the IOP, the network or the PC
	ee_thread_t t = {.func = splash_thread, .stack = stack, .stack_size = sizeof(stack), .gp_reg = &_gp, .initial_priority = 0x70};
	run = 1, done = 0;
	tid = CreateThread(&t);
	StartThread(tid, NULL);
}

void splash_stop(void)
{
	if (!run) return;
	run = 0;
	while (!done) usleep(5000);
	DeleteThread(tid), tid = -1;
}
