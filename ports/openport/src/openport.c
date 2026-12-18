/*
 * OpenPort 2.0 firmware protocol: AT commands out, text replies and binary
 * packets back, all on one serial stream.
 *
 *   text reply    "ar" + lowercase letter + text + "\r\n"   (aro, arf, arr, are, ari)
 *   binary packet 'a' 'r' <channel> <len> <type> <payload>  (total = len + 4)
 *                 CAN / ISO15765 payload = 4-byte timestamp + message data
 */
#include "openport.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint16_t op_next_seq(openport_t *op)
{
	op->seq = (uint16_t)((op->seq + 1) & 0xffff);
	if (op->seq == 0)
		op->seq = 1;
	return op->seq;
}

/* ---------- queues ---------- */

static void op_queue_push(openport_t *op, const op_msg_t *msg)
{
	size_t next = (op->q_tail + 1) % OP_MSG_QUEUE;
	if (next == op->q_head) {
		op->q_head = (op->q_head + 1) % OP_MSG_QUEUE;
		op->q_dropped++;
	}
	op->queue[op->q_tail] = *msg;
	op->q_tail = next;
}

size_t op_queue_count(const openport_t *op)
{
	if (op->q_tail >= op->q_head)
		return op->q_tail - op->q_head;
	return OP_MSG_QUEUE - op->q_head + op->q_tail;
}

size_t op_queue_pop(openport_t *op, op_msg_t *out, size_t max)
{
	size_t n = 0;
	while (n < max && op->q_head != op->q_tail) {
		out[n++] = op->queue[op->q_head];
		op->q_head = (op->q_head + 1) % OP_MSG_QUEUE;
	}
	return n;
}

void op_queue_clear(openport_t *op)
{
	op->q_head = op->q_tail = 0;
}

int op_msg_is_tx(const op_msg_t *m)
{
	return m->type == OP_PKT_TX_DONE || m->type == OP_PKT_TX_LB_MSG ||
	       m->type == OP_PKT_LB_END_IND || m->type == OP_PKT_LB_START_IND;
}

static void op_text_push(openport_t *op, const uint8_t *s, size_t n)
{
	while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n'))
		n--;
	if (n >= OP_TEXT_MAX)
		n = OP_TEXT_MAX - 1;
	size_t next = (op->t_tail + 1) % OP_TEXT_QUEUE;
	if (next == op->t_head)
		op->t_head = (op->t_head + 1) % OP_TEXT_QUEUE;
	memcpy(op->text[op->t_tail], s, n);
	op->text[op->t_tail][n] = '\0';
	op_log_debug(op->debug, "RX text: %s", op->text[op->t_tail]);
	op->t_tail = next;
}

static int op_text_pop(openport_t *op, char *out, size_t outsz)
{
	if (op->t_head == op->t_tail)
		return 0;
	snprintf(out, outsz, "%s", op->text[op->t_head]);
	op->t_head = (op->t_head + 1) % OP_TEXT_QUEUE;
	return 1;
}

static void op_text_clear(openport_t *op)
{
	op->t_head = op->t_tail = 0;
}

/* ---------- stream parser ---------- */

static int is_channel_byte(uint8_t c)
{
	return (c >= 0x31 && c <= 0x36) || c == 0x43 || c == 0x44 || c == 0x53;
}

static int is_known_type(uint8_t t)
{
	switch (t) {
	case OP_PKT_NORM_MSG:
	case OP_PKT_TX_DONE:
	case OP_PKT_TX_LB_MSG:
	case OP_PKT_RX_END_IND:
	case OP_PKT_EXT_END_IND:
	case OP_PKT_LB_END_IND:
	case OP_PKT_RX_START_IND:
	case OP_PKT_LB_START_IND:
		return 1;
	default:
		return 0;
	}
}

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
	       (uint32_t)p[3];
}

