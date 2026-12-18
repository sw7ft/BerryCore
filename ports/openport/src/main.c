/*
 * openport: Tactrix OpenPort 2.0 tool for QNX / BlackBerry Passport
 *
 * Read-only diagnostics: identify, ports, voltage, pins, log, doctor, obd,
 * probe, scan, read-did, catalog.
 */

#include "openport.h"
#include "uds.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
	const char *port;
	unsigned baud;
	int verbose;
	int debug;
	uds_tp_t tp;
} global_opts_t;

static global_opts_t g_opts;

static openport_t g_op;
static int g_op_open;

static uds_link_t g_link;
static int g_link_open;
static uds_tp_t g_sticky; /* transport that last produced an answer */

/* ---------- session ---------- */

static void link_close(void)
{
	if (g_link_open) {
		uds_close_link(&g_op);
		g_link_open = 0;
	}
}

static void cleanup(void)
{
	if (g_op_open) {
		link_close();
		op_close(&g_op);
		g_op_open = 0;
	}
}

static int ensure_open(void)
{
	if (g_op_open)
		return 0;
	const char *port = op_pick_port(g_opts.port);
	op_log_info("Opening %s @ 115200", port);
	errno = 0;
	if (op_open(&g_op, port, g_opts.verbose, g_opts.debug) != 0) {
		if (errno)
			op_log_err("Cannot open %s (%s)", port, strerror(errno));
		else
			op_log_err("Cannot start a session on %s", port);
		return 1;
	}
	g_op_open = 1;
	return 0;
}

static int tp_order(uds_tp_t order[2])
{
	if (g_opts.tp != UDS_TP_AUTO) {
		order[0] = g_opts.tp;
		return 1;
	}
	if (g_sticky == UDS_TP_ISO) {
		order[0] = UDS_TP_ISO;
		order[1] = UDS_TP_RAW;
	} else {
		order[0] = UDS_TP_RAW;
		order[1] = UDS_TP_ISO;
	}
	return 2;
}

#define DIAG_OK         0
#define DIAG_NO_ANSWER  1
#define DIAG_NO_LINK    2

/*
 * One request to one module. Reuses the open link when the addresses match.
 * Otherwise tries each allowed transport until one gets an answer.
 */
static int diag_request(uint32_t tx, uint32_t rx, const uint8_t *req, size_t len, int timeout_ms,
			uds_resp_t *resp)
{
	if (g_link_open && g_link.tx_id == tx && g_link.rx_id == rx)
		return uds_request(&g_op, &g_link, req, len, timeout_ms, resp) == 0
			       ? DIAG_OK
			       : DIAG_NO_ANSWER;

	link_close();

	uds_tp_t order[2];
	int n = tp_order(order);
	int opened = 0;

	for (int i = 0; i < n && !op_interrupted; i++) {
		if (uds_open_link(&g_op, &g_link, tx, rx, g_opts.baud, order[i]) != 0)
			continue;
		opened = 1;
		g_link_open = 1;
		op_log_verbose("TX %03X / RX %03X over %s", tx, rx, uds_tp_name(order[i]));
		if (uds_request(&g_op, &g_link, req, len, timeout_ms, resp) == 0) {
			g_sticky = order[i];
			return DIAG_OK;
		}
		link_close();
	}
	return opened ? DIAG_NO_ANSWER : DIAG_NO_LINK;
}

/* Any answer counts as alive, a negative response too: the module spoke. */
static int module_alive(uint32_t tx, uint32_t rx, uds_resp_t *resp)
{
	const uint8_t tp[] = {0x3e, 0x00};
	return diag_request(tx, rx, tp, sizeof(tp), 800, resp);
}

static int read_did(uint32_t tx, uint32_t rx, uint16_t did, uds_resp_t *resp)
{
	const uint8_t req[] = {0x22, (uint8_t)(did >> 8), (uint8_t)(did & 0xff)};
	return diag_request(tx, rx, req, sizeof(req), 2500, resp);
}

/* ---------- small helpers ---------- */

static int is_printable(const uint8_t *d, size_t n)
{
	if (n == 0)
		return 0;
	for (size_t i = 0; i < n; i++) {
		if (d[i] < 0x20 || d[i] > 0x7e)
			return 0;
	}
	return 1;
}

static void print_ascii(const uint8_t *d, size_t n)
{
	for (size_t i = 0; i < n; i++)
		putchar((d[i] >= 0x20 && d[i] <= 0x7e) ? (char)d[i] : '.');
}

static void print_hex(const uint8_t *d, size_t n)
{
	for (size_t i = 0; i < n; i++)
		printf("%s%02x", i ? " " : "", d[i]);
}

static void json_string(FILE *fp, const char *s, size_t n)
{
	fputc('"', fp);
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '"' || c == '\\')
			fprintf(fp, "\\%c", c);
		else if (c < 0x20 || c > 0x7e)
			fputc('.', fp);
		else
			fputc(c, fp);
	}
	fputc('"', fp);
}

static int opt_is(const char *a, const char *s, const char *l)
{
	return (s && strcmp(a, s) == 0) || (l && strcmp(a, l) == 0);
}

static int parse_tp(const char *v, uds_tp_t *tp)
{
	if (strcmp(v, "auto") == 0)
		*tp = UDS_TP_AUTO;
	else if (strcmp(v, "raw") == 0)
		*tp = UDS_TP_RAW;
	else if (strcmp(v, "iso") == 0 || strcmp(v, "iso15765") == 0)
		*tp = UDS_TP_ISO;
	else
		return -1;
	return 0;
}

/*
 * Global options are accepted before or after the command.
 * Returns 1 if argv[*i] was one (and consumed), 0 if not, -1 on a bad value.
 */
static int try_global(int argc, char **argv, int *i)
{
	const char *a = argv[*i];
	if (opt_is(a, "-v", "--verbose")) {
		g_opts.verbose = 1;
	} else if (opt_is(a, NULL, "--debug")) {
		g_opts.debug = 1;
	} else if (opt_is(a, "-p", "--port") || opt_is(a, "-b", "--baud") ||
		   opt_is(a, "-T", "--transport")) {
		if (*i + 1 >= argc) {
			fprintf(stderr, "%s needs a value\n", a);
			return -1;
		}
		const char *v = argv[++*i];
		if (opt_is(a, "-p", "--port")) {
			g_opts.port = v;
		} else if (opt_is(a, "-b", "--baud")) {
			g_opts.baud = (unsigned)strtoul(v, NULL, 10);
			if (g_opts.baud < 10000 || g_opts.baud > 1000000) {
				fprintf(stderr, "Bad CAN baud: %s\n", v);
				return -1;
			}
		} else if (parse_tp(v, &g_opts.tp) != 0) {
			fprintf(stderr, "Transport must be auto, raw or iso\n");
			return -1;
		}
	} else {
		return 0;
	}
	op_set_log_level(g_opts.verbose, g_opts.debug);
	return 1;
}

static int bad_option(const char *cmd, const char *a)
{
	fprintf(stderr, "openport %s: unknown option %s (see `openport help %s`)\n", cmd, a, cmd);
	return 2;
}

/* ---------- identify / ports ---------- */

static int cmd_identify(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option("identify", argv[i]);
	}
	if (ensure_open() != 0)
		return 1;
	printf("Port:     %s\n", g_op.port_path);
	printf("Firmware: %s\n", g_op.firmware);
	printf("Status:   ready\n");
	return 0;
}

static int cmd_ports(void)
{
	return op_list_ports();
}

/* ---------- pins ---------- */

typedef struct {
	int pin;
	const char *name;
	const char *label;
	int adc;
} pin_info_t;

