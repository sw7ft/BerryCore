/*
 * More commands, included by main.c:
 *   obd --all   every standard value each module supports
 *   dtc         stored codes from one module (UDS 19, KWP2000 18)
 *   ident       identification (UDS 22 F1xx, KWP2000 1A)
 *   blocks      sweep data blocks (KWP2000 21, or UDS 22 over a range)
 *   request     one read request, by hand
 *   poll        repeat a read request, print when the answer changes
 *   watch       find the bus bytes that change when you do something
 *   discover    sweep request ids for modules that are not in the table
 *
 * Everything here reads. Requests are limited to read services.
 */

/* ---------- read-only gate ---------- */

static int sid_is_read(uint8_t sid)
{
	switch (sid) {
	case 0x01: case 0x02: case 0x03: case 0x06: case 0x07: case 0x09: case 0x0a:
	case 0x12: case 0x13: case 0x17: case 0x18: case 0x19: case 0x1a:
	case 0x21: case 0x22: case 0x3e:
		return 1;
	default:
		return 0;
	}
}

static int parse_hex_bytes(int argc, char **argv, int *i, uint8_t *out, size_t max, size_t *n)
{
	/* Accepts "21 01", "2101", "21,01" spread over one or more arguments. */
	while (*i < argc && argv[*i][0] != '-') {
		const char *s = argv[*i];
		while (*s) {
			if (*s == ' ' || *s == ',' || *s == ':') {
				s++;
				continue;
			}
			char b[3] = {s[0], s[1], 0};
			char *end = NULL;
			if (!s[1])
				return -1;
			unsigned long v = strtoul(b, &end, 16);
			if (end != b + 2 || *n >= max)
				return -1;
			out[(*n)++] = (uint8_t)v;
			s += 2;
		}
		(*i)++;
	}
	(*i)--;
	return 0;
}

static void print_answer(const uds_resp_t *r)
{
	if (r->len >= 3 && r->payload[0] == 0x7f) {
		printf("NRC 0x%02x (%s)\n", r->payload[2], uds_nrc_label(r->payload[2]));
		return;
	}
	print_hex(r->payload, r->len);
	printf("  |");
	print_ascii(r->payload, r->len);
	printf("|\n");
}

/* ---------- OBD-II, everything ---------- */

typedef struct {
	uint8_t pid;
	const char *name;
} pid_name_t;

static const pid_name_t PID_NAMES[] = {
	{0x01, "Monitor status"},         {0x03, "Fuel system status"},
	{0x04, "Engine load"},            {0x05, "Coolant temperature"},
	{0x06, "Short fuel trim B1"},     {0x07, "Long fuel trim B1"},
	{0x08, "Short fuel trim B2"},     {0x09, "Long fuel trim B2"},
	{0x0a, "Fuel pressure"},          {0x0b, "Intake manifold pressure"},
	{0x0c, "Engine speed"},           {0x0d, "Vehicle speed"},
	{0x0e, "Timing advance"},         {0x0f, "Intake air temperature"},
	{0x10, "Air flow (MAF)"},         {0x11, "Throttle position"},
	{0x14, "O2 sensor B1S1"},         {0x15, "O2 sensor B1S2"},
	{0x18, "O2 sensor B2S1"},         {0x19, "O2 sensor B2S2"},
	{0x1c, "OBD standard"},           {0x1f, "Run time since start"},
	{0x21, "Distance with MIL on"},   {0x2c, "Commanded EGR"},
	{0x2e, "Commanded evap purge"},   {0x2f, "Fuel level"},
	{0x30, "Warm-ups since clear"},   {0x31, "Distance since clear"},
	{0x33, "Barometric pressure"},    {0x3c, "Catalyst temp B1S1"},
	{0x3d, "Catalyst temp B2S1"},     {0x42, "Module voltage"},
	{0x43, "Absolute load"},          {0x44, "Commanded air-fuel ratio"},
	{0x45, "Relative throttle"},      {0x46, "Ambient air temperature"},
	{0x47, "Throttle position B"},    {0x49, "Pedal position D"},
	{0x4a, "Pedal position E"},       {0x4c, "Commanded throttle"},
	{0x4d, "Run time with MIL on"},   {0x4e, "Time since codes cleared"},
	{0x51, "Fuel type"},              {0x5c, "Engine oil temperature"},
	{0x5e, "Fuel rate"},              {0xa4, "Transmission actual gear"},
	{0xa6, "Odometer"},
};

static const char *pid_name(uint8_t pid)
{
	for (size_t i = 0; i < OP_ARRAY_SIZE(PID_NAMES); i++) {
		if (PID_NAMES[i].pid == pid)
			return PID_NAMES[i].name;
	}
	return "PID";
}

