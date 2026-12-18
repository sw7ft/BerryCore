#include "uds.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

const fca_module_t FCA_MODULES[] = {
	{"PCM (engine)",       0x7e0, 0x7e8},
	{"TCM (transmission)", 0x7e1, 0x7e9},
	{"ECU #3",             0x7e2, 0x7ea},
	{"ECU #4",             0x7e3, 0x7eb},
	{"BCM (FCA alt)",      0x620, 0x504},
	{"BCM (alt 2)",        0x740, 0x748},
	{"ABS (alt)",          0x760, 0x768},
	{"Cluster",            0x720, 0x728},
	{"Radio/AMP",          0x726, 0x72e},
};

const size_t FCA_MODULE_COUNT = sizeof(FCA_MODULES) / sizeof(FCA_MODULES[0]);

#define CAN_PAD_BYTE  0x00

const char *uds_tp_name(uds_tp_t tp)
{
	switch (tp) {
	case UDS_TP_RAW: return "raw";
	case UDS_TP_ISO: return "iso";
	default:         return "auto";
	}
}

static int rx_match(const uds_link_t *link, uint32_t rid)
{
	if (link->functional)
		return (rid & 0x7f8) == 0x7e8;
	return rid == link->rx_id;
}

int uds_open_link(openport_t *op, uds_link_t *link, uint32_t tx_id, uint32_t rx_id,
		  unsigned baud, uds_tp_t tp)
{
	int rc;

	memset(link, 0, sizeof(*link));
	link->tx_id = tx_id;
	link->rx_id = rx_id;
	link->functional = (tx_id == UDS_FUNCTIONAL_ID);
	link->tp = tp;
	link->baud = baud;

	if (tp == UDS_TP_ISO) {
		rc = op_connect(op, OP_CH_ISO15765, OP_FLAG_CAN_ID_BOTH, baud);
		if (rc != OP_OK)
			return rc;
		if (link->functional) {
			/* One flow-control filter per possible responder. */
			int good = 0;
			for (uint32_t i = 0; i < 8; i++) {
				if (op_setup_flow_filter(op, 0x7e0 + i, 0x7e8 + i) == OP_OK)
					good++;
			}
			rc = good ? OP_OK : OP_DENIED;
		} else {
			rc = op_setup_flow_filter(op, tx_id, rx_id);
		}
		if (rc != OP_OK) {
			op_log_verbose("Flow filter failed for TX %03X / RX %03X", tx_id, rx_id);
			op_disconnect(op);
		}
		return rc;
	}

	rc = op_connect(op, OP_CH_CAN, OP_FLAG_CAN_ID_BOTH, baud);
	if (rc != OP_OK)
		return rc;
	if (link->functional)
		rc = op_setup_pass_id(op, 0x7f8, 0x7e8);
	else
		rc = op_setup_pass_id(op, 0x1fffffff, rx_id);
	if (rc != OP_OK) {
		op_log_verbose("Id filter failed for RX %03X, trying pass-all", rx_id);
		rc = op_setup_pass_all(op);
	}
	if (rc != OP_OK) {
		op_log_verbose("Pass filter also failed");
		op_disconnect(op);
	}
	return rc;
}

void uds_close_link(openport_t *op)
{
	op_disconnect(op);
}

static int raw_send_frame(openport_t *op, uint32_t id, const uint8_t *bytes, size_t n)
{
	uint8_t frame[12];
	op_id_to_bytes(id, frame);
	memset(frame + 4, CAN_PAD_BYTE, 8);
	memcpy(frame + 4, bytes, n > 8 ? 8 : n);
	return op_transmit(op, frame, sizeof(frame), 0, 100000);
}

int uds_send(openport_t *op, const uds_link_t *link, const uint8_t *payload, size_t len)
{
	if (link->tp == UDS_TP_ISO) {
		/* The firmware adds the ISO-TP length byte. Data is id + request only. */
		uint8_t msg[4 + 64];
		if (len > 64)
			return -1;
		op_id_to_bytes(link->tx_id, msg);
		memcpy(msg + 4, payload, len);
		op_queue_clear(op);
		return op_transmit(op, msg, len + 4, OP_TXFLAG_ISO15765_PAD, 1000000);
	}

	/* Raw CAN: one single frame, padded to 8 bytes. Requests here are short. */
	uint8_t sf[8];
	if (len > 7)
		return -1;
	sf[0] = (uint8_t)len;
	memcpy(sf + 1, payload, len);
	op_queue_clear(op);
	return raw_send_frame(op, link->tx_id, sf, len + 1);
}