static const pin_info_t PINS[] = {
	{0,  "AUX",    "2.5mm stereo jack (tip=OEM12, ring=RS232 in)", 0},
	{1,  "OEM1",   "OBD pin 1, programmable GND/voltage",          0},
	{2,  "J1850P", "OBD pin 2, J1850 bus +",                       0},
	{3,  "OEM3",   "OBD pin 3, programmable GND/voltage",          0},
	{4,  "GND",    "OBD pin 4, chassis ground",                    0},
	{5,  "GND",    "OBD pin 5, signal ground",                     0},
	{6,  "CANH",   "OBD pin 6, CAN high (digital bus)",            0},
	{7,  "K",      "OBD pin 7, ISO-9141 K-line",                   0},
	{8,  "OEM8",   "OBD pin 8, ADC voltage sense",                 1},
	{9,  "OEM9",   "OBD pin 9, programmable GND/voltage",          0},
	{10, "J1850M", "OBD pin 10, J1850 bus -",                      0},
	{11, "OEM11",  "OBD pin 11, programmable GND/voltage",         0},
	{12, "OEM12",  "OBD pin 12, ADC voltage sense / AUX tip",      1},
	{13, "OEM13",  "OBD pin 13, programmable GND/voltage",         0},
	{14, "CANL",   "OBD pin 14, CAN low (digital bus)",            0},
	{15, "L",      "OBD pin 15, ISO-9141 L-line",                  0},
	{16, "VBATT",  "OBD pin 16, battery +12V (ADC)",               1},
	{17, "VADJ",   "Internal adjustable rail sense (ADC)",         1},
};
#define PIN_COUNT ((int)OP_ARRAY_SIZE(PINS))
#define PIN_DISCOVER_MAX 31

static const char *pin_status_name(int st)
{
	switch (st) {
	case OP_PIN_OK:      return "ok";
	case OP_PIN_TIMEOUT: return "timeout";
	case OP_PIN_DENIED:  return "denied";
	case OP_PIN_IOERR:   return "io_error";
	default:             return "unexpected";
	}
}

static int pin_timeout_ms(int pin)
{
	if (pin < PIN_COUNT && PINS[pin].adc)
		return 1500;
	return 500;
}

static int cmd_voltage(int argc, char **argv)
{
	int pin = 16;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		/* -p is the pin here, as in 1.0. Use --port for the serial device. */
		if (opt_is(a, "-p", "--pin")) {
			if (++i >= argc) {
				fprintf(stderr, "%s needs a pin number\n", a);
				return 2;
			}
			pin = atoi(argv[i]);
		} else if (a[0] != '-') {
			pin = atoi(a);
		} else {
			int g = try_global(argc, argv, &i);
			if (g < 0)
				return 2;
			if (!g)
				return bad_option("voltage", a);
		}
	}
	if (ensure_open() != 0)
		return 1;
	int mv = 0;
	int st = op_read_voltage(&g_op, pin, &mv, 2000);
	if (st != OP_PIN_OK) {
		op_log_err("Voltage read failed (pin %d): %s", pin, pin_status_name(st));
		if (st == OP_PIN_TIMEOUT)
			op_log_err("Only pins 8, 12, 16 and 17 can be measured on OpenPort 2.0");
		return 1;
	}
	printf("Pin %2d: %d mV (%.2f V)\n", pin, mv, mv / 1000.0);
	if (pin == 16 && mv < 11000)
		op_log_warn("Battery low. Many modules sleep below about 11 V");
	return 0;
}

static int cmd_pins(int argc, char **argv)
{
	int discover = 0;
	for (int i = 1; i < argc; i++) {
		if (opt_is(argv[i], NULL, "--discover")) {
			discover = 1;
		} else {
			int g = try_global(argc, argv, &i);
			if (g < 0)
				return 2;
			if (!g)
				return bad_option("pins", argv[i]);
		}
	}
	if (ensure_open() != 0)
		return 1;

	printf("OpenPort 2.0 pin voltages (%s)\n", g_op.port_path);
	printf("Firmware: %s\n\n", g_op.firmware);
	printf("%-4s %-7s %-10s %-8s %s\n", "Pin", "Name", "Reading", "Status", "Function");
	printf("%-4s %-7s %-10s %-8s %s\n", "---", "----", "-------", "------", "--------");

	int ok = 0;
	for (int i = 0; i < PIN_COUNT && !op_interrupted; i++) {
		int mv = 0;
		int st = op_read_voltage(&g_op, PINS[i].pin, &mv, pin_timeout_ms(i));
		char reading[24] = "-";
		if (st == OP_PIN_OK) {
			snprintf(reading, sizeof(reading), "%.3f V", mv / 1000.0);
			ok++;
		}
		printf("%-4d %-7s %-10s %-8s %s\n", PINS[i].pin, PINS[i].name, reading,
		       pin_status_name(st), PINS[i].label);
	}

	if (discover) {
		printf("\nDiscovery scan (pins not in standard table):\n");
		int found = 0;
		for (int p = PIN_COUNT; p <= PIN_DISCOVER_MAX && !op_interrupted; p++) {
			int mv = 0;
			int st = op_read_voltage(&g_op, p, &mv, 400);
			if (st == OP_PIN_OK) {
				printf("  pin %2d: %d mV\n", p, mv);
				found++;
			} else if (st == OP_PIN_DENIED) {
				printf("  pin %2d: denied\n", p);
			}
		}
		if (!found)
			printf("  none of pins %d-%d returned a reading\n", PIN_COUNT,
			       PIN_DISCOVER_MAX);
	}

	printf("\n%d pin(s) returned a reading. A timeout is normal for pins with no ADC.\n", ok);
	return ok ? 0 : 1;
}

/* ---------- bus listening ---------- */

#define STAT_IDS 1024

typedef struct {
	unsigned long frames;
	uint32_t ids[STAT_IDS];
	unsigned long counts[STAT_IDS];
	size_t nids;
} bus_stats_t;

static void stats_add(bus_stats_t *st, uint32_t id)
{
	st->frames++;
	for (size_t i = 0; i < st->nids; i++) {
		if (st->ids[i] == id) {
			st->counts[i]++;
			return;
		}
	}
	if (st->nids < STAT_IDS) {
		st->ids[st->nids] = id;
		st->counts[st->nids] = 1;
		st->nids++;
	}
}

static void stats_print(const bus_stats_t *st, size_t max_rows)
{
	/* selection by count, largest first */
	static unsigned char used[STAT_IDS];
	memset(used, 0, sizeof(used));
	size_t rows = st->nids < max_rows ? st->nids : max_rows;
	for (size_t r = 0; r < rows; r++) {
		size_t best = STAT_IDS;
		for (size_t i = 0; i < st->nids; i++) {
			if (used[i])
				continue;
			if (best == STAT_IDS || st->counts[i] > st->counts[best])
				best = i;
		}
		if (best == STAT_IDS)
			break;
		used[best] = 1;
		printf("  %03x  %lu\n", st->ids[best], st->counts[best]);
	}
	if (st->nids > rows)
		printf("  ... %zu more ids\n", st->nids - rows);
}

/* Listen only. The cable does not acknowledge or send anything in this mode. */
static int bus_listen(unsigned baud, int ms, bus_stats_t *st)
{
	memset(st, 0, sizeof(*st));
	if (op_connect(&g_op, OP_CH_CAN, OP_FLAG_SNIFF_MODE | OP_FLAG_CAN_ID_BOTH, baud) != OP_OK)
		return -1;
	if (op_setup_pass_all(&g_op) != OP_OK)
		op_log_verbose("Pass filter setup failed, continuing anyway");

	long long end = op_now_ms() + ms;
	while (!op_interrupted && op_now_ms() < end) {
		op_msg_t m;
		op_poll(&g_op, 50);
		while (op_queue_pop(&g_op, &m, 1)) {
			if (op_msg_is_tx(&m) || m.len < 4)
				continue;
			stats_add(st, op_id_from_bytes(m.data) & 0x1fffffff);
		}
	}
	op_disconnect(&g_op);
	return 0;
}