/* d points at the data bytes after "41 <pid>". Returns 0 if not decoded. */
static int pid_decode(uint8_t pid, const uint8_t *d, size_t n, char *out, size_t outsz)
{
	unsigned a = n > 0 ? d[0] : 0, b = n > 1 ? d[1] : 0;
	unsigned ab = (a << 8) | b;

	switch (pid) {
	case 0x04: case 0x11: case 0x2c: case 0x2e: case 0x2f: case 0x45: case 0x47:
	case 0x49: case 0x4a: case 0x4c:
		if (n < 1) return 0;
		snprintf(out, outsz, "%.1f %%", a * 100.0 / 255.0);
		return 1;
	case 0x05: case 0x0f: case 0x46: case 0x5c:
		if (n < 1) return 0;
		snprintf(out, outsz, "%d C", (int)a - 40);
		return 1;
	case 0x06: case 0x07: case 0x08: case 0x09:
		if (n < 1) return 0;
		snprintf(out, outsz, "%+.1f %%", ((int)a - 128) * 100.0 / 128.0);
		return 1;
	case 0x0a:
		if (n < 1) return 0;
		snprintf(out, outsz, "%u kPa", a * 3);
		return 1;
	case 0x0b: case 0x33:
		if (n < 1) return 0;
		snprintf(out, outsz, "%u kPa", a);
		return 1;
	case 0x0c:
		if (n < 2) return 0;
		snprintf(out, outsz, "%.0f rpm", ab / 4.0);
		return 1;
	case 0x0d:
		if (n < 1) return 0;
		snprintf(out, outsz, "%u km/h", a);
		return 1;
	case 0x0e:
		if (n < 1) return 0;
		snprintf(out, outsz, "%.1f deg", a / 2.0 - 64.0);
		return 1;
	case 0x10:
		if (n < 2) return 0;
		snprintf(out, outsz, "%.2f g/s", ab / 100.0);
		return 1;
	case 0x14: case 0x15: case 0x18: case 0x19:
		if (n < 2) return 0;
		snprintf(out, outsz, "%.3f V", a / 200.0);
		return 1;
	case 0x1f: case 0x4d: case 0x4e:
		if (n < 2) return 0;
		snprintf(out, outsz, "%u %s", ab, pid == 0x1f ? "s" : "min");
		return 1;
	case 0x21: case 0x31:
		if (n < 2) return 0;
		snprintf(out, outsz, "%u km", ab);
		return 1;
	case 0x30:
		if (n < 1) return 0;
		snprintf(out, outsz, "%u", a);
		return 1;
	case 0x3c: case 0x3d:
		if (n < 2) return 0;
		snprintf(out, outsz, "%.1f C", ab / 10.0 - 40.0);
		return 1;
	case 0x42:
		if (n < 2) return 0;
		snprintf(out, outsz, "%.3f V", ab / 1000.0);
		return 1;
	case 0x43:
		if (n < 2) return 0;
		snprintf(out, outsz, "%.1f %%", ab * 100.0 / 255.0);
		return 1;
	case 0x44:
		if (n < 2) return 0;
		snprintf(out, outsz, "%.3f lambda", ab / 32768.0);
		return 1;
	case 0x5e:
		if (n < 2) return 0;
		snprintf(out, outsz, "%.2f L/h", ab / 20.0);
		return 1;
	case 0xa4:
		if (n < 4) return 0;
		snprintf(out, outsz, "gear %u, ratio %.3f", d[1] >> 4, ((d[2] << 8) | d[3]) / 1000.0);
		return 1;
	case 0xa6:
		if (n < 4) return 0;
		snprintf(out, outsz, "%.1f km",
			 (((unsigned long)d[0] << 24) | ((unsigned long)d[1] << 16) |
			  ((unsigned long)d[2] << 8) | d[3]) / 10.0);
		return 1;
	default:
		return 0;
	}
}

static void obd_print_codes(uint8_t mode, const char *label)
{
	const uint8_t req[] = {mode};
	int cnt = obd_query(req, 1, 1500);
	int total = 0;
	for (int i = 0; i < cnt; i++) {
		const uds_resp_t *d = &g_obd[i];
		if (d->len < 2 || d->payload[0] != (uint8_t)(mode + 0x40))
			continue;
		for (size_t k = 2; k + 1 < d->len; k += 2) {
			if (d->payload[k] == 0 && d->payload[k + 1] == 0)
				continue;
			char code[6];
			dtc_format(d->payload[k], d->payload[k + 1], code);
			printf("%s code: %s (from %03X)\n", label, code, d->rx_id);
			total++;
		}
	}
	if (!total)
		printf("%s codes: none\n", label);
}

