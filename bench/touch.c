/* touch.c: a virtual touchscreen through /dev/uinput, to drive the app with real touch events.
 * Coordinates are in screen pixels of the given size (as seen by the compositor in the current rotation
 * the device maps to the whole output).
 *   touch W H tap X Y
 *   touch W H swipe X1 Y1 X2 Y2 MS          one finger, linear, MS milliseconds
 *   touch W H hold X Y MS [X2 Y2 MS2]       long press, optionally followed by a drag
 *   touch W H pinch CX CY D1 D2 MS          two fingers on a horizontal line, distance D1 -> D2
 *   touch W H dtap X Y                      double tap
 * Several gestures may follow each other, separated by "--". */
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fd;
static void ev(int type, int code, int val) { struct input_event e = {0}; e.type = type; e.code = code; e.value = val; if (write(fd, &e, sizeof e) < 0) perror("write"); }
static void syn(void) { ev(EV_SYN, SYN_REPORT, 0); }
static int next_id = 1;
static int rot, SW, SH; /* TOUCH_ROT=1|2: W H and all coordinates are given in screen space of an output turned by 90 degrees */
static void map(int *x, int *y) { if (!rot) return; int sx = *x, sy = *y; *y = sx; *x = rot == 1 ? sy : SH - 1 - sy; }
static void down(int slot, int x, int y) { map(&x, &y); ev(EV_ABS, ABS_MT_SLOT, slot); ev(EV_ABS, ABS_MT_TRACKING_ID, next_id++); ev(EV_ABS, ABS_MT_POSITION_X, x); ev(EV_ABS, ABS_MT_POSITION_Y, y); ev(EV_KEY, BTN_TOUCH, 1); }
static void move(int slot, int x, int y) { map(&x, &y); ev(EV_ABS, ABS_MT_SLOT, slot); ev(EV_ABS, ABS_MT_POSITION_X, x); ev(EV_ABS, ABS_MT_POSITION_Y, y); }
static void up(int slot, int last) { ev(EV_ABS, ABS_MT_SLOT, slot); ev(EV_ABS, ABS_MT_TRACKING_ID, -1); if (last) ev(EV_KEY, BTN_TOUCH, 0); }
static void ms(int n) { usleep(n * 1000); }
static void glide(int slot, int x1, int y1, int x2, int y2, int dur) {
	int steps = dur / 8; if (steps < 2) steps = 2;
	for (int i = 1; i <= steps; i++) { move(slot, x1 + (x2 - x1) * i / steps, y1 + (y2 - y1) * i / steps); syn(); ms(8); }
}
int main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: touch W H gesture...\n"); return 2; }
	int W = atoi(argv[1]), H = atoi(argv[2]);
	if (getenv("TOUCH_ROT")) { rot = atoi(getenv("TOUCH_ROT")); SW = W; SH = H; W = SH; H = SW; }
	fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK); if (fd < 0) { perror("/dev/uinput"); return 1; }
	ioctl(fd, UI_SET_EVBIT, EV_KEY); ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);
	ioctl(fd, UI_SET_EVBIT, EV_ABS); ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);
	struct { int code, max; } axes[] = { { ABS_MT_SLOT, 4 }, { ABS_MT_TRACKING_ID, 65535 }, { ABS_MT_POSITION_X, W - 1 }, { ABS_MT_POSITION_Y, H - 1 } };
	for (int i = 0; i < 4; i++) { struct uinput_abs_setup a = {0}; a.code = axes[i].code; a.absinfo.maximum = axes[i].max; ioctl(fd, UI_SET_ABSBIT, axes[i].code); ioctl(fd, UI_ABS_SETUP, &a); }
	struct uinput_setup s = {0}; s.id.bustype = BUS_VIRTUAL; s.id.vendor = 0x1209; s.id.product = 0x7070; strcpy(s.name, "gallery-ppp test touch");
	ioctl(fd, UI_DEV_SETUP, &s); if (ioctl(fd, UI_DEV_CREATE) < 0) { perror("UI_DEV_CREATE"); return 1; }
	ms(700); /* let the compositor pick the device up */
	for (int i = 3; i < argc; ) {
		const char *g = argv[i++];
#define A(k) atoi(argv[i + (k)])
		if (!strcmp(g, "tap") && i + 1 < argc) { down(0, A(0), A(1)); syn(); ms(40); up(0, 1); syn(); i += 2; }
		else if (!strcmp(g, "dtap") && i + 1 < argc) { for (int k = 0; k < 2; k++) { down(0, A(0), A(1)); syn(); ms(40); up(0, 1); syn(); ms(90); } i += 2; }
		else if (!strcmp(g, "swipe") && i + 4 < argc) { down(0, A(0), A(1)); syn(); ms(16); glide(0, A(0), A(1), A(2), A(3), A(4)); up(0, 1); syn(); i += 5; }
		else if (!strcmp(g, "hold") && i + 2 < argc) {
			down(0, A(0), A(1)); syn(); ms(A(2));
			if (i + 5 < argc && strcmp(argv[i + 3], "--")) { glide(0, A(0), A(1), A(3), A(4), A(5)); ms(120); i += 3; }
			up(0, 1); syn(); i += 3;
		}
		else if (!strcmp(g, "pinch") && i + 4 < argc) {
			int cx = A(0), cy = A(1), d1 = A(2), d2 = A(3), dur = A(4), steps = dur / 8;
			down(0, cx - d1 / 2, cy); down(1, cx + d1 / 2, cy); syn(); ms(30);
			for (int k = 1; k <= steps; k++) { int d = d1 + (d2 - d1) * k / steps; move(0, cx - d / 2, cy); move(1, cx + d / 2, cy); syn(); ms(8); }
			ms(60); up(0, 0); up(1, 1); syn(); i += 5;
		}
		else if (!strcmp(g, "wait") && i < argc) { ms(A(0)); i += 1; }
		else if (!strcmp(g, "--")) {}
		else { fprintf(stderr, "bad gesture %s\n", g); break; }
		ms(60);
	}
	ms(200);
	ioctl(fd, UI_DEV_DESTROY); close(fd);
	return 0;
}