static int cmd_log(int argc, char **argv)
{
	int duration = 60;
	const char *outfile = NULL;
	int iso15765 = 0;
	int quiet = 0;
	int have_id = 0;
	uint32_t only_id = 0;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (opt_is(a, "-d", "--duration") || opt_is(a, "-o", "--output") ||
		    opt_is(a, "-i", "--id")) {
			if (++i >= argc) {
				fprintf(stderr, "%s needs a value\n", a);
				return 2;
			}
			if (opt_is(a, "-d", "--duration")) {
				duration = atoi(argv[i]);
			} else if (opt_is(a, "-o", "--output")) {
				outfile = argv[i];
			} else {
				only_id = (uint32_t)strtoul(argv[i], NULL, 16);
				have_id = 1;
			}
		} else if (opt_is(a, NULL, "--iso15765")) {
			iso15765 = 1;
		} else if (opt_is(a, NULL, "--show-id")) {
			/* always on since 1.1; kept so old command lines still work */
		} else if (opt_is(a, "-q", "--quiet")) {
			quiet = 1;
		} else {
			int g = try_global(argc, argv, &i);
			if (g < 0)
				return 2;
			if (!g)
				return bad_option("log", a);
		}
	}

	if (ensure_open() != 0)
		return 1;

	unsigned flags = OP_FLAG_SNIFF_MODE | OP_FLAG_CAN_ID_BOTH;
	int ch = iso15765 ? OP_CH_ISO15765 : OP_CH_CAN;
	const char *proto = iso15765 ? "ISO15765" : "CAN";

	op_log_info("Listening on %s @ %u baud (%s)", proto, g_opts.baud,
		    duration > 0 ? "timed" : "until Ctrl+C");

	if (op_connect(&g_op, ch, flags, g_opts.baud) != OP_OK)
		return 1;

	int frc;
	if (iso15765)
		frc = op_setup_flow_filter(&g_op, 0x7e0, 0x7e8);
	else if (have_id)
		frc = op_setup_pass_id(&g_op, 0x1fffffff, only_id);
	else
		frc = op_setup_pass_all(&g_op);
	if (frc != OP_OK)
		op_log_warn("Filter setup failed, continuing anyway");

	FILE *fp = NULL;
	if (outfile) {
		fp = fopen(outfile, "w");
		if (!fp)
			op_log_warn("Cannot write %s", outfile);
		else
			fprintf(fp, "# openport %s log %s %u baud\n# %s\n", OPENPORT_VERSION, proto,
				g_opts.baud, g_op.firmware);
	}

	static bus_stats_t st;
	memset(&st, 0, sizeof(st));
	long long start = op_now_ms();
	long long end = duration > 0 ? start + (long long)duration * 1000 : 0;
	op_log_info("Logging (Ctrl+C to stop)");

	while (!op_interrupted && (duration <= 0 || op_now_ms() < end)) {
		op_msg_t m;
		op_poll(&g_op, 100);
		while (op_queue_pop(&g_op, &m, 1)) {
			if (op_msg_is_tx(&m) || m.len < 4)
				continue;
			uint32_t id = op_id_from_bytes(m.data) & 0x1fffffff;
			if (have_id && id != only_id)
				continue;
			stats_add(&st, id);
			char hex[3 * OP_MSG_MAX + 4];
			op_hex_format(hex, sizeof(hex), m.data + 4, m.len - 4);
			if (!quiet)
				printf("[%.3f] ID %03x  %s\n", m.ts_us / 1000.0, id, hex);
			if (fp)
				fprintf(fp, "[%.3f] ID %03x  %s\n", m.ts_us / 1000.0, id, hex);
		}
	}

	double secs = (op_now_ms() - start) / 1000.0;
	printf("\nCaptured %lu messages in %.1f s, %zu different ids.\n", st.frames, secs, st.nids);
	if (st.frames) {
		printf("Busiest ids (id, frames):\n");
		stats_print(&st, 20);
	} else {
		printf("Nothing was heard. Check key ON and the baud rate, then run `openport doctor`.\n");
	}
	if (g_op.q_dropped)
		op_log_warn("%lu messages were dropped (bus faster than this reader)", g_op.q_dropped);
	if (fp)
		fclose(fp);
	op_disconnect(&g_op);
	return st.frames ? 0 : 1;
}

/* ---------- OBD-II (functional, 7DF) ---------- */

#define OBD_MAX_RESP 8
static uds_resp_t g_obd[OBD_MAX_RESP];

/* Sends one functional request and collects every answer. Returns the count. */
static int obd_query(const uint8_t *req, size_t len, int timeout_ms)
{
	uds_tp_t order[2];
	int n = tp_order(order);

	for (int t = 0; t < n && !op_interrupted; t++) {
		if (!(g_link_open && g_link.functional && g_link.tp == order[t])) {
			link_close();
			if (uds_open_link(&g_op, &g_link, UDS_FUNCTIONAL_ID, 0x7e8, g_opts.baud,
					  order[t]) != 0)
				continue;
			g_link_open = 1;
		}
		if (uds_send(&g_op, &g_link, req, len) != 0)
			continue;
		int count = 0;
		while (count < OBD_MAX_RESP) {
			if (uds_recv(&g_op, &g_link, count ? 250 : timeout_ms, &g_obd[count]) != 0)
				break;
			const uds_resp_t *r = &g_obd[count];
			if (r->len >= 3 && r->payload[0] == 0x7f && r->payload[2] == 0x78)
				continue; /* pending: keep waiting in the same slot */
			count++;
		}
		if (count) {
			g_sticky = order[t];
			return count;
		}
		link_close();
	}
	return 0;
}

/* First positive answer to mode/pid among the collected ones, or NULL. */
static const uds_resp_t *obd_positive(int count, uint8_t mode)
{
	for (int i = 0; i < count; i++) {
		if (g_obd[i].len >= 1 && g_obd[i].payload[0] == (uint8_t)(mode + 0x40))
			return &g_obd[i];
	}
	return NULL;
}

static void dtc_format(uint8_t hi, uint8_t lo, char out[6])
{
	static const char sys[] = {'P', 'C', 'B', 'U'};
	snprintf(out, 6, "%c%01X%01X%02X", sys[hi >> 6], (hi >> 4) & 0x3, hi & 0x0f, lo);
}

static int obd_read_vin(char *vin, size_t vinsz)
{
	const uint8_t req[] = {0x09, 0x02};
	int n = obd_query(req, sizeof(req), 1500);
	const uds_resp_t *r = obd_positive(n, 0x09);
	if (!r || r->len < 4 || r->payload[1] != 0x02)
		return -1;
	/* 49 02 <count> <17 characters> */
	size_t start = 3, len = r->len - 3;
	while (len > 0 && (r->payload[start] < 0x20 || r->payload[start] > 0x7e)) {
		start++;
		len--;
	}
	if (len >= vinsz)
		len = vinsz - 1;
	for (size_t i = 0; i < len; i++) {
		uint8_t c = r->payload[start + i];
		vin[i] = (c >= 0x20 && c <= 0x7e) ? (char)c : '.';
	}
	vin[len] = '\0';
	return len ? 0 : -1;
}

static int obd_dump_all(void);