static int obd_dump_all(void)
{
	/* Which PIDs does anyone support? Ask the bitmaps 00, 20, 40, ... */
	static uint8_t supported[256];
	memset(supported, 0, sizeof(supported));
	int responders = 0;

	for (unsigned base = 0; base < 0x100; base += 0x20) {
		const uint8_t req[] = {0x01, (uint8_t)base};
		int n = obd_query(req, 2, base ? 800 : 1000);
		int more = 0;
		if (base == 0)
			responders = n;
		for (int i = 0; i < n; i++) {
			const uds_resp_t *r = &g_obd[i];
			if (r->len < 6 || r->payload[0] != 0x41 || r->payload[1] != base)
				continue;
			for (int bit = 0; bit < 32; bit++) {
				if (r->payload[2 + bit / 8] & (0x80 >> (bit % 8)))
					supported[base + bit + 1] = 1;
			}
			if (r->payload[5] & 0x01)
				more = 1;
		}
		if (!more)
			break;
	}
	if (!responders)
		return 0;

	printf("\nEvery supported value (mode 01):\n");
	int shown = 0;
	for (unsigned pid = 1; pid < 0x100 && !op_interrupted; pid++) {
		if (!supported[pid] || (pid % 0x20) == 0)
			continue;
		const uint8_t req[] = {0x01, (uint8_t)pid};
		int n = obd_query(req, 2, 800);
		for (int i = 0; i < n; i++) {
			const uds_resp_t *r = &g_obd[i];
			if (r->len < 3 || r->payload[0] != 0x41 || r->payload[1] != pid)
				continue;
			char val[64];
			printf("  %03X  %02X  %-26s ", r->rx_id, pid, pid_name((uint8_t)pid));
			if (pid_decode((uint8_t)pid, r->payload + 2, r->len - 2, val, sizeof(val)))
				printf("%s\n", val);
			else {
				print_hex(r->payload + 2, r->len - 2);
				printf("\n");
			}
			shown++;
		}
	}
	printf("  %d value(s).\n\n", shown);

	/* Mode 09: calibration id and module name */
	const uint8_t cal[] = {0x09, 0x04};
	int n = obd_query(cal, 2, 1500);
	for (int i = 0; i < n; i++) {
		const uds_resp_t *r = &g_obd[i];
		if (r->len > 3 && r->payload[0] == 0x49 && r->payload[1] == 0x04) {
			size_t cl = r->len - 3;
			while (cl > 0 && r->payload[3 + cl - 1] < 0x20)
				cl--;
			printf("Calibration (%03X): ", r->rx_id);
			print_ascii(r->payload + 3, cl);
			printf("\n");
		}
	}
	const uint8_t nam[] = {0x09, 0x0a};
	n = obd_query(nam, 2, 1500);
	for (int i = 0; i < n; i++) {
		const uds_resp_t *r = &g_obd[i];
		if (r->len > 3 && r->payload[0] == 0x49 && r->payload[1] == 0x0a) {
			printf("Module name (%03X): ", r->rx_id);
			print_ascii(r->payload + 3, r->len - 3);
			printf("\n");
		}
	}

	obd_print_codes(0x07, "Pending");
	obd_print_codes(0x0a, "Permanent");
	return shown;
}

/* ---------- dtc ---------- */

static const char *uds_dtc_state(uint8_t st)
{
	if (st & 0x08)
		return "confirmed";
	if (st & 0x04)
		return "pending";
	if (st & 0x01)
		return "failing now";
	return "stored";
}

