#ifndef OPENPORT_H
#define OPENPORT_H

#include "serial.h"

#include <stddef.h>
#include <stdint.h>

#define OPENPORT_VERSION "1.2.0"

/* Channel bytes used in AT commands (J2534 protocol id as an ASCII digit). */
#define OP_CH_CAN       0x35
#define OP_CH_ISO15765  0x36

/* Connect flags. */
#define OP_FLAG_CAN_ID_BOTH  0x0800U
#define OP_FLAG_SNIFF_MODE   0x10000000U

/* Transmit / filter flags. */
#define OP_TXFLAG_ISO15765_PAD  0x0040U

#define OP_FILTER_PASS       1
#define OP_FILTER_BLOCK      2
#define OP_FILTER_FLOW_CTRL  3

/* Binary packet types sent by the firmware. */
#define OP_PKT_NORM_MSG      0x00
#define OP_PKT_TX_DONE       0x10
#define OP_PKT_TX_LB_MSG     0x20
#define OP_PKT_RX_END_IND    0x40
#define OP_PKT_EXT_END_IND   0x44
#define OP_PKT_LB_END_IND    0x60
#define OP_PKT_RX_START_IND  0x80
#define OP_PKT_LB_START_IND  0xa0

#define OP_RX_ACC_SIZE  8192
#define OP_MSG_MAX      256      /* packet length is one byte */
#define OP_MSG_QUEUE    1024
#define OP_TEXT_MAX     160
#define OP_TEXT_QUEUE   8
#define OP_RAW_TAIL     256

/* Return codes for replies. */
#define OP_OK        0
#define OP_TIMEOUT  -1
#define OP_DENIED   -2      /* firmware answered "are" */
#define OP_IOERR    -3

/* Pin read results. */
#define OP_PIN_OK          0
#define OP_PIN_TIMEOUT     1
#define OP_PIN_DENIED      2
#define OP_PIN_IOERR       3
#define OP_PIN_UNEXPECTED  4

typedef struct {
	uint32_t ts_us;
	uint8_t type;
	uint8_t channel;
	uint8_t data[OP_MSG_MAX];
	size_t len;
} op_msg_t;

typedef struct {
	serial_port_t serial;
	char firmware[160];
	char port_path[256];
	uint16_t seq;
	int channel_byte;
	int verbose;
	int debug;

	uint8_t rx_acc[OP_RX_ACC_SIZE];
	size_t rx_acc_len;
	int rx_boundary;            /* parser is at the start of a reply */

	op_msg_t queue[OP_MSG_QUEUE];
	size_t q_head;
	size_t q_tail;
	unsigned long q_dropped;

	char text[OP_TEXT_QUEUE][OP_TEXT_MAX];
	size_t t_head;
	size_t t_tail;

	uint8_t raw_tail[OP_RAW_TAIL];
	size_t raw_tail_len;
	int raw_capture;

	char last_error[OP_TEXT_MAX]; /* last "are ..." line */
} openport_t;

int op_open(openport_t *op, const char *path, int verbose, int debug);
void op_close(openport_t *op);

int op_connect(openport_t *op, int channel_byte, unsigned flags, unsigned baud);
int op_disconnect(openport_t *op);

/* flow may be NULL. Returns OP_OK, OP_TIMEOUT, OP_DENIED or OP_IOERR. */
int op_set_filter(openport_t *op, int type, unsigned txflags, const uint8_t mask[4],
		  const uint8_t pattern[4], const uint8_t *flow);
int op_setup_pass_all(openport_t *op);
int op_setup_pass_id(openport_t *op, uint32_t mask, uint32_t id);
int op_setup_flow_filter(openport_t *op, uint32_t tester_tx_id, uint32_t ecu_rx_id);

int op_transmit(openport_t *op, const uint8_t *data, size_t len, unsigned txflags,
		unsigned timeout_us);

int op_poll(openport_t *op, int timeout_ms);
size_t op_queue_count(const openport_t *op);
size_t op_queue_pop(openport_t *op, op_msg_t *out, size_t max);
void op_queue_clear(openport_t *op);

int op_read_voltage(openport_t *op, int pin, int *millivolts, int timeout_ms);

int op_msg_is_tx(const op_msg_t *m);

#endif