static int cmd_obd(int argc, char **argv)
{
	int want_dtc = 1;
	int want_all = 0;
	for (int i = 1; i < argc; i++) {
		if (opt_is(argv[i], NULL, "--no-dtc")) {
			want_dtc = 0;
		} else if (opt_is(argv[i], "-a", "--all")) {
			want_all = 1;
		} else {
			int g = try_global(argc, argv, &i);
			if (g < 0)
				return 2;
			if (!g)
				return bad_option("obd", argv[i]);
		}
	}
	if (ensure_open() != 0)
		return 1;

	op_log_info("OBD-II functional request on 7DF @ %u baud", g_opts.baud);

	const uint8_t pid00[] = {0x01, 0x00};
	int n = obd_query(pid00, sizeof(pid00), 1000);
	if (n == 0) {
		op_log_err("No OBD-II answer on 7E8-7EF. Check key ON, then run `openport doctor`");
		return 1;
	}
	printf("Transport:  %s\n", uds_tp_name(g_link.tp));
	printf("Responders:");
	for (int i = 0; i < n; i++)
		printf(" %03X", g_obd[i].rx_id);
	printf("\n");

	char vin[32];
	if (obd_read_vin(vin, sizeof(vin)) == 0)
		printf("VIN:        %s\n", vin);
	else
		printf("VIN:        not reported\n");

	const uds_resp_t *r;

	const uint8_t pid01[] = {0x01, 0x01};
	r = obd_positive(obd_query(pid01, 2, 800), 0x01);
	if (r && r->len >= 3)
		printf("MIL lamp:   %s, %d stored code(s)\n", (r->payload[2] & 0x80) ? "ON" : "off",
		       r->payload[2] & 0x7f);

	const uint8_t pid0c[] = {0x01, 0x0c};
	r = obd_positive(obd_query(pid0c, 2, 800), 0x01);
	if (r && r->len >= 4)
		printf("Engine:     %.0f rpm\n", ((r->payload[2] << 8) | r->payload[3]) / 4.0);

	const uint8_t pid05[] = {0x01, 0x05};
	r = obd_positive(obd_query(pid05, 2, 800), 0x01);
	if (r && r->len >= 3)
		printf("Coolant:    %d C\n", (int)r->payload[2] - 40);

	const uint8_t pid0d[] = {0x01, 0x0d};
	r = obd_positive(obd_query(pid0d, 2, 800), 0x01);
	if (r && r->len >= 3)
		printf("Speed:      %d km/h\n", r->payload[2]);

	const uint8_t pid42[] = {0x01, 0x42};
	r = obd_positive(obd_query(pid42, 2, 800), 0x01);
	if (r && r->len >= 4)
		printf("ECU volts:  %.2f V\n", ((r->payload[2] << 8) | r->payload[3]) / 1000.0);

	if (want_dtc) {
		const uint8_t m03[] = {0x03};
		int cnt = obd_query(m03, 1, 1500);
		int total = 0;
		for (int i = 0; i < cnt; i++) {
			const uds_resp_t *d = &g_obd[i];
			if (d->len < 2 || d->payload[0] != 0x43)
				continue;
			/* 43 <count> <hi lo>... */
			for (size_t k = 2; k + 1 < d->len; k += 2) {
				if (d->payload[k] == 0 && d->payload[k + 1] == 0)
					continue;
				char code[6];
				dtc_format(d->payload[k], d->payload[k + 1], code);
				printf("Stored code: %s (from %03X)\n", code, d->rx_id);
				total++;
			}
		}
		if (!total)
			printf("Stored codes: none\n");
	}

	if (want_all)
		obd_dump_all();

	link_close();
	return 0;
}

/* ---------- probe / scan / read-did ---------- */

static int parse_txrx(int argc, char **argv, int *i, uint32_t *tx, uint32_t *rx)
{
	const char *a = argv[*i];
	if (!opt_is(a, "-t", "--tx") && !opt_is(a, "-r", "--rx"))
		return 0;
	if (*i + 1 >= argc) {
		fprintf(stderr, "%s needs a hex id\n", a);
		return -1;
	}
	uint32_t v = (uint32_t)strtoul(argv[++*i], NULL, 16);
	if (opt_is(a, "-t", "--tx"))
		*tx = v;
	else
		*rx = v;
	return 1;
}

static void print_did_line(const char *label, uint32_t tx, uint32_t rx, uint16_t did)
{
	uds_resp_t r;
	int rc = read_did(tx, rx, did, &r);
	if (rc != DIAG_OK) {
		printf("%-10s no answer (DID %04X)\n", label, did);
		return;
	}
	if (r.len >= 3 && r.payload[0] == 0x7f) {
		printf("%-10s NRC 0x%02x (%s)\n", label, r.payload[2], uds_nrc_label(r.payload[2]));
		return;
	}
	if (r.len >= 4 && r.payload[0] == 0x62) {
		printf("%-10s ", label);
		if (is_printable(r.payload + 3, r.len - 3))
			print_ascii(r.payload + 3, r.len - 3);
		else
			print_hex(r.payload + 3, r.len - 3);
		printf("\n");
		return;
	}
	printf("%-10s unexpected answer\n", label);
}

static int cmd_probe(int argc, char **argv)
{
	uint32_t tx = 0x7e0, rx = 0x7e8;
	for (int i = 1; i < argc; i++) {
		int p = parse_txrx(argc, argv, &i, &tx, &rx);
		if (p < 0)
			return 2;
		if (p)
			continue;
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option("probe", argv[i]);
	}

	if (ensure_open() != 0)
		return 1;

	printf("Firmware:  %s\n", g_op.firmware);
	int mv = 0;
	if (op_read_voltage(&g_op, 16, &mv, 1500) == OP_PIN_OK)
		printf("VBATT:     %.1f V\n", mv / 1000.0);

	op_log_info("TesterPresent on TX %03X / RX %03X", tx, rx);
	uds_resp_t r;
	int rc = module_alive(tx, rx, &r);
	if (rc != DIAG_OK) {
		if (rc == DIAG_NO_LINK)
			op_log_err("The cable refused to open the CAN channel or its filter");
		else
			op_log_err("No answer from %03X on either transport", tx);

		/* Emissions OBD is the one service every vehicle must answer. */
		const uint8_t pid00[] = {0x01, 0x00};
		int n = obd_query(pid00, sizeof(pid00), 1000);
		if (n > 0) {
			printf("OBD-II:    answered by");
			for (int i = 0; i < n; i++)
				printf(" %03X", g_obd[i].rx_id);
			printf("\n");
			op_log_info("The bus works. This module address does not answer UDS here.");
			op_log_info("On 2018+ FCA vehicles the Security Gateway limits the OBD port.");
		} else {
			op_log_info("OBD-II is silent too. Run `openport doctor`.");
		}
		link_close();
		return 1;
	}

	if (r.len >= 1 && r.payload[0] == 0x7e)
		printf("ECU:       alive (TesterPresent OK, transport %s)\n", uds_tp_name(g_link.tp));
	else if (r.len >= 3 && r.payload[0] == 0x7f)
		printf("ECU:       alive (answered NRC 0x%02x %s, transport %s)\n", r.payload[2],
		       uds_nrc_label(r.payload[2]), uds_tp_name(g_link.tp));
	else
		printf("ECU:       alive (transport %s)\n", uds_tp_name(g_link.tp));

	print_did_line("VIN:", tx, rx, 0xf190);
	print_did_line("SW ver:", tx, rx, 0xf189);
	print_did_line("SW number:", tx, rx, 0xf188);
	print_did_line("HW number:", tx, rx, 0xf191);
	print_did_line("Serial:", tx, rx, 0xf18c);

	link_close();
	return 0;
}

static int cmd_scan(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option("scan", argv[i]);
	}
	if (ensure_open() != 0)
		return 1;

	printf("Scanning FCA module addresses @ %u baud\n\n", g_opts.baud);
	printf("%-22s  %-5s  %-5s  %s\n", "Module", "TX", "RX", "Status");
	printf("%-22s  %-5s  %-5s  %s\n", "------", "-----", "-----", "------");

	int found = 0;
	for (size_t i = 0; i < FCA_MODULE_COUNT && !op_interrupted; i++) {
		uds_resp_t r;
		int rc = module_alive(FCA_MODULES[i].tx, FCA_MODULES[i].rx, &r);
		char status[64];
		if (rc == DIAG_OK) {
			snprintf(status, sizeof(status), "OK (%s)", uds_tp_name(g_link.tp));
			found++;
		} else if (rc == DIAG_NO_LINK) {
			snprintf(status, sizeof(status), "open failed");
		} else {
			snprintf(status, sizeof(status), "-");
		}
		printf("%-22s  %03X    %03X    %s\n", FCA_MODULES[i].name, FCA_MODULES[i].tx,
		       FCA_MODULES[i].rx, status);
		link_close();
	}

	printf("\n%d module(s) responded.\n", found);
	if (!found)
		printf("Run `openport doctor` to find out why.\n");
	return found ? 0 : 1;
}