/* Returns the number of codes, -1 if the module offers no code read, -2 if silent. */
static int dtc_read_module(const char *name, uint32_t tx, uint32_t rx)
{
	uds_resp_t r;
	int rc;
	int last_nrc = -1;

	/* UDS: 19 02 <status mask> -> 59 02 <mask> { hi lo failure-type status } */
	const uint8_t uds[] = {0x19, 0x02, 0xff};
	rc = diag_request(tx, rx, uds, sizeof(uds), 2500, &r);
	if (rc != DIAG_OK)
		return -2;
	if (r.len >= 3 && r.payload[0] == 0x59) {
		int count = 0;
		printf("%s (%03X/%03X), UDS:\n", name, tx, rx);
		for (size_t k = 3; k + 3 < r.len; k += 4) {
			char code[6];
			dtc_format(r.payload[k], r.payload[k + 1], code);
			printf("  %s-%02X  %s (status 0x%02x)\n", code, r.payload[k + 2],
			       uds_dtc_state(r.payload[k + 3]), r.payload[k + 3]);
			count++;
		}
		if (!count)
			printf("  no codes\n");
		return count;
	}
	if (r.len >= 3 && r.payload[0] == 0x7f)
		last_nrc = r.payload[2];

	/* KWP2000: 18 <status> FF 00 -> 58 <count> { hi lo status } */
	const uint8_t kwp_a[] = {0x18, 0x02, 0xff, 0x00};
	const uint8_t kwp_b[] = {0x18, 0x00, 0xff, 0x00};
	const uint8_t *tries[] = {kwp_a, kwp_b};
	for (size_t t = 0; t < 2; t++) {
		rc = diag_request(tx, rx, tries[t], 4, 2500, &r);
		if (rc != DIAG_OK)
			continue;
		if (r.len >= 2 && r.payload[0] == 0x58) {
			int count = 0;
			printf("%s (%03X/%03X), KWP2000:\n", name, tx, rx);
			for (size_t k = 2; k + 2 < r.len; k += 3) {
				char code[6];
				dtc_format(r.payload[k], r.payload[k + 1], code);
				printf("  %s  (status 0x%02x)\n", code, r.payload[k + 2]);
				count++;
			}
			if (!count)
				printf("  no codes\n");
			return count;
		}
		if (r.len >= 3 && r.payload[0] == 0x7f)
			last_nrc = r.payload[2];
	}

	printf("%s (%03X/%03X): no code read offered", name, tx, rx);
	if (last_nrc >= 0)
		printf(" (NRC 0x%02x %s)", last_nrc, uds_nrc_label(last_nrc));
	printf("\n");
	return -1;
}

static int cmd_dtc(int argc, char **argv)
{
	uint32_t tx = 0x7e0, rx = 0x7e8;
	int all = 0;
	for (int i = 1; i < argc; i++) {
		int p = parse_txrx(argc, argv, &i, &tx, &rx);
		if (p < 0)
			return 2;
		if (p)
			continue;
		if (opt_is(argv[i], "-a", "--all")) {
			all = 1;
			continue;
		}
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option("dtc", argv[i]);
	}
	if (ensure_open() != 0)
		return 1;

	int answered = 0;
	if (all) {
		for (size_t m = 0; m < FCA_MODULE_COUNT && !op_interrupted; m++) {
			int n = dtc_read_module(FCA_MODULES[m].name, FCA_MODULES[m].tx,
						FCA_MODULES[m].rx);
			if (n != -2)
				answered++;
			link_close();
		}
		if (!answered)
			op_log_err("No module answered. Run `openport doctor`");
	} else {
		int n = dtc_read_module("Module", tx, rx);
		if (n == -2)
			op_log_err("No answer from %03X", tx);
		else
			answered = 1;
		link_close();
	}
	if (answered)
		printf("\nEmissions codes that light the MIL are also in `openport obd`.\n");
	return answered ? 0 : 1;
}

/* ---------- ident ---------- */

static int cmd_ident(int argc, char **argv)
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
			return bad_option("ident", argv[i]);
	}
	if (ensure_open() != 0)
		return 1;

	uds_resp_t r;
	if (module_alive(tx, rx, &r) != DIAG_OK) {
		op_log_err("No answer from %03X", tx);
		link_close();
		return 1;
	}
	printf("Module %03X/%03X, transport %s\n", tx, rx, uds_tp_name(g_link.tp));

	int found = 0;

	/* UDS identification registers */
	int unsupported = 0, silent = 0;
	for (size_t d = 0; d < OP_ARRAY_SIZE(KNOWN_DIDS) && !op_interrupted; d++) {
		if (read_did(tx, rx, KNOWN_DIDS[d], &r) != DIAG_OK) {
			if (++silent >= 3)
				break;
			continue;
		}
		silent = 0;
		if (r.len >= 3 && r.payload[0] == 0x7f) {
			if (r.payload[2] == 0x11 && ++unsupported >= 2)
				break; /* this module does not speak service 22 */
			continue;
		}
		if (r.len > 3 && r.payload[0] == 0x62) {
			printf("  22 %04X  ", KNOWN_DIDS[d]);
			if (is_printable(r.payload + 3, r.len - 3))
				print_ascii(r.payload + 3, r.len - 3);
			else
				print_hex(r.payload + 3, r.len - 3);
			printf("\n");
			found++;
		}
	}

	/* KWP2000 ReadECUIdentification, options 80-9F */
	unsupported = 0;
	silent = 0;
	for (unsigned opt = 0x80; opt <= 0x9f && !op_interrupted; opt++) {
		const uint8_t req[] = {0x1a, (uint8_t)opt};
		if (diag_request(tx, rx, req, 2, 2000, &r) != DIAG_OK) {
			if (++silent >= 3)
				break;
			continue;
		}
		silent = 0;
		if (r.len >= 3 && r.payload[0] == 0x7f) {
			if (r.payload[2] == 0x11 && ++unsupported >= 2)
				break;
			continue;
		}
		if (r.len > 2 && r.payload[0] == 0x5a) {
			printf("  1A %02X    ", opt);
			if (is_printable(r.payload + 2, r.len - 2))
				print_ascii(r.payload + 2, r.len - 2);
			else
				print_hex(r.payload + 2, r.len - 2);
			printf("\n");
			found++;
		}
	}

	if (!found)
		printf("  the module answers but gave no identification in the default session\n");
	link_close();
	return found ? 0 : 1;
}