static void op_parse_rx(openport_t *op)
{
	const uint8_t *b = op->rx_acc;
	size_t len = op->rx_acc_len;
	size_t off = 0;

	while (off < len) {
		if (b[off] != 'a') {
			op->rx_boundary = (b[off] == '\n' || b[off] == '\r');
			off++;
			continue;
		}
		if (off + 3 > len)
			break; /* need "ar?" */
		if (b[off + 1] != 'r') {
			op->rx_boundary = 0;
			off++;
			continue;
		}

		uint8_t c = b[off + 2];

		/* Text reply. Only at the start of a reply, so that the letters
		 * "are" inside other text or data are not taken for an error. */
		if (c >= 'a' && c <= 'z' && op->rx_boundary) {
			size_t nl = off + 3;
			while (nl < len && b[nl] != '\n')
				nl++;
			if (nl >= len) {
				if (len - off >= OP_TEXT_MAX) {
					op->rx_boundary = 0;
					off += 3;
					continue;
				}
				break; /* wait for the rest of the line */
			}
			op_text_push(op, b + off, nl - off);
			off = nl + 1;
			op->rx_boundary = 1;
			continue;
		}

		if (is_channel_byte(c)) {
			if (off + 5 > len)
				break;
			uint8_t pkt_len = b[off + 3];
			uint8_t type = b[off + 4];
			if (pkt_len >= 1 && is_known_type(type)) {
				size_t total = (size_t)pkt_len + 4;
				if (off + total > len)
					break;
				size_t plen = (size_t)pkt_len - 1;
				const uint8_t *payload = b + off + 5;
				if (plen >= 4) {
					op_msg_t msg;
					msg.ts_us = be32(payload);
					msg.type = type;
					msg.channel = c;
					msg.len = plen - 4;
					if (msg.len > OP_MSG_MAX)
						msg.len = OP_MSG_MAX;
					memcpy(msg.data, payload + 4, msg.len);
					op_queue_push(op, &msg);
				}
				off += total;
				op->rx_boundary = 1;
				continue;
			}
		}

		op->rx_boundary = 0;
		off++;
	}

	if (off > 0) {
		memmove(op->rx_acc, op->rx_acc + off, len - off);
		op->rx_acc_len = len - off;
	}
}

static void op_feed_rx(openport_t *op, const uint8_t *data, size_t len)
{
	if (op->raw_capture) {
		for (size_t i = 0; i < len; i++) {
			if (op->raw_tail_len == OP_RAW_TAIL) {
				memmove(op->raw_tail, op->raw_tail + 1, OP_RAW_TAIL - 1);
				op->raw_tail_len--;
			}
			op->raw_tail[op->raw_tail_len++] = data[i];
		}
	}

	while (len > 0) {
		size_t space = OP_RX_ACC_SIZE - op->rx_acc_len;
		if (space == 0) {
			op_log_warn("RX buffer overflow, discarding partial data");
			op->rx_acc_len = 0;
			op->rx_boundary = 0;
			space = OP_RX_ACC_SIZE;
		}
		size_t n = len < space ? len : space;
		memcpy(op->rx_acc + op->rx_acc_len, data, n);
		op->rx_acc_len += n;
		data += n;
		len -= n;
		op_parse_rx(op);
	}
}

int op_poll(openport_t *op, int timeout_ms)
{
	uint8_t chunk[2048];
	int n = serial_read(&op->serial, chunk, sizeof(chunk), timeout_ms);
	if (n <= 0)
		return n;
	if (op->debug) {
		char hex[3 * 64 + 8];
		size_t show = (size_t)n > 64 ? 64 : (size_t)n;
		op_hex_format(hex, sizeof(hex), chunk, show);
		op_log_debug(1, "RX %d bytes: %s%s", n, hex, n > 64 ? " ..." : "");
	}
	op_feed_rx(op, chunk, (size_t)n);
	return n;
}

/* ---------- commands ---------- */

static int op_write_cmd(openport_t *op, const char *cmd)
{
	size_t len = strlen(cmd);
	uint8_t buf[256];
	if (len + 2 > sizeof(buf))
		return -1;
	memcpy(buf, cmd, len);
	buf[len++] = '\r';
	buf[len++] = '\n';
	op_log_debug(op->debug, "TX cmd: %s", cmd);
	return serial_write(&op->serial, buf, len) < 0 ? -1 : 0;
}