static int cmd_read_did(int argc, char **argv)
{
	uint32_t tx = 0x7e0, rx = 0x7e8;
	const char *did_s = NULL;
	for (int i = 1; i < argc; i++) {
		int p = parse_txrx(argc, argv, &i, &tx, &rx);
		if (p < 0)
			return 2;
		if (p)
			continue;
		if (argv[i][0] != '-') {
			did_s = argv[i];
			continue;
		}
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option("read-did", argv[i]);
	}
	if (!did_s) {
		fprintf(stderr, "Usage: openport read-did <DID> [-t tx] [-r rx]\n");
		fprintf(stderr, "Example: openport read-did F190\n");
		return 2;
	}
	uint16_t did = (uint16_t)strtoul(did_s, NULL, 16);

	if (ensure_open() != 0)
		return 1;

	uds_resp_t resp;
	int rc = read_did(tx, rx, did, &resp);
	if (rc != DIAG_OK) {
		op_log_err("No answer for DID %04X from %03X", did, tx);
		link_close();
		return 1;
	}

	int ret = 0;
	if (resp.len >= 3 && resp.payload[0] == 0x7f) {
		printf("DID %04X: NRC 0x%02x (%s)\n", did, resp.payload[2],
		       uds_nrc_label(resp.payload[2]));
		ret = 1;
	} else if (resp.len >= 3 && resp.payload[0] == 0x62) {
		printf("DID %04X: ", did);
		print_hex(resp.payload + 3, resp.len - 3);
		printf("\nASCII:    ");
		print_ascii(resp.payload + 3, resp.len - 3);
		printf("\n");
	} else {
		printf("DID %04X: unexpected ", did);
		print_hex(resp.payload, resp.len);
		printf("\n");
		ret = 1;
	}

	link_close();
	return ret;
}

/* ---------- doctor ---------- */

static int cmd_doctor(int argc, char **argv)
{
	int listen_ms = 3000;
	for (int i = 1; i < argc; i++) {
		if (opt_is(argv[i], "-d", "--duration")) {
			if (++i >= argc) {
				fprintf(stderr, "--duration needs seconds\n");
				return 2;
			}
			listen_ms = atoi(argv[i]) * 1000;
			if (listen_ms < 1000)
				listen_ms = 1000;
		} else {
			int g = try_global(argc, argv, &i);
			if (g < 0)
				return 2;
			if (!g)
				return bad_option("doctor", argv[i]);
		}
	}

	printf("openport doctor %s\n\n", OPENPORT_VERSION);

	/* 1. cable */
	if (ensure_open() != 0) {
		printf("[FAIL] Cable   no answer on the serial port\n\n");
		printf("Verdict: the phone is not talking to the cable.\n"
		       "  - Run `openport ports`. The cable shows up as /dev/serusb1 or /dev/serusb2.\n"
		       "  - Use an OTG adapter. Take the microSD card out of the cable.\n");
		return 1;
	}
	printf("[ ok ] Cable   %s, firmware %s\n", g_op.port_path, g_op.firmware);

	/* 2. power */
	int mv = 0;
	int have_v = op_read_voltage(&g_op, 16, &mv, 1500) == OP_PIN_OK;
	if (!have_v)
		printf("[warn] Power   pin 16 could not be read\n");
	else if (mv < 6000)
		printf("[FAIL] Power   pin 16 = %.2f V. The OBD plug is not powered\n", mv / 1000.0);
	else if (mv < 11000)
		printf("[warn] Power   pin 16 = %.2f V. Low, modules may be asleep\n", mv / 1000.0);
	else
		printf("[ ok ] Power   pin 16 = %.2f V%s\n", mv / 1000.0,
		       mv >= 13200 ? " (engine running or charger on)" : "");

	/* 3. listen. Listening at a wrong speed is harmless; sending is not. */
	static bus_stats_t st;
	unsigned rates[4];
	int nrates = 0;
	rates[nrates++] = g_opts.baud;
	const unsigned common[] = {500000, 250000, 125000};
	for (size_t i = 0; i < OP_ARRAY_SIZE(common); i++) {
		if (common[i] != g_opts.baud)
			rates[nrates++] = common[i];
	}
	unsigned heard_baud = 0;
	unsigned long heard_frames = 0;
	size_t heard_ids = 0;
	for (int i = 0; i < nrates && !op_interrupted; i++) {
		if (bus_listen(rates[i], listen_ms, &st) != 0) {
			printf("[FAIL] Listen  the cable refused to open CAN @ %u\n", rates[i]);
			continue;
		}
		if (st.frames) {
			heard_baud = rates[i];
			heard_frames = st.frames;
			heard_ids = st.nids;
			printf("[ ok ] Listen  %u baud: %lu frames, %zu ids in %.0f s\n", rates[i],
			       st.frames, st.nids, listen_ms / 1000.0);
			break;
		}
		printf("[ -- ] Listen  %u baud: silent\n", rates[i]);
	}

	/* Only transmit at a speed that is known or was asked for. */
	unsigned tx_baud = heard_baud ? heard_baud : g_opts.baud;
	unsigned saved_baud = g_opts.baud;
	g_opts.baud = tx_baud;

	/* 4. OBD-II */
	const uint8_t pid00[] = {0x01, 0x00};
	int obd_n = obd_query(pid00, sizeof(pid00), 1000);
	uds_tp_t obd_tp = obd_n ? g_link.tp : UDS_TP_AUTO;
	char vin[32] = "";
	if (obd_n) {
		printf("[ ok ] OBD-II  answered by");
		for (int i = 0; i < obd_n; i++)
			printf(" %03X", g_obd[i].rx_id);
		printf(" (%s)\n", uds_tp_name(obd_tp));
		if (obd_read_vin(vin, sizeof(vin)) == 0)
			printf("[ ok ] VIN     %s\n", vin);
	} else {
		printf("[ -- ] OBD-II  no answer to 7DF @ %u\n", tx_baud);
	}
	link_close();

	/* 5. UDS to the engine module, each transport on its own */
	uds_tp_t saved_tp = g_opts.tp;
	int uds_ok[3] = {0, 0, 0};
	const uds_tp_t both[] = {UDS_TP_RAW, UDS_TP_ISO};
	for (size_t i = 0; i < OP_ARRAY_SIZE(both) && !op_interrupted; i++) {
		if (saved_tp != UDS_TP_AUTO && saved_tp != both[i])
			continue;
		uds_resp_t r;
		g_opts.tp = both[i];
		int rc = module_alive(0x7e0, 0x7e8, &r);
		link_close();
		uds_ok[both[i]] = (rc == DIAG_OK);
		if (rc == DIAG_OK)
			printf("[ ok ] UDS     engine module 7E0 answers over %s\n", uds_tp_name(both[i]));
		else if (rc == DIAG_NO_LINK)
			printf("[FAIL] UDS     %s: the cable refused the channel or filter\n",
			       uds_tp_name(both[i]));
		else
			printf("[ -- ] UDS     engine module 7E0 silent over %s\n", uds_tp_name(both[i]));
	}
	g_opts.tp = saved_tp;
	g_opts.baud = saved_baud;
	int any_uds = uds_ok[UDS_TP_RAW] || uds_ok[UDS_TP_ISO];

	/* 6. verdict */
	printf("\nVerdict: ");
	if (any_uds) {
		printf("diagnostics work.\n");
		if (uds_ok[UDS_TP_RAW] && !uds_ok[UDS_TP_ISO] && saved_tp == UDS_TP_AUTO)
			printf("  - Only the raw transport works. That is the default, nothing to do.\n");
		if (!uds_ok[UDS_TP_RAW] && uds_ok[UDS_TP_ISO] && saved_tp == UDS_TP_AUTO)
			printf("  - Only the iso transport works. Add `-T iso` to save time.\n");
		if (tx_baud != saved_baud)
			printf("  - The bus runs at %u baud. Add `-b %u` to every command.\n", tx_baud,
			       tx_baud);
		printf("  - Next: `openport scan`, `openport probe`, `openport catalog`.\n");
		return 0;
	}
	if (obd_n) {
		printf("the bus works, OBD-II answers, UDS to 7E0 does not.\n"
		       "  - This is what a gateway does: emissions OBD passes, module diagnostics do not.\n"
		       "  - FCA vehicles from 2018 have a Security Gateway behind the OBD port.\n"
		       "  - `openport obd` works as it is. `openport scan` shows which modules still answer.\n");
		if (!heard_frames)
			printf("  - The port was silent while listening, which also points to a gateway.\n");
		return 0;
	}
	if (heard_frames) {
		printf("the bus is alive (%lu frames, %zu ids) but nothing answered a request.\n"
		       "  - Listening works, sending does not reach a module.\n"
		       "  - Capture the exchange: `openport --debug probe 2> probe.txt`.\n"
		       "  - Try the other transport by hand: `-T raw`, then `-T iso`.\n",
		       heard_frames, heard_ids);
		return 1;
	}
	if (have_v && mv < 6000) {
		printf("no vehicle power on the OBD plug.\n"
		       "  - Seat the plug. Check the OBD / cigar-lighter fuse.\n");
		return 1;
	}
	printf("the bus is silent and nothing answered.\n"
	       "  - Turn the key to RUN. Many modules sleep with the key off.\n"
	       "  - This cable reaches CAN on OBD pins 6 and 14 only.\n"
	       "  - If the key was on: capture `openport --debug probe 2> probe.txt`.\n");
	return 1;
}