/* ---------- blocks ---------- */

static int cmd_blocks(int argc, char **argv)
{
	uint32_t tx = 0x7e0, rx = 0x7e8;
	unsigned service = 0x21;
	long from = -1, to = -1;
	const char *outfile = NULL;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		int p = parse_txrx(argc, argv, &i, &tx, &rx);
		if (p < 0)
			return 2;
		if (p)
			continue;
		if (opt_is(a, "-s", "--service") || opt_is(a, NULL, "--from") ||
		    opt_is(a, NULL, "--to") || opt_is(a, "-o", "--output")) {
			if (++i >= argc) {
				fprintf(stderr, "%s needs a value\n", a);
				return 2;
			}
			if (opt_is(a, "-s", "--service"))
				service = (unsigned)strtoul(argv[i], NULL, 16);
			else if (opt_is(a, NULL, "--from"))
				from = strtol(argv[i], NULL, 16);
			else if (opt_is(a, NULL, "--to"))
				to = strtol(argv[i], NULL, 16);
			else
				outfile = argv[i];
			continue;
		}
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option("blocks", a);
	}
	if (service != 0x21 && service != 0x22 && service != 0x1a) {
		fprintf(stderr, "blocks: service must be 21, 22 or 1A\n");
		return 2;
	}
	int wide = (service == 0x22);
	if (from < 0)
		from = wide ? 0xf100 : 0x00;
	if (to < 0)
		to = wide ? 0xf1ff : 0xff;
	if (from > to || to > (wide ? 0xffff : 0xff)) {
		fprintf(stderr, "blocks: bad range\n");
		return 2;
	}

	if (ensure_open() != 0)
		return 1;

	FILE *fp = NULL;
	if (outfile) {
		fp = fopen(outfile, "w");
		if (!fp)
			op_log_warn("Cannot write %s", outfile);
		else
			fprintf(fp, "# openport %s blocks, module %03X/%03X, service %02X\n",
				OPENPORT_VERSION, tx, rx, service);
	}

	op_log_info("Service %02X, ids %0*lX-%0*lX on %03X/%03X", service, wide ? 4 : 2, from,
		    wide ? 4 : 2, to, tx, rx);

	int found = 0, refused = 0, silent = 0, unsupported = 0;
	for (long id = from; id <= to && !op_interrupted; id++) {
		uint8_t req[3];
		size_t n = 0;
		req[n++] = (uint8_t)service;
		if (wide)
			req[n++] = (uint8_t)(id >> 8);
		req[n++] = (uint8_t)(id & 0xff);

		uds_resp_t r;
		if (diag_request(tx, rx, req, n, 2000, &r) != DIAG_OK) {
			if (++silent >= 4) {
				op_log_err("The module stopped answering at id %lX", id);
				break;
			}
			continue;
		}
		silent = 0;
		if (r.len >= 3 && r.payload[0] == 0x7f) {
			refused++;
			if (r.payload[2] == 0x11 && ++unsupported >= 3 && !found) {
				printf("This module does not offer service %02X in the default session.\n",
				       service);
				break;
			}
			continue;
		}
		if (r.len > n && r.payload[0] == (uint8_t)(service + 0x40)) {
			char hex[3 * 256 + 4];
			size_t dl = r.len - n;
			op_hex_format(hex, sizeof(hex), r.payload + n, dl > 256 ? 256 : dl);
			printf("%02X %0*lX  %s  |", service, wide ? 4 : 2, id, hex);
			print_ascii(r.payload + n, dl);
			printf("|\n");
			if (fp)
				fprintf(fp, "%02X %0*lX  %s\n", service, wide ? 4 : 2, id, hex);
			found++;
		}
	}

	printf("\n%d block(s) answered, %d refused.\n", found, refused);
	if (fp)
		fclose(fp);
	link_close();
	return found ? 0 : 1;
}

/* ---------- request / poll ---------- */

