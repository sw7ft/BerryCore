#ifndef OPENPORT_UDS_H
#define OPENPORT_UDS_H

#include "openport.h"

#include <stddef.h>
#include <stdint.h>

/*
 * Two ways to carry a diagnostic request:
 *   RAW  raw CAN channel; this program does the ISO-TP framing, padding and
 *        flow control itself.
 *   ISO  the cable's ISO15765 channel; the firmware does the framing.
 */
typedef enum {
	UDS_TP_AUTO = 0,
	UDS_TP_RAW,
	UDS_TP_ISO,
} uds_tp_t;

#define UDS_FUNCTIONAL_ID  0x7dfU

typedef struct {
	uint32_t tx_id;
	uint32_t rx_id;
	int functional;     /* tx is 7DF; answers come from 7E8..7EF */
	uds_tp_t tp;
	unsigned baud;
} uds_link_t;

typedef struct {
	int ok;
	uint32_t rx_id;
	uint8_t payload[4096];
	size_t len;
} uds_resp_t;

const char *uds_tp_name(uds_tp_t tp);

/* tp must be UDS_TP_RAW or UDS_TP_ISO. Returns 0, or an OP_* error. */
int uds_open_link(openport_t *op, uds_link_t *link, uint32_t tx_id, uint32_t rx_id,
		  unsigned baud, uds_tp_t tp);
void uds_close_link(openport_t *op);

int uds_send(openport_t *op, const uds_link_t *link, const uint8_t *payload, size_t len);
/* One complete answer. 0 = got one, -1 = timeout. */
int uds_recv(openport_t *op, const uds_link_t *link, int timeout_ms, uds_resp_t *resp);
/* Send, then wait. Follows "response pending" (NRC 0x78). */
int uds_request(openport_t *op, const uds_link_t *link, const uint8_t *payload, size_t len,
		int timeout_ms, uds_resp_t *resp);

const char *uds_nrc_label(int nrc);

typedef struct {
	const char *name;
	uint32_t tx;
	uint32_t rx;
} fca_module_t;

extern const fca_module_t FCA_MODULES[];
extern const size_t FCA_MODULE_COUNT;

#endif