/* ---------- catalog ---------- */

static const uint16_t KNOWN_DIDS[] = {
	0xf187, 0xf188, 0xf189, 0xf18a, 0xf18b, 0xf18c,
	0xf190, 0xf191, 0xf192, 0xf193, 0xf194, 0xf195,
};

static void json_pin(FILE *fp, int pin, const char *name, const char *label, int adc, int st,
		     int mv, int last)
{
	fprintf(fp, "    {\"pin\": %d, \"name\": \"%s\", \"label\": \"%s\"", pin, name, label);
	if (adc)
		fprintf(fp, ", \"adc\": true");
	if (st == OP_PIN_OK) {
		fprintf(fp, ", \"mv\": %d, \"volts\": %.3f", mv, mv / 1000.0);
		if (mv < 100)
			fprintf(fp, ", \"note\": \"floating or unconnected\"");
	}
	fprintf(fp, ", \"status\": \"%s\"}%s\n", pin_status_name(st), last ? "" : ",");
}

/* Returns 1 if the module answered, 0 if it timed out. */
static int json_register(FILE *fp, uint32_t tx, uint32_t rx, uint16_t did, int skip_out_of_range,
			 int *first)
{
	uds_resp_t r;
	int rc = read_did(tx, rx, did, &r);
	const char *sep = *first ? "" : ",\n";

	if (rc != DIAG_OK) {
		if (!skip_out_of_range) {
			fprintf(fp, "%s        {\"did\": \"%04X\", \"status\": \"timeout\"}", sep, did);
			*first = 0;
		}
		return 0;
	}
	if (r.len >= 3 && r.payload[0] == 0x7f) {
		if (skip_out_of_range && r.payload[2] == 0x31)
			return 1;
		fprintf(fp, "%s        {\"did\": \"%04X\", \"status\": \"nrc\", \"nrc\": \"0x%02x\", "
			    "\"nrc_text\": \"%s\"}",
			sep, did, r.payload[2], uds_nrc_label(r.payload[2]));
		*first = 0;
		return 1;
	}
	if (r.len >= 3 && r.payload[0] == 0x62) {
		char hex[2 * 512 + 1];
		size_t n = r.len - 3;
		if (n > 512)
			n = 512;
		op_hex_format_compact(hex, sizeof(hex), r.payload + 3, n);
		fprintf(fp, "%s        {\"did\": \"%04X\", \"status\": \"ok\", \"data_hex\": \"%s\", "
			    "\"data_ascii\": ",
			sep, did, hex);
		json_string(fp, (const char *)r.payload + 3, n);
		fprintf(fp, "}");
		*first = 0;
		return 1;
	}
	char hex[2 * 64 + 1];
	op_hex_format_compact(hex, sizeof(hex), r.payload, r.len > 64 ? 64 : r.len);
	fprintf(fp, "%s        {\"did\": \"%04X\", \"status\": \"unexpected\", \"raw\": \"%s\"}", sep,
		did, hex);
	*first = 0;
	return 1;
}

static int cmd_catalog(int argc, char **argv)
{
	int full = 0, discover = 0;
	const char *outfile = NULL;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (opt_is(a, NULL, "--full")) {
			full = 1;
		} else if (opt_is(a, NULL, "--discover")) {
			discover = 1;
		} else if (opt_is(a, "-o", "--output")) {
			if (++i >= argc) {
				fprintf(stderr, "%s needs a file name\n", a);
				return 2;
			}
			outfile = argv[i];
		} else {
			int g = try_global(argc, argv, &i);
			if (g < 0)
				return 2;
			if (!g)
				return bad_option("catalog", a);
		}
	}
	if (ensure_open() != 0)
		return 1;

	FILE *fp = stdout;
	if (outfile) {
		fp = fopen(outfile, "w");
		if (!fp) {
			op_log_err("Cannot write %s (%s)", outfile, strerror(errno));
			return 1;
		}
	}

	fprintf(fp, "{\n");
	fprintf(fp, "  \"generated_at\": %ld,\n", (long)time(NULL));
	fprintf(fp, "  \"tool_version\": \"%s\",\n", OPENPORT_VERSION);
	fprintf(fp, "  \"port\": \"%s\",\n", g_op.port_path);
	fprintf(fp, "  \"firmware\": ");
	json_string(fp, g_op.firmware, strlen(g_op.firmware));
	fprintf(fp, ",\n");
	fprintf(fp, "  \"can_baud\": %u,\n", g_opts.baud);
	fprintf(fp, "  \"scan_mode\": \"%s\",\n", full ? "full_f100_f1ff" : "known_dids");
	fprintf(fp, "  \"pin_scan\": \"%s\",\n",
		discover ? "standard_plus_discover_0_31" : "standard_0_17");
	fprintf(fp, "  \"pin_map\": \"openport_2.0\",\n");
	fprintf(fp, "  \"pin_count_standard\": %d,\n", PIN_COUNT);

	/* pins */
	op_log_info("Reading pins");
	int last_pin = discover ? PIN_DISCOVER_MAX : PIN_COUNT - 1;
	fprintf(fp, "  \"pins\": [\n");
	for (int p = 0; p <= last_pin && !op_interrupted; p++) {
		int mv = 0;
		if (p < PIN_COUNT) {
			int st = op_read_voltage(&g_op, p, &mv, pin_timeout_ms(p));
			json_pin(fp, p, PINS[p].name, PINS[p].label, PINS[p].adc, st, mv, p == last_pin);
		} else {
			char name[16];
			snprintf(name, sizeof(name), "PIN%d", p);
			int st = op_read_voltage(&g_op, p, &mv, 400);
			json_pin(fp, p, name, "not in the OpenPort 2.0 table", 0, st, mv, p == last_pin);
		}
	}
	fprintf(fp, "  ],\n");

	/* bus */
	op_log_info("Listening to the bus for 2 s");
	static bus_stats_t st;
	int listened = bus_listen(g_opts.baud, 2000, &st) == 0;
	fprintf(fp, "  \"bus\": {\"listen_ms\": 2000, \"link\": \"%s\", \"frames\": %lu, "
		    "\"unique_ids\": %zu},\n",
		listened ? "ok" : "link_failed", st.frames, st.nids);

	/* OBD-II */
	op_log_info("OBD-II functional request");
	const uint8_t pid00[] = {0x01, 0x00};
	int obd_n = obd_query(pid00, sizeof(pid00), 1000);
	fprintf(fp, "  \"obd\": {\"responders\": [");
	for (int i = 0; i < obd_n; i++)
		fprintf(fp, "%s\"%03X\"", i ? ", " : "", g_obd[i].rx_id);
	fprintf(fp, "]");
	if (obd_n) {
		char vin[32];
		fprintf(fp, ", \"transport\": \"%s\"", uds_tp_name(g_link.tp));
		if (obd_read_vin(vin, sizeof(vin)) == 0) {
			fprintf(fp, ", \"vin\": ");
			json_string(fp, vin, strlen(vin));
		}
	}
	fprintf(fp, "},\n");
	link_close();

	/* modules */
	int alive_count = 0;
	fprintf(fp, "  \"modules\": [\n");
	for (size_t m = 0; m < FCA_MODULE_COUNT && !op_interrupted; m++) {
		const fca_module_t *mod = &FCA_MODULES[m];
		op_log_info("Module %s (%03X/%03X)", mod->name, mod->tx, mod->rx);
		uds_resp_t r;
		int rc = module_alive(mod->tx, mod->rx, &r);
		fprintf(fp, "    {\n");
		fprintf(fp, "      \"name\": \"%s\",\n", mod->name);
		fprintf(fp, "      \"tx\": \"%03X\",\n", mod->tx);
		fprintf(fp, "      \"rx\": \"%03X\",\n", mod->rx);
		fprintf(fp, "      \"link\": \"%s\",\n", rc == DIAG_NO_LINK ? "link_failed" : "ok");
		fprintf(fp, "      \"alive\": %s", rc == DIAG_OK ? "true" : "false");
		if (rc == DIAG_OK) {
			alive_count++;
			fprintf(fp, ",\n      \"transport\": \"%s\",\n", uds_tp_name(g_link.tp));
			fprintf(fp, "      \"registers\": [\n");
			int first = 1;
			if (full) {
				int silent = 0;
				for (unsigned did = 0xf100; did <= 0xf1ff && !op_interrupted; did++) {
					if (json_register(fp, mod->tx, mod->rx, (uint16_t)did, 1, &first))
						silent = 0;
					else if (++silent >= 5)
						break; /* the module stopped answering */
				}
			} else {
				for (size_t d = 0; d < OP_ARRAY_SIZE(KNOWN_DIDS) && !op_interrupted; d++)
					json_register(fp, mod->tx, mod->rx, KNOWN_DIDS[d], 0, &first);
			}
			fprintf(fp, "%s      ]\n", first ? "" : "\n");
		} else {
			fprintf(fp, "\n");
		}
		fprintf(fp, "    }%s\n", m + 1 < FCA_MODULE_COUNT ? "," : "");
		link_close();
	}
	fprintf(fp, "  ],\n");
	fprintf(fp, "  \"modules_alive\": %d\n", alive_count);
	fprintf(fp, "}\n");

	if (outfile) {
		fclose(fp);
		op_log_info("Wrote %s", outfile);
	}
	op_log_info("%d of %zu modules answered", alive_count, FCA_MODULE_COUNT);
	return 0;
}