static int parse_request_args(const char *cmd, int argc, char **argv, uint32_t *tx, uint32_t *rx,
			      uint8_t *req, size_t *n, int *interval_ms, int *duration)
{
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		int p = parse_txrx(argc, argv, &i, tx, rx);
		if (p < 0)
			return 2;
		if (p)
			continue;
		if (interval_ms && (opt_is(a, "-n", "--interval") || opt_is(a, "-d", "--duration"))) {
			if (++i >= argc) {
				fprintf(stderr, "%s needs a value\n", a);
				return 2;
			}
			if (opt_is(a, "-n", "--interval"))
				*interval_ms = atoi(argv[i]);
			else
				*duration = atoi(argv[i]);
			continue;
		}
		if (a[0] != '-') {
			if (parse_hex_bytes(argc, argv, &i, req, 7, n) != 0) {
				fprintf(stderr, "openport %s: bad hex bytes (at most 7)\n", cmd);
				return 2;
			}
			continue;
		}
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option(cmd, a);
	}
	if (*n == 0) {
		fprintf(stderr, "Usage: openport %s <hex bytes> [-t tx] [-r rx]\n", cmd);
		fprintf(stderr, "Example: openport %s 21 01 -t 7e1 -r 7e9\n", cmd);
		return 2;
	}
	if (!sid_is_read(req[0])) {
		fprintf(stderr,
			"openport %s: service %02X is not a read service. This tool only reads.\n"
			"Allowed: 01 02 03 06 07 09 0A 12 13 17 18 19 1A 21 22 3E\n",
			cmd, req[0]);
		return 2;
	}
	return 0;
}

static int cmd_request(int argc, char **argv)
{
	uint32_t tx = 0x7e0, rx = 0x7e8;
	uint8_t req[8];
	size_t n = 0;
	int rc = parse_request_args("request", argc, argv, &tx, &rx, req, &n, NULL, NULL);
	if (rc)
		return rc;
	if (ensure_open() != 0)
		return 1;

	uds_resp_t r;
	if (diag_request(tx, rx, req, n, 2500, &r) != DIAG_OK) {
		op_log_err("No answer from %03X", tx);
		link_close();
		return 1;
	}
	printf("%03X > ", tx);
	print_hex(req, n);
	printf("\n%03X < ", r.rx_id);
	print_answer(&r);
	link_close();
	return (r.len >= 1 && r.payload[0] == 0x7f) ? 1 : 0;
}

static int cmd_poll(int argc, char **argv)
{
	uint32_t tx = 0x7e0, rx = 0x7e8;
	uint8_t req[8];
	size_t n = 0;
	int interval_ms = 250, duration = 0;
	int rc = parse_request_args("poll", argc, argv, &tx, &rx, req, &n, &interval_ms, &duration);
	if (rc)
		return rc;
	if (interval_ms < 50)
		interval_ms = 50;
	if (ensure_open() != 0)
		return 1;

	op_log_info("Polling every %d ms. A line is printed when the answer changes. Ctrl+C stops",
		    interval_ms);

	static uint8_t last[4096];
	size_t last_len = 0;
	int have = 0, misses = 0;
	unsigned long reads = 0, changes = 0;
	long long start = op_now_ms();
	long long end = duration > 0 ? start + (long long)duration * 1000 : 0;

	while (!op_interrupted && (!end || op_now_ms() < end)) {
		long long t0 = op_now_ms();
		uds_resp_t r;
		if (diag_request(tx, rx, req, n, 1500, &r) != DIAG_OK) {
			if (++misses >= 5) {
				op_log_err("The module stopped answering");
				break;
			}
			continue;
		}
		misses = 0;
		reads++;
		if (!have || r.len != last_len || memcmp(r.payload, last, r.len) != 0) {
			printf("[%7.2f] ", (op_now_ms() - start) / 1000.0);
			if (have && r.len == last_len && !(r.len >= 1 && r.payload[0] == 0x7f)) {
				/* mark the bytes that moved */
				for (size_t k = 0; k < r.len; k++)
					printf("%s%02x%s", k ? " " : "", r.payload[k],
					       r.payload[k] != last[k] ? "*" : "");
				printf("\n");
			} else {
				print_answer(&r);
			}
			memcpy(last, r.payload, r.len);
			last_len = r.len;
			if (have)
				changes++;
			have = 1;
		}
		long long spent = op_now_ms() - t0;
		if (spent < interval_ms)
			usleep((useconds_t)(interval_ms - spent) * 1000);
	}

	printf("\n%lu reads, %lu changes. A * marks a byte that changed.\n", reads, changes);
	link_close();
	return reads ? 0 : 1;
}

/* ---------- watch ---------- */

#define WATCH_VALUES 8

