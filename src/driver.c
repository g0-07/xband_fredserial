/* Serial line driver for the XBAND cartridge (FredSerial).
 * Copyright (c) 2026 g0-07, MIT License (see LICENSE)
 *
 * Replaces the modem driver of the box firmware in place: the cartridge then
 * talks 2400 baud 8N1 over two wires instead of dialling a telephone line.
 * tools/build.py puts it into a dump of the original ROM and writes the patch.
 *
 * On the wire a packet is
 *     header(0) payload... crcHi crcLo 10 03
 * with every 10 inside header, payload and crc sent twice. The crc is
 * CRC-16/CCITT (start FFFF, sent inverted) over header and payload.
 * A caller announces itself with the byte AE.
 *
 * Threads: the firmware calls line_read and line_write from its vertical
 * blank interrupt once a frame, everything else runs in the main program.
 * The two sides meet only in the three firmware queues.
 *
 * Compiled with 16 bit ints: arguments lie on the stack the way the firmware
 * passes them, except that it puts byte arguments in the high half of a word.
 */

typedef unsigned char u8;
typedef unsigned short u16;
#ifdef HOST_TEST
typedef unsigned int u32;
#else
typedef unsigned long u32;
#endif

/* ---- hardware ---------------------------------------------------------- */

/* Fixed addresses on purpose. line_get/line_put/line_can_send/line_has_byte
 * also run while a game is mapped over the firmware; its variables and its
 * dispatcher at $40 are out of reach then. */
#ifdef HOST_TEST
#define REG(a)      (*host_reg(a))
volatile u8 *host_reg(u16 offset);
#else
#define REG(a)      (*(volatile u8 *)(0x3BC001UL + (a)))
#endif
#define UART_CTRL   REG(0x118)
#define UART_TX     REG(0x120)
#define UART_RX     REG(0x128)
#define UART_RXSTAT REG(0x130)
#define UART_STAT   REG(0x140)
#define UART_DIV_LO REG(0x150)
#define UART_DIV_HI REG(0x152)
#define LINE_STAT   REG(0x19E)

#define CTRL_RUN    0x1D        /* one stop bit, 8 data bits, enabled */
#define CTRL_RESET  0x02
#define DIV_2400    0x0138

#define TX_FULL     0x01        /* UART_STAT */
#define RX_OVERRUN  0x08
#define RX_READY    0x01        /* UART_RXSTAT */
#define RX_FRAMING  0x02
#define RINGING     0x08        /* LINE_STAT */
#define NO_CHIP     0xFF

/* ---- firmware ---------------------------------------------------------- */

#ifdef HOST_TEST
extern u32 host_ticks, host_debug;
extern u8 *host_stats, host_stats_at[64];
#define TICKS       host_ticks
#define MODEM_DEBUG host_debug
#define NET_STATS   host_stats
#define NET_STATS_AT host_stats_at
#else
#define TICKS       (*(volatile u32 *)0xC8)     /* frames since power on */
#define MODEM_DEBUG (*(volatile u32 *)0x54)
#define NET_STATS   (*(u8 *volatile *)0xFD9C) /* counters sent at login */
#define NET_STATS_AT ((u8 *)0xFDA0)
#endif
#define STAT_FRAMING 2          /* word offsets in NET_STATS */
#define STAT_OVERRUN 4
#define STAT_BAD_CRC 6

/* the firmware returns addresses in d0, like numbers */
#ifdef HOST_TEST
#define PTR void *
#else
#define PTR long
#endif

enum { CLOSED = 0, OPEN = 3, LISTENING = 5 };   /* link states */

enum {                                          /* error codes */
	ERR_OVERRUN = -425, ERR_FRAMING = -424, ERR_NO_CALL = -422,
	ERR_TX_FULL = -420, ERR_NO_BYTE = -419, ERR_NOT_OPEN = -405,
	ERR_TOO_BIG = -401
};

#ifdef HOST_TEST
typedef struct { u8 *buf; u32 size, in, out, mark; } Queue;
#else
typedef struct { u8 opaque[26]; } Queue;        /* the firmware's byte queue */
#endif
#define RING 0x83

typedef struct {        /* a packet to send, in two parts */
	u8 headLen;
	u8 *head;
	u16 bodyLen;
	u8 *body;
} Packet;

typedef struct {
	u16 state;
	short transportError, lineError;
	u32 available, total;
} LinkInfo;