static int iso_recv(openport_t *op, const uds_link_t *link, int timeout_ms, uds_resp_t *resp)
{
	long long end = op_now_ms() + timeout_ms;

	for (;;) {
		op_msg_t m;
		while (op_queue_pop(op, &m, 1)) {
			if (op_msg_is_tx(&m) || m.len < 4)
				continue;
			uint32_t rid = op_id_from_bytes(m.data) & 0x1fffffff;
			if (!rx_match(link, rid))
				continue;
			if (m.len == 4) {
				/* First-frame indication: a long answer is on its way. */
				long long more = op_now_ms() + 2000;
				if (more > end)
					end = more;
				continue;
			}
			resp->ok = 1;
			resp->rx_id = rid;
			resp->len = m.len - 4;
			memcpy(resp->payload, m.data + 4, resp->len);
			return 0;
		}
		long long now = op_now_ms();
		if (now >= end || op_interrupted)
			return -1;
		int w = (int)(end - now);
		op_poll(op, w > 50 ? 50 : w);
	}
}

static int raw_recv(openport_t *op, const uds_link_t *link, int timeout_ms, uds_resp_t *resp)
{
	long long end = op_now_ms() + timeout_ms;
	uint32_t lock = 0;      /* id of the ECU whose long answer is being collected */
	size_t expected = 0;
	size_t got = 0;
	unsigned next_sn = 1;

	for (;;) {
		op_msg_t m;
		while (op_queue_pop(op, &m, 1)) {
			if (op_msg_is_tx(&m) || m.len < 5)
				continue;
			uint32_t rid = op_id_from_bytes(m.data) & 0x1fffffff;
			if (!rx_match(link, rid))
				continue;
			if (lock && rid != lock)
				continue;

			const uint8_t *d = m.data + 4;
			size_t dl = m.len - 4;
			uint8_t pci = d[0];

			switch (pci >> 4) {
			case 0: { /* single frame */
				size_t n = pci & 0x0f;
				if (n == 0 || n > dl - 1 || expected)
					break;
				resp->ok = 1;
				resp->rx_id = rid;
				resp->len = n;
				memcpy(resp->payload, d + 1, n);
				return 0;
			}
			case 1: { /* first frame */
				if (dl < 2)
					break;
				size_t total = ((size_t)(pci & 0x0f) << 8) | d[1];
				if (total < 8 || total > sizeof(resp->payload))
					break;
				expected = total;
				got = dl - 2;
				if (got > expected)
					got = expected;
				memcpy(resp->payload, d + 2, got);
				lock = rid;
				next_sn = 1;
				/* Flow control: continue, no block limit, no delay. */
				const uint8_t fc[3] = {0x30, 0x00, 0x00};
				raw_send_frame(op, link->functional ? rid - 8 : link->tx_id, fc, 3);
				long long more = op_now_ms() + 1500;
				if (more > end)
					end = more;
				break;
			}
			case 2: { /* consecutive frame */
				if (!expected)
					break;
				if ((unsigned)(pci & 0x0f) != (next_sn & 0x0f)) {
					op_log_verbose("ISO-TP sequence error from %03X", rid);
					expected = 0;
					lock = 0;
					break;
				}
				next_sn++;
				size_t chunk = dl - 1;
				if (chunk > expected - got)
					chunk = expected - got;
				memcpy(resp->payload + got, d + 1, chunk);
				got += chunk;
				if (got >= expected) {
					resp->ok = 1;
					resp->rx_id = rid;
					resp->len = expected;
					return 0;
				}
				long long more = op_now_ms() + 1500;
				if (more > end)
					end = more;
				break;
			}
			default:
				break;
			}
		}
		long long now = op_now_ms();
		if (now >= end || op_interrupted)
			return -1;
		int w = (int)(end - now);
		op_poll(op, w > 50 ? 50 : w);
	}
}

int uds_recv(openport_t *op, const uds_link_t *link, int timeout_ms, uds_resp_t *resp)
{
	resp->ok = 0;
	resp->len = 0;
	resp->rx_id = 0;
	if (link->tp == UDS_TP_ISO)
		return iso_recv(op, link, timeout_ms, resp);
	return raw_recv(op, link, timeout_ms, resp);
}

int uds_request(openport_t *op, const uds_link_t *link, const uint8_t *payload, size_t len,
		int timeout_ms, uds_resp_t *resp)
{
	if (uds_send(op, link, payload, len) != 0)
		return -1;
	if (uds_recv(op, link, timeout_ms, resp) != 0)
		return -1;
	/* 7F <sid> 78: the ECU asks for more time. */
	for (int i = 0; i < 20; i++) {
		if (!(resp->len >= 3 && resp->payload[0] == 0x7f && resp->payload[2] == 0x78))
			break;
		if (uds_recv(op, link, 5000, resp) != 0)
			return -1;
	}
	return 0;
}

const char *uds_nrc_label(int nrc)
{
	switch (nrc) {
	case 0x10: return "general reject";
	case 0x11: return "service not supported";
	case 0x12: return "sub-function not supported";
	case 0x13: return "incorrect length";
	case 0x14: return "response too long";
	case 0x21: return "busy, repeat request";
	case 0x22: return "conditions not correct";
	case 0x24: return "request sequence error";
	case 0x31: return "request out of range";
	case 0x33: return "security access denied";
	case 0x35: return "invalid key";
	case 0x78: return "response pending";
	case 0x7e: return "sub-function not supported in this session";
	case 0x7f: return "service not supported in this session";
	default:   return "unknown NRC";
	}
}