typedef struct {
	uint32_t id;
	uint8_t len;
	uint8_t last[8];
	uint8_t noisy;                      /* bit per byte: changes on its own */
	uint8_t nvalues[8];
	uint8_t values[8][WATCH_VALUES];    /* distinct values seen while watching */
	uint16_t changes[8];
	unsigned long frames;
} watch_id_t;

static watch_id_t g_watch[STAT_IDS];
static size_t g_watch_n;

static watch_id_t *watch_get(uint32_t id)
{
	for (size_t i = 0; i < g_watch_n; i++) {
		if (g_watch[i].id == id)
			return &g_watch[i];
	}
	if (g_watch_n >= STAT_IDS)
		return NULL;
	watch_id_t *w = &g_watch[g_watch_n++];
	memset(w, 0, sizeof(*w));
	w->id = id;
	return w;
}

static void watch_value(watch_id_t *w, int byte, uint8_t v)
{
	for (int k = 0; k < w->nvalues[byte]; k++) {
		if (w->values[byte][k] == v)
			return;
	}
	if (w->nvalues[byte] < WATCH_VALUES)
		w->values[byte][w->nvalues[byte]] = v;
	if (w->nvalues[byte] < 255)
		w->nvalues[byte]++;
}

static int cmd_watch(int argc, char **argv)
{
	int baseline = 5, duration = 30;
	int have_id = 0;
	uint32_t only_id = 0;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (opt_is(a, "-B", "--baseline") || opt_is(a, "-d", "--duration") ||
		    opt_is(a, "-i", "--id")) {
			if (++i >= argc) {
				fprintf(stderr, "%s needs a value\n", a);
				return 2;
			}
			if (opt_is(a, "-B", "--baseline"))
				baseline = atoi(argv[i]);
			else if (opt_is(a, "-d", "--duration"))
				duration = atoi(argv[i]);
			else {
				only_id = (uint32_t)strtoul(argv[i], NULL, 16);
				have_id = 1;
			}
			continue;
		}
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option("watch", a);
	}
	if (baseline < 1)
		baseline = 1;

	if (ensure_open() != 0)
		return 1;
	if (op_connect(&g_op, OP_CH_CAN, OP_FLAG_SNIFF_MODE | OP_FLAG_CAN_ID_BOTH, g_opts.baud) !=
	    OP_OK)
		return 1;
	int frc = have_id ? op_setup_pass_id(&g_op, 0x1fffffff, only_id) : op_setup_pass_all(&g_op);
	if (frc != OP_OK)
		op_log_warn("Filter setup failed, continuing anyway");

	g_watch_n = 0;
	printf("Step 1: learning for %d s. Touch nothing.\n", baseline);

	long long start = op_now_ms();
	long long learn_end = start + (long long)baseline * 1000;
	long long end = duration > 0 ? learn_end + (long long)duration * 1000 : 0;
	int learning = 1;
	unsigned long events = 0;

	while (!op_interrupted) {
		long long now = op_now_ms();
		if (learning && now >= learn_end) {
			learning = 0;
			if (!g_watch_n) {
				printf("Nothing was heard. Check key ON, then run `openport doctor`.\n");
				break;
			}
			printf("Step 2: watching %zu ids. Do the thing now "
			       "(move the shifter, press the brake...).\n", g_watch_n);
			if (duration > 0)
				printf("        Stops after %d s, or at Ctrl+C.\n", duration);
			else
				printf("        Ctrl+C stops.\n");
		}
		if (!learning && end && now >= end)
			break;

		op_msg_t m;
		op_poll(&g_op, 50);
		while (op_queue_pop(&g_op, &m, 1)) {
			if (op_msg_is_tx(&m) || m.len < 4)
				continue;
			uint32_t id = op_id_from_bytes(m.data) & 0x1fffffff;
			if (have_id && id != only_id)
				continue;
			size_t dl = m.len - 4;
			if (dl > 8)
				dl = 8;
			const uint8_t *d = m.data + 4;

			watch_id_t *w = watch_get(id);
			if (!w)
				continue;
			int first = (w->frames == 0);
			w->frames++;
			if (first) {
				memcpy(w->last, d, dl);
				w->len = (uint8_t)dl;
				if (!learning)
					printf("[%7.2f] ID %03x  new id\n",
					       (op_now_ms() - learn_end) / 1000.0, id);
				for (size_t b = 0; b < dl; b++)
					watch_value(w, (int)b, d[b]);
				continue;
			}
			for (size_t b = 0; b < dl && b < w->len; b++) {
				if (d[b] == w->last[b])
					continue;
				if (learning) {
					w->noisy |= (uint8_t)(1u << b);
				} else if (!(w->noisy & (1u << b))) {
					watch_value(w, (int)b, d[b]);
					if (++w->changes[b] > 40) {
						w->noisy |= (uint8_t)(1u << b);
						printf("[%7.2f] ID %03x  byte %zu ignored from now on: "
						       "it keeps changing\n",
						       (op_now_ms() - learn_end) / 1000.0, id, b);
					} else {
						printf("[%7.2f] ID %03x  byte %zu: %02x -> %02x\n",
						       (op_now_ms() - learn_end) / 1000.0, id, b,
						       w->last[b], d[b]);
						events++;
					}
				}
				w->last[b] = d[b];
			}
		}
	}

	op_disconnect(&g_op);

	if (g_watch_n && !learning) {
		printf("\n%lu change(s). Bytes that took a few distinct values (good candidates):\n",
		       events);
		int cands = 0;
		for (size_t i = 0; i < g_watch_n; i++) {
			watch_id_t *w = &g_watch[i];
			for (int b = 0; b < w->len; b++) {
				if ((w->noisy & (1u << b)) || w->changes[b] == 0)
					continue;
				if (w->nvalues[b] < 2 || w->nvalues[b] > WATCH_VALUES)
					continue;
				printf("  ID %03x  byte %d  values:", w->id, b);
				for (int k = 0; k < w->nvalues[b]; k++)
					printf(" %02x", w->values[b][k]);
				printf("\n");
				cands++;
			}
		}
		if (!cands)
			printf("  none\n");
		else
			printf("Follow one with: openport log -i <id>\n");
	}
	return g_watch_n ? 0 : 1;
}