static int op_write_bin(openport_t *op, const char *header, const uint8_t *payload, size_t plen)
{
	size_t hlen = strlen(header);
	uint8_t buf[512];
	if (hlen + plen > sizeof(buf))
		return -1;
	memcpy(buf, header, hlen);
	if (payload && plen)
		memcpy(buf + hlen, payload, plen);
	if (op->debug) {
		char hex[3 * 64 + 8];
		char head[96];
		size_t show = plen > 64 ? 64 : plen;
		snprintf(head, sizeof(head), "%s", header);
		head[strcspn(head, "\r\n")] = '\0';
		op_hex_format(hex, sizeof(hex), payload, show);
		op_log_debug(1, "TX cmd: %s + %zu bytes: %s", head, plen, hex);
	}
	return serial_write(&op->serial, buf, hlen + plen) < 0 ? -1 : 0;
}

static int find_token(const uint8_t *buf, size_t len, const char *tok, size_t *pos)
{
	size_t n = strlen(tok);
	if (len < n)
		return 0;
	for (size_t i = 0; i + n <= len; i++) {
		if (memcmp(buf + i, tok, n) == 0) {
			*pos = i;
			return 1;
		}
	}
	return 0;
}

/*
 * Wait for a text reply that starts with tok ("aro", "arf", "arr").
 * want_seq > 0: for "aro", skip acknowledgements that carry another number.
 * The parsed line is preferred. If the parser did not see it as a line, a
 * plain search of the bytes received during the wait is the fallback.
 */
static int op_wait_reply(openport_t *op, const char *tok, unsigned want_seq, int timeout_ms,
			 char *line, size_t linesz)
{
	long long end = op_now_ms() + timeout_ms;
	int rc = OP_TIMEOUT;
	char t[OP_TEXT_MAX];

	op->raw_tail_len = 0;
	op->raw_capture = 1;

	for (;;) {
		while (op_text_pop(op, t, sizeof(t))) {
			if (strncmp(t, "are", 3) == 0) {
				snprintf(op->last_error, sizeof(op->last_error), "%s", t);
				if (line)
					snprintf(line, linesz, "%s", t);
				rc = OP_DENIED;
				goto out;
			}
			if (strncmp(t, tok, 3) != 0)
				continue;
			if (want_seq && strcmp(tok, "aro") == 0) {
				char *endp = NULL;
				unsigned long v = strtoul(t + 3, &endp, 10);
				if (endp != t + 3 && v != want_seq)
					continue; /* stale acknowledgement */
			}
			if (line)
				snprintf(line, linesz, "%s", t);
			rc = OP_OK;
			goto out;
		}

		size_t pos;
		if (!want_seq && find_token(op->raw_tail, op->raw_tail_len, tok, &pos)) {
			size_t e = pos;
			while (e < op->raw_tail_len && op->raw_tail[e] != '\r' &&
			       op->raw_tail[e] != '\n')
				e++;
			int terminated = e < op->raw_tail_len;
			if (terminated || strcmp(tok, "arr") != 0) {
				if (line) {
					size_t n = e - pos;
					if (n >= linesz)
						n = linesz - 1;
					memcpy(line, op->raw_tail + pos, n);
					line[n] = '\0';
				}
				rc = OP_OK;
				goto out;
			}
		}

		long long now = op_now_ms();
		if (now >= end || op_interrupted)
			break;
		int w = (int)(end - now);
		if (op_poll(op, w > 50 ? 50 : w) < 0) {
			rc = OP_IOERR;
			break;
		}
	}
out:
	op->raw_capture = 0;
	return rc;
}

/* ---------- session ---------- */