#include "cmd_more.inc"

/* ---------- help ---------- */

static void cmd_help(const char *topic)
{
	if (topic && strcmp(topic, "log") == 0) {
		printf("openport log: listen to the CAN bus without sending anything\n\n"
		       "  openport log [-d SEC] [-o FILE] [-i HEXID] [-q] [--iso15765]\n\n"
		       "  -d, --duration SEC   stop after SEC seconds (default 60, 0 = until Ctrl+C)\n"
		       "  -o, --output FILE    also write the frames to FILE\n"
		       "  -i, --id HEXID       only this CAN id\n"
		       "  -q, --quiet          do not print frames, only the summary\n"
		       "      --iso15765       ISO15765 channel, answers of the engine module (7E8)\n\n"
		       "One line per frame: [timestamp_ms] ID <id>  <data bytes>\n"
		       "A summary of the busiest ids is printed at the end.\n");
		return;
	}
	if (topic && strcmp(topic, "probe") == 0) {
		printf("openport probe: is one module alive, and who is it\n\n"
		       "  openport probe [-t 7e0] [-r 7e8]\n\n"
		       "Sends UDS TesterPresent, then reads VIN (F190), software version (F189),\n"
		       "software number (F188), hardware number (F191) and serial (F18C).\n"
		       "If the module is silent it checks whether OBD-II answers at all.\n");
		return;
	}
	if (topic && strcmp(topic, "doctor") == 0) {
		printf("openport doctor: find out why diagnostics do or do not work\n\n"
		       "  openport doctor [-d SEC]\n\n"
		       "Checks, in order: cable, battery voltage, bus traffic (listen only, at\n"
		       "500k, 250k and 125k), OBD-II, and UDS to the engine module over each\n"
		       "transport. Ends with a verdict and what to do next.\n"
		       "  -d, --duration SEC   seconds to listen at each speed (default 3)\n");
		return;
	}
	if (topic && strcmp(topic, "obd") == 0) {
		printf("openport obd: standard OBD-II over the functional address 7DF\n\n"
		       "  openport obd [--all] [--no-dtc]\n\n"
		       "  -a, --all   also every value each module supports, calibration id,\n"
		       "              pending and permanent codes\n\n"
		       "Lists the modules that answer, the VIN, MIL lamp, engine speed, coolant\n"
		       "temperature, road speed, module voltage and stored trouble codes.\n"
		       "Read only. Nothing is cleared.\n");
		return;
	}
	if (topic && strcmp(topic, "pins") == 0) {
		printf("openport pins: read the voltage of every pin the cable can measure\n\n"
		       "  openport pins [--discover]\n"
		       "  openport voltage [PIN]        one pin, default 16 (battery)\n\n"
		       "OpenPort 2.0 numbers 18 pins, 0-17. Only 8, 12, 16 and 17 have a voltage\n"
		       "sense. A timeout on the others is normal.\n"
		       "  --discover   also try pin numbers 18-31\n");
		return;
	}
	if (topic && strcmp(topic, "catalog") == 0) {
		printf("openport catalog: everything the tool can read, as JSON\n\n"
		       "  openport catalog [--full] [--discover] [-o FILE]\n\n"
		       "Pins, bus traffic count, OBD-II responders and VIN, and for each FCA module\n"
		       "address whether it answers and its identification registers.\n"
		       "  --full       sweep registers F100-F1FF on every module that answers\n"
		       "  --discover   also try pin numbers 18-31\n"
		       "  -o FILE      write the JSON to FILE (progress goes to the screen)\n");
		return;
	}
	if (topic && strcmp(topic, "transport") == 0) {
		printf("openport transports: how a diagnostic request is carried\n\n"
		       "  -T raw    raw CAN channel. This program builds the frames, pads them to\n"
		       "            8 bytes and sends the flow control itself.\n"
		       "  -T iso    the cable's ISO15765 channel. The firmware builds the frames.\n"
		       "  -T auto   default. Try raw, then iso, and keep the one that answers.\n");
		return;
	}
	if (topic && strcmp(topic, "dtc") == 0) {
		printf("openport dtc: stored codes straight from one module\n\n"
		       "  openport dtc [-t TX] [-r RX] [--all]\n\n"
		       "Tries UDS (19 02) and then KWP2000 (18), which older Chrysler modules use.\n"
		       "This reaches codes that never light the MIL, such as transmission codes.\n"
		       "  -a, --all   every address in the module table\n"
		       "Read only. Nothing is cleared.\n");
		return;
	}
	if (topic && strcmp(topic, "ident") == 0) {
		printf("openport ident: what a module says about itself\n\n"
		       "  openport ident [-t TX] [-r RX]\n\n"
		       "Reads the UDS identification registers (22 F1xx) and the KWP2000\n"
		       "identification options (1A 80-9F) and prints the ones that answer.\n");
		return;
	}
	if (topic && strcmp(topic, "blocks") == 0) {
		printf("openport blocks: read every data block a module offers\n\n"
		       "  openport blocks [-t TX] [-r RX] [-s 21|22|1A] [--from HEX] [--to HEX] [-o FILE]\n\n"
		       "Default: KWP2000 service 21, ids 00-FF. With -s 22: registers F100-F1FF,\n"
		       "or the range you give. Prints each block that answers, in hex and text.\n"
		       "Live data such as gear, temperatures and pressures is in these blocks.\n"
		       "Use `openport poll` on one block to see which byte is which.\n");
		return;
	}
	if (topic && (strcmp(topic, "request") == 0 || strcmp(topic, "poll") == 0)) {
		printf("openport request: send one read request and print the answer\n"
		       "openport poll:    repeat it and print a line when the answer changes\n\n"
		       "  openport request <hex bytes> [-t TX] [-r RX]\n"
		       "  openport poll <hex bytes> [-t TX] [-r RX] [-n MS] [-d SEC]\n\n"
		       "  openport request 21 01 -t 7e1 -r 7e9\n"
		       "  openport poll 21 01 -t 7e1 -r 7e9      # shift gears, watch the * bytes\n\n"
		       "Only read services are accepted:\n"
		       "  01 02 03 06 07 09 0A 12 13 17 18 19 1A 21 22 3E\n"
		       "  -n MS    time between requests (default 250)\n"
		       "  -d SEC   stop after SEC seconds (default: until Ctrl+C)\n");
		return;
	}
	if (topic && strcmp(topic, "watch") == 0) {
		printf("openport watch: find the bus bytes that change when you do something\n\n"
		       "  openport watch [-B SEC] [-d SEC] [-i HEXID]\n\n"
		       "Step 1 learns for a few seconds which bytes change by themselves.\n"
		       "Step 2 prints every other byte the moment it changes, and ends with the\n"
		       "bytes that took only a few values. Move the shifter P-R-N-D during step 2\n"
		       "and the gear byte shows up with four values. Listen only, nothing is sent.\n"
		       "  -B SEC   learning time (default 5)\n"
		       "  -d SEC   watching time (default 30, 0 = until Ctrl+C)\n"
		       "  -i ID    only this CAN id\n");
		return;
	}
	if (topic && strcmp(topic, "discover") == 0) {
		printf("openport discover: find module addresses that are not in the table\n\n"
		       "  openport discover [--from HEX] [--to HEX]\n\n"
		       "Sends TesterPresent to every request id in the range (default 700-7FF)\n"
		       "and prints which id answered and from where. About 15 seconds.\n");
		return;
	}
	if (topic) {
		printf("No help topic '%s'. Topics: log probe doctor obd dtc ident blocks request poll watch\n"
		       "discover pins catalog transport\n",
		       topic);
		return;
	}

	printf("openport %s - Tactrix OpenPort 2.0 for QNX / BlackBerry Passport\n", OPENPORT_VERSION);
	printf("Manual: /accounts/1000/shared/misc/share/doc/openport/MANUAL.md\n\n");
	printf("Usage: openport [global opts] <command> [command opts]\n\n"
	       "Global options:\n"
	       "  -p, --port PATH       Serial device (/dev/serusb1, or OPENPORT_PORT)\n"
	       "  -b, --baud RATE       Vehicle CAN baud (default: 500000)\n"
	       "  -T, --transport MODE  auto | raw | iso  (default: auto)\n"
	       "  -v, --verbose         More diagnostic output\n"
	       "      --debug           Trace of every command and reply on stderr\n"
	       "      --version         Print the version\n\n"
	       "No vehicle needed:\n"
	       "  identify              Cable firmware and port\n"
	       "  ports                 List candidate serial devices\n\n"
	       "Key ON:\n"
	       "  doctor                Step-by-step check with a verdict. Start here\n"
	       "  voltage [PIN]         One pin voltage (default pin 16 = battery)\n"
	       "  pins [--discover]     Voltage of every measurable pin\n"
	       "  log                   Listen to the CAN bus, print a summary\n"
	       "  watch                 Find the bus bytes that change (gear, brake, ...)\n"
	       "  obd [--all]           OBD-II: responders, VIN, live values, stored codes\n"
	       "  scan                  Which module addresses in the table answer\n"
	       "  discover              Sweep for module addresses not in the table\n"
	       "  probe                 One module: TesterPresent, VIN, versions\n"
	       "  ident                 One module: every identification it offers\n"
	       "  dtc [--all]           Stored codes from a module (UDS or KWP2000)\n"
	       "  blocks                Read every data block a module offers\n"
	       "  request <hex>         One read request by hand\n"
	       "  poll <hex>            Repeat a read request, show what changes\n"
	       "  read-did <DID>        Read one register (hex, e.g. F190)\n"
	       "  catalog [--full]      Pins, bus, OBD-II and modules as JSON\n\n"
	       "Module commands take -t TX -r RX (default 7E0 / 7E8, the engine module).\n\n"
	       "  help [topic]          log probe doctor obd dtc ident blocks request poll\n"
	       "                        watch discover pins catalog transport\n\n"
	       "Quick start:\n"
	       "  openport identify\n"
	       "  openport doctor         # key ON, OBD connected\n"
	       "  openport log -d 300 -o /accounts/1000/shared/misc/can.log\n\n"
	       "Read only. This tool does not write, unlock, clear or flash anything.\n");
}