/* ---------- discover ---------- */

static int cmd_discover(int argc, char **argv)
{
	long from = 0x700, to = 0x7ff;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (opt_is(a, NULL, "--from") || opt_is(a, NULL, "--to")) {
			if (++i >= argc) {
				fprintf(stderr, "%s needs a hex id\n", a);
				return 2;
			}
			if (opt_is(a, NULL, "--from"))
				from = strtol(argv[i], NULL, 16);
			else
				to = strtol(argv[i], NULL, 16);
			continue;
		}
		int g = try_global(argc, argv, &i);
		if (g < 0)
			return 2;
		if (!g)
			return bad_option("discover", a);
	}
	if (from < 0x100 || to > 0x7ff || from > to) {
		fprintf(stderr, "discover: range must be within 100-7FF\n");
		return 2;
	}
	if (ensure_open() != 0)
		return 1;
	if (op_connect(&g_op, OP_CH_CAN, OP_FLAG_CAN_ID_BOTH, g_opts.baud) != OP_OK)
		return 1;
	if (op_setup_pass_all(&g_op) != OP_OK) {
		op_log_err("The cable refused the pass filter");
		op_disconnect(&g_op);
		return 1;
	}

	op_log_info("TesterPresent to every id %03lX-%03lX @ %u baud", from, to, g_opts.baud);
	printf("%-6s %-6s %s\n", "TX", "RX", "Answer");

	int found = 0;
	for (long tx = from; tx <= to && !op_interrupted; tx++) {
		if (tx == UDS_FUNCTIONAL_ID)
			continue;
		uint8_t frame[12];
		op_id_to_bytes((uint32_t)tx, frame);
		memset(frame + 4, 0, 8);
		frame[4] = 0x02;
		frame[5] = 0x3e;
		frame[6] = 0x00;
		op_queue_clear(&g_op);
		if (op_transmit(&g_op, frame, sizeof(frame), 0, 100000) != 0)
			break;

		long long end = op_now_ms() + 60;
		int hit = 0;
		while (!hit && op_now_ms() < end) {
			op_msg_t m;
			op_poll(&g_op, 15);
			while (!hit && op_queue_pop(&g_op, &m, 1)) {
				if (op_msg_is_tx(&m) || m.len < 6)
					continue;
				uint32_t rid = op_id_from_bytes(m.data) & 0x1fffffff;
				const uint8_t *d = m.data + 4;
				size_t dl = m.len - 4;
				int positive = dl >= 2 && (d[0] & 0xf0) == 0 && d[1] == 0x7e;
				int negative = dl >= 3 && d[0] == 0x03 && d[1] == 0x7f && d[2] == 0x3e;
				if (!positive && !negative)
					continue;
				printf("%03lX    %03X    %s", tx, rid,
				       positive ? "TesterPresent OK" : "negative");
				if (negative && dl >= 4)
					printf(" 0x%02x (%s)", d[3], uds_nrc_label(d[3]));
				printf("\n");
				hit = 1;
				found++;
			}
		}
	}

	op_disconnect(&g_op);
	printf("\n%d module address(es) answered.\n", found);
	if (found)
		printf("Use them with -t TX -r RX in probe, ident, dtc, blocks.\n");
	return found ? 0 : 1;
}