static int parse_version(const uint8_t *buf, size_t len, char *out, size_t outsz)
{
	for (size_t i = 0; i + 3 < len; i++) {
		if (memcmp(buf + i, "ari", 3) != 0)
			continue;
		size_t start = i + 3;
		while (start < len && (buf[start] == ' ' || buf[start] == '\r' || buf[start] == '\n'))
			start++;
		size_t end = start;
		while (end < len && buf[end] != '\r' && buf[end] != '\n')
			end++;
		if (end >= len)
			return -1; /* line not complete yet */
		size_t n = end - start;
		if (n >= outsz)
			n = outsz - 1;
		memcpy(out, buf + start, n);
		out[n] = '\0';
		return 0;
	}
	return -1;
}

int op_open(openport_t *op, const char *path, int verbose, int debug)
{
	memset(op, 0, sizeof(*op));
	op->serial.fd = -1;
	op->verbose = verbose;
	op->debug = debug;
	op->rx_boundary = 1;
	snprintf(op->port_path, sizeof(op->port_path), "%s", path);

	for (int attempt = 1; attempt <= 3; attempt++) {
		if (serial_open(&op->serial, path, 115200) == 0)
			break;
		if (attempt == 3)
			return -1;
		op_log_warn("Serial open failed (attempt %d/3), retrying", attempt);
		usleep(300000);
	}
	errno = 0;
	if (op->serial.termios_skipped)
		op_log_verbose("termios setup skipped on %s", path);

	const char *ident = "\r\n\r\nati\r\n";
	op_log_debug(op->debug, "TX cmd: ati");
	if (serial_write(&op->serial, (const uint8_t *)ident, strlen(ident)) < 0)
		return -1;

	uint8_t acc[512];
	size_t acc_len = 0;
	long long end = op_now_ms() + 3000;
	while (op_now_ms() < end && !op_interrupted) {
		uint8_t chunk[128];
		int n = serial_read(&op->serial, chunk, sizeof(chunk), 50);
		if (n <= 0)
			continue;
		if (acc_len + (size_t)n > sizeof(acc))
			acc_len = 0;
		memcpy(acc + acc_len, chunk, (size_t)n);
		acc_len += (size_t)n;
		if (parse_version(acc, acc_len, op->firmware, sizeof(op->firmware)) == 0)
			break;
	}

	if (op->firmware[0] == '\0') {
		op_log_err("No firmware response on %s", path);
		op_log_err("Check the OTG cable, run `openport ports`, try -p /dev/serusb2");
		return -1;
	}
	op_log_debug(op->debug, "RX text: ari %s", op->firmware);

	if (op_write_cmd(op, "ata") != 0)
		return -1;
	if (op_wait_reply(op, "aro", 0, 3000, NULL, 0) != OP_OK) {
		op_log_err("Attach (ata) failed. The cable may be busy or this is the wrong device");
		return -1;
	}

	op->rx_acc_len = 0;
	op->rx_boundary = 1;
	op_text_clear(op);
	op_log_verbose("Firmware: %s", op->firmware);
	return 0;
}

int op_disconnect(openport_t *op)
{
	if (!op->channel_byte)
		return 0;
	char cmd[32];
	snprintf(cmd, sizeof(cmd), "atc%c", op->channel_byte);
	op_text_clear(op);
	op_write_cmd(op, cmd);
	op_wait_reply(op, "aro", 0, 500, NULL, 0);
	op->channel_byte = 0;
	op_queue_clear(op);
	return 0;
}

void op_close(openport_t *op)
{
	if (op->serial.fd < 0)
		return;
	op_disconnect(op);
	op_write_cmd(op, "atz");
	usleep(50000);
	serial_close(&op->serial);
}

int op_connect(openport_t *op, int channel_byte, unsigned flags, unsigned baud)
{
	char cmd[96];
	unsigned seq = op_next_seq(op);

	if (op->channel_byte)
		op_disconnect(op);

	snprintf(cmd, sizeof(cmd), "ato%c %u %u 0 %u", channel_byte, flags, baud, seq);
	op_text_clear(op);
	if (op_write_cmd(op, cmd) != 0)
		return OP_IOERR;
	int rc = op_wait_reply(op, "aro", seq, 3000, NULL, 0);
	if (rc != OP_OK) {
		if (rc == OP_DENIED)
			op_log_err("Channel open refused by the cable (%s)", op->last_error);
		else
			op_log_err("Channel open failed (ato). Check key ON and the OBD plug");
		return rc;
	}
	op->channel_byte = channel_byte;
	op_queue_clear(op);
	return OP_OK;
}