int main(int argc, char **argv)
{
	g_opts.baud = 500000;
	g_opts.tp = UDS_TP_AUTO;
	op_set_log_level(0, 0);
	setvbuf(stdout, NULL, _IOLBF, 0);

	int i = 1;
	while (i < argc && argv[i][0] == '-') {
		if (opt_is(argv[i], "-h", "--help")) {
			cmd_help(i + 1 < argc ? argv[i + 1] : NULL);
			return 0;
		}
		if (opt_is(argv[i], "-V", "--version")) {
			printf("openport %s\n", OPENPORT_VERSION);
			return 0;
		}
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g) {
			fprintf(stderr, "Unknown option: %s\n", argv[i]);
			return 2;
		}
		i++;
	}

	if (i >= argc) {
		cmd_help(NULL);
		return 1;
	}

	op_install_signals();
	atexit(cleanup);

	const char *cmd = argv[i];
	int cargc = argc - i;
	char **cargv = argv + i;

	if (strcmp(cmd, "help") == 0) {
		cmd_help(cargc > 1 ? cargv[1] : NULL);
		return 0;
	}
	if (strcmp(cmd, "version") == 0) {
		printf("openport %s\n", OPENPORT_VERSION);
		return 0;
	}
	if (strcmp(cmd, "identify") == 0)
		return cmd_identify(cargc, cargv);
	if (strcmp(cmd, "ports") == 0)
		return cmd_ports();
	if (strcmp(cmd, "voltage") == 0)
		return cmd_voltage(cargc, cargv);
	if (strcmp(cmd, "pins") == 0)
		return cmd_pins(cargc, cargv);
	if (strcmp(cmd, "log") == 0 || strcmp(cmd, "canlog") == 0)
		return cmd_log(cargc, cargv);
	if (strcmp(cmd, "doctor") == 0)
		return cmd_doctor(cargc, cargv);
	if (strcmp(cmd, "obd") == 0)
		return cmd_obd(cargc, cargv);
	if (strcmp(cmd, "probe") == 0)
		return cmd_probe(cargc, cargv);
	if (strcmp(cmd, "scan") == 0)
		return cmd_scan(cargc, cargv);
	if (strcmp(cmd, "read-did") == 0)
		return cmd_read_did(cargc, cargv);
	if (strcmp(cmd, "catalog") == 0)
		return cmd_catalog(cargc, cargv);
	if (strcmp(cmd, "dtc") == 0)
		return cmd_dtc(cargc, cargv);
	if (strcmp(cmd, "ident") == 0)
		return cmd_ident(cargc, cargv);
	if (strcmp(cmd, "blocks") == 0)
		return cmd_blocks(cargc, cargv);
	if (strcmp(cmd, "request") == 0)
		return cmd_request(cargc, cargv);
	if (strcmp(cmd, "poll") == 0)
		return cmd_poll(cargc, cargv);
	if (strcmp(cmd, "watch") == 0)
		return cmd_watch(cargc, cargv);
	if (strcmp(cmd, "discover") == 0)
		return cmd_discover(cargc, cargv);

	fprintf(stderr, "Unknown command: %s\n\n", cmd);
	cmd_help(NULL);
	return 2;
}