/* Firmware services: selector * 4 in d0, arguments untouched on the stack. */
#ifdef HOST_TEST
#define SERVICE(name, selector) typedef int name##_from_test
#else
#define SERVICE(name, selector) \
	__asm__(".text\n.even\n" #name ":\n\tmove.w #" #selector "*4,%d0\n\tjmp 0x40.w\n")
#endif
PTR   alloc(short kind, u32 size);                      SERVICE(alloc, 0x12);
void  play_sound(u16 idInHighByte, long flags);         SERVICE(play_sound, 0x1DF);
void  os_idle(short code);                              SERVICE(os_idle, 0x9F);
short packet_arrived(Queue *, u16 state, u16 length);   SERVICE(packet_arrived, 0x14E);
short net_idle(LinkInfo *);                             SERVICE(net_idle, 0x376);
short net_error(void);                                  SERVICE(net_error, 0x377);
void  q_init(Queue *, u8 *buf, u32 size, short type);   SERVICE(q_init, 0x386);
short q_write(Queue *, const u8 *, u32 n);              SERVICE(q_write, 0x388);
short q_read(Queue *, u8 *, u32 n);                     SERVICE(q_read, 0x389);
u32   q_used(Queue *);                                  SERVICE(q_used, 0x38C);
u32   q_free(Queue *);                                  SERVICE(q_free, 0x38D);
short q_skip(Queue *, u32 n);                           SERVICE(q_skip, 0x38E);
short q_begin(Queue *);                                 SERVICE(q_begin, 0x397);
short q_finish(Queue *, u32 n);                         SERVICE(q_finish, 0x398);

/* ---- driver state ------------------------------------------------------ */

#define RX_SIZE    2048
#define TX_SIZE    2048
#define FRAME_SIZE 320          /* two bytes per waiting packet */
#define DLE        0x10
#define ETX        0x03
#define CALL       0xAE
#define DAMAGED    0x8000       /* mark in the queue of packet lengths */
#define CRC_GOOD   0x1D0F
#define CLOSE_QUIET 180         /* frames without traffic before hanging up */

typedef struct {
	Queue rx, tx, frames, script;
	u8 *rxBuf, *txBuf, *frameBuf, *scriptBuf;
	u16 state;
	short error;
	u32 total;
	u8 packets;                 /* this connection carries packets, not a game */
	u8 called;                  /* a call came in before the firmware restarted */
	volatile u8 running;        /* line_read and line_write may work */
	u8 delivering;
	/* packet being received, line_read only */
	u8 escaped, damaged;
	u8 held[2];                 /* newest two bytes: may turn out to be the crc */
	u16 seen, stored, crc;
} Driver;

/* The firmware reserves 251 bytes for the driver below its a5. */
#define DRIVER_BYTES 251
#ifdef HOST_TEST
extern u8 host_vars[1024];
#define D ((Driver *)host_vars)
#else
typedef char fits[sizeof(Driver) <= DRIVER_BYTES ? 1 : -1];
register u32 a5 __asm__("a5");
#define D ((Driver *)(a5 - 0x3D8))
#endif

#define NO_SERVERTALK 8         /* connect flag: the line will carry a game */

/* ---- raw line ---------------------------------------------------------- */

short line_get(u8 *out)
{
	u8 stat = UART_STAT, rx = UART_RXSTAT;
	if (!(rx & RX_READY))
		return ERR_NO_BYTE;
	*out = UART_RX;
	if (stat & RX_OVERRUN)
		return ERR_OVERRUN;
	return rx & RX_FRAMING ? ERR_FRAMING : 0;
}

short line_put(u16 byteInHighHalf)
{
	u16 patience = 0xFFFF;
	while (UART_STAT & TX_FULL)
		if (!--patience)
			return ERR_TX_FULL;
	UART_TX = byteInHighHalf >> 8;
	return 0;
}

short line_can_send(void) { return UART_STAT & TX_FULL ? ERR_TX_FULL : 0; }
short line_has_byte(void) { return UART_RXSTAT & RX_READY; }

static u16 crc_add(u16 crc, u8 byte)
{
	u8 x = (crc >> 8) ^ byte;
	x ^= x >> 4;
	return (crc << 8) ^ ((u16)x << 12) ^ ((u16)x << 5) ^ x;
}

/* ---- receiving --------------------------------------------------------- */

static void count(short stat) { ++*(u16 *)(NET_STATS + stat); }

static void new_frame(Driver *d)
{
	d->seen = d->stored = 0;
	d->damaged = 0;
	d->crc = 0xFFFF;
}

static void frame_byte(Driver *d, u8 byte)
{
	d->crc = crc_add(d->crc, byte);
	if (d->seen >= 3) {         /* held[0] is payload: not header, not crc */
		if (d->damaged || q_write(&d->rx, d->held, 1))
			d->damaged = 1;
		else
			d->stored++;
	}
	d->held[0] = d->held[1];
	d->held[1] = byte;
	if (d->seen < 3)
		d->seen++;
}

static void frame_end(Driver *d)
{
	u16 length = d->stored;
	if (d->seen < 3 || d->crc != CRC_GOOD)
		d->damaged = 1;
	if (d->damaged) {
		if (d->seen)
			count(STAT_BAD_CRC);
		length |= DAMAGED;
	}
	if (d->stored)              /* nothing stored, nothing to deliver or skip */
		q_write(&d->frames, (u8 *)&length, 2);
	new_frame(d);
}

long line_read(long time, long unused)
{
	Driver *d = D;
	u8 byte;
	short err;
	if (d->running)
		while ((err = line_get(&byte)) != ERR_NO_BYTE) {
			/* a disturbed byte is used like any other, the crc decides */
			if (err)
				count(err == ERR_OVERRUN ? STAT_OVERRUN : STAT_FRAMING);
			d->total++;
			if (d->escaped) {
				d->escaped = 0;
				if (byte == ETX) {
					frame_end(d);
					continue;
				}
				frame_byte(d, DLE);
				if (byte == DLE)
					continue;
			} else if (byte == DLE) {
				d->escaped = 1;
				continue;
			}
			frame_byte(d, byte);
		}
	return time + 1;
}

/* Hands at most one packet to the transport layer. It may send from there,
 * which comes back here: one delivery at a time. */
short deliver(void)
{
	Driver *d = D;
	u16 length;
	short err = 0;
	if (d->delivering || q_used(&d->frames) < 2 || q_read(&d->frames, (u8 *)&length, 2))
		return 0;
	if (length & DAMAGED)
		return d->error = q_skip(&d->rx, length & ~DAMAGED);
	d->delivering = 1;
	q_begin(&d->rx);
	err = packet_arrived(&d->rx, d->state, length);
	q_finish(&d->rx, length);
	d->delivering = 0;
	if (err)
		d->error = err;
	return err;
}

/* ---- sending ----------------------------------------------------------- */

long line_write(long time, long unused)
{
	Driver *d = D;
	short room;
	u8 byte;
	if (d->running)
		for (room = 4; room && !(UART_STAT & TX_FULL) && q_used(&d->tx); room--) {
			if (q_read(&d->tx, &byte, 1))
				break;
			UART_TX = byte;
			d->total++;
		}
	return time + 1;
}

/* Also the pump of the firmware's waiting loops. */
short line_idle(LinkInfo *info)
{
	Driver *d = D;
	if (!d->packets)
		return 0;
	os_idle(1);
	d->error = 0;
	if (info) {
		info->state = d->state;
		info->lineError = 0;
		info->available = 0;
		info->total = d->total;
	}
	return d->state == CLOSED ? 0 : deliver();
}

typedef struct {
	u8 bytes[34];
	u16 used;
} Chunk;

static short flush(Chunk *c)
{
	short err = c->used ? q_write(&D->tx, c->bytes, c->used) : 0;
	c->used = 0;
	return err;
}

static short stuff(Chunk *c, u8 byte)
{
	c->bytes[c->used++] = byte;
	if (byte == DLE)
		c->bytes[c->used++] = DLE;
	return c->used >= 32 ? flush(c) : 0;
}

short send_async(Packet *p)
{
	Driver *d = D;
	Chunk c;
	u32 worst = ((u32)p->headLen + p->bodyLen + 3) * 2;
	u16 crc = 0xFFFF, left;
	const u8 *from;
	short part, err = 0;

	if (d->state != OPEN)
		return d->error = ERR_NOT_OPEN;
	if (worst >= TX_SIZE)
		return d->error = ERR_TOO_BIG;
	while (q_free(&d->tx) < worst)
		if ((err = line_idle(0)) < 0)
			return err;

	c.used = 0;
	for (part = 0; part < 2; part++) {
		from = part ? p->body : p->head;
		for (left = part ? p->bodyLen : p->headLen; left && !err; left--) {
			crc = crc_add(crc, *from);
			err = stuff(&c, *from++);
		}
	}
	crc = ~crc;
	if (!err) err = stuff(&c, crc >> 8);
	if (!err) err = stuff(&c, crc);
	if (!err) err = flush(&c);
	c.bytes[0] = DLE;
	c.bytes[1] = ETX;
	c.used = 2;
	if (!err) err = flush(&c);
	if (err)
		return d->error = err;
	return line_idle(0);
}

short send_sync(Packet *p)
{
	short err = send_async(p);
	while (!err && q_used(&D->tx))
		err = line_idle(0);
	return err;
}

/* ---- connections ------------------------------------------------------- */

short packets_on(void)
{
	Driver *d = D;
	if (!d->packets)
		return 0;
	d->running = 0;
	q_init(&d->rx, d->rxBuf, RX_SIZE, RING);
	q_init(&d->tx, d->txBuf, TX_SIZE, RING);
	q_init(&d->frames, d->frameBuf, FRAME_SIZE, RING);
	d->escaped = d->delivering = 0;
	new_frame(d);
	d->running = 1;
	return 1;
}

/* Lets the last packets leave and arrive, then stops packet service. */
short packets_off(void)
{
	Driver *d = D;
	LinkInfo info;
	u32 total, until;
	if (!d->packets)
		return 0;
	total = d->total;
	until = TICKS + CLOSE_QUIET;
	while (d->running && TICKS < until) {
		if (net_idle(&info) < 0) {
			net_error();
			break;
		}
		if (d->total != total) {
			total = d->total;
			until = TICKS + CLOSE_QUIET;
		}
	}
	d->running = 0;
	d->packets = 0;
	return 1;
}

short connect_async(char *number, u32 flags)
{
	Driver *d = D;
	d->error = 0;
	d->called = 0;
	d->packets = !(flags & NO_SERVERTALK);
	packets_on();
	d->state = OPEN;
	return 0;
}

short listen_async(char *number, u32 flags)
{
	Driver *d = D;
	d->error = 0;
	d->running = 0;
	d->packets = !(flags & NO_SERVERTALK);
	d->state = LISTENING;
	return 0;
}

short incoming_call(short withSound)
{
	Driver *d = D;
	u8 byte;
	if (d->state == OPEN || (!d->called && (line_get(&byte) || byte != CALL)))
		return 0;
	d->called = 0;
	if (withSound)
		play_sound(0x2C00, 0);
	return 1;
}

short answer(void)
{
	packets_on();
	D->state = OPEN;
	return 0;
}

short listen_sync(char *number, u32 flags)
{
	listen_async(number, flags);
	while (!incoming_call(1))
		os_idle(1);
	return answer();
}

short test_call(void)
{
	u8 byte;
	return !line_get(&byte) && byte == CALL ? 0 : (D->error = ERR_NO_CALL);
}

short hang_up(void)
{
	Driver *d = D;
	if (d->state != CLOSED)
		packets_off();
	d->state = CLOSED;
	return 0;
}

/* ---- the rest of the interface ----------------------------------------- */

short set_error(short err) { return D->error = err; }
short get_error(void) { return D->error; }

short take_error(void)
{
	short err = D->error;
	D->error = 0;
	return err;
}

/* The modem driver kept a log of its login script for the server: empty here. */
PTR login_script(u32 *size)
{
	*size = 0;
	return (PTR)D->scriptBuf;
}

short nothing(void) { return 0; }
short timer_expired(void) { return 1; }

short init(void)
{
	Driver *d = D;
	u8 *p = (u8 *)d, line;
	short i;
	for (i = 0; i < (short)sizeof(Driver); i++)
		p[i] = 0;
	/* A call ends the game that shortens the wait. The firmware restarts, then
	 * waits for the phone to ring again, but this line rings only once. */
	line = LINE_STAT;
	d->called = line != NO_CHIP && (line & RINGING);
	MODEM_DEBUG = 0;
	NET_STATS = NET_STATS_AT;
	d->rxBuf = (u8 *)alloc(0, RX_SIZE);
	d->txBuf = (u8 *)alloc(0, TX_SIZE);
	d->frameBuf = (u8 *)alloc(0, FRAME_SIZE);
	d->scriptBuf = (u8 *)alloc(0, 16);

	UART_CTRL = CTRL_RUN | CTRL_RESET;
	UART_DIV_LO = DIV_2400 & 0xFF;
	UART_DIV_HI = DIV_2400 >> 8;
	UART_CTRL = CTRL_RUN;
	return 0;
}