int op_set_filter(openport_t *op, int type, unsigned txflags, const uint8_t mask[4],
		  const uint8_t pattern[4], const uint8_t *flow)
{
	char header[64];
	uint8_t payload[12];
	size_t plen = 8;

	snprintf(header, sizeof(header), "atf%c %d %u 4\r\n", op->channel_byte, type, txflags);
	memcpy(payload, mask, 4);
	memcpy(payload + 4, pattern, 4);
	if (flow) {
		memcpy(payload + 8, flow, 4);
		plen = 12;
	}
	op_text_clear(op);
	if (op_write_bin(op, header, payload, plen) != 0)
		return OP_IOERR;
	return op_wait_reply(op, "arf", 0, 2000, NULL, 0);
}

int op_setup_pass_all(openport_t *op)
{
	const uint8_t z[4] = {0, 0, 0, 0};
	return op_set_filter(op, OP_FILTER_PASS, 0, z, z, NULL);
}

int op_setup_pass_id(openport_t *op, uint32_t mask, uint32_t id)
{
	uint8_t m[4], p[4];
	op_id_to_bytes(mask, m);
	op_id_to_bytes(id & mask, p);
	return op_set_filter(op, OP_FILTER_PASS, 0, m, p, NULL);
}

/*
 * ISO15765 flow-control filter, in J2534 terms:
 *   pattern      = the id the ECU answers on        (e.g. 7E8)
 *   flow control = the id the tester transmits on   (e.g. 7E0)
 * The firmware pads its own flow-control frames when the pad flag is set.
 */
int op_setup_flow_filter(openport_t *op, uint32_t tester_tx_id, uint32_t ecu_rx_id)
{
	const uint8_t mask[4] = {0xff, 0xff, 0xff, 0xff};
	uint8_t pattern[4], flow[4];
	op_id_to_bytes(ecu_rx_id, pattern);
	op_id_to_bytes(tester_tx_id, flow);
	return op_set_filter(op, OP_FILTER_FLOW_CTRL, OP_TXFLAG_ISO15765_PAD, mask, pattern, flow);
}

int op_transmit(openport_t *op, const uint8_t *data, size_t len, unsigned txflags,
		unsigned timeout_us)
{
	char header[96];
	snprintf(header, sizeof(header), "att%c %zu %u %u %u\r\n", op->channel_byte, len, txflags,
		 timeout_us, (unsigned)op_next_seq(op));
	return op_write_bin(op, header, data, len);
}

int op_read_voltage(openport_t *op, int pin, int *millivolts, int timeout_ms)
{
	char cmd[32];
	char line[OP_TEXT_MAX];
	long long end = op_now_ms() + timeout_ms;

	snprintf(cmd, sizeof(cmd), "atr %d", pin);
	op_text_clear(op);
	if (op_write_cmd(op, cmd) != 0)
		return OP_PIN_IOERR;

	for (;;) {
		long long now = op_now_ms();
		if (now >= end)
			return OP_PIN_TIMEOUT;
		int rc = op_wait_reply(op, "arr", 0, (int)(end - now), line, sizeof(line));
		if (rc == OP_DENIED)
			return OP_PIN_DENIED;
		if (rc == OP_IOERR)
			return OP_PIN_IOERR;
		if (rc != OP_OK)
			return OP_PIN_TIMEOUT;

		/* "arr <pin> <mV>", or on some firmware "arr <mV>" */
		int a = 0, b = 0;
		int n = sscanf(line + 3, " %d %d", &a, &b);
		if (n == 2) {
			if (a != pin)
				continue; /* late answer for another pin */
			*millivolts = b;
			return OP_PIN_OK;
		}
		if (n == 1) {
			*millivolts = a;
			return OP_PIN_OK;
		}
		return OP_PIN_UNEXPECTED;
	}
}
