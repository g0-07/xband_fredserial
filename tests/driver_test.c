/* Copyright (c) 2026 g0-07, MIT License (see LICENSE)
 *
 * Runs the driver on the PC against a simulated UART and firmware:
 * tests/run.sh. The UART hands over up to 4 bytes per frame like the real one. */
#define HOST_TEST
#include "../src/driver.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u32 host_ticks, host_debug;
u8 *host_stats, host_stats_at[64];
u8 host_vars[1024];

static u8 line_in[200000], line_out[200000], rx_latch;
static u32 in_len, in_pos, out_len, budget;
static int overrun, tx_stuck, sounds, ringing;

volatile u8 *host_reg(u16 a)
{
	static u8 v;
	switch (a) {
	case 0x120: assert(out_len < sizeof line_out); return &line_out[out_len++];
	case 0x128: budget--; rx_latch = line_in[in_pos++]; return &rx_latch;
	case 0x130: v = budget && in_pos < in_len; return &v;
	case 0x19E: v = ringing; return &v;
	case 0x140: v = (tx_stuck ? TX_FULL : 0) | (overrun ? RX_OVERRUN : 0); overrun = 0; return &v;
	}
	return &v;
}

/* the firmware's queue */
void *alloc(short kind, u32 n) { (void)kind; return malloc(n); }
void q_init(Queue *q, u8 *b, u32 n, short t) { (void)t; q->buf = b; q->size = n; q->in = q->out = q->mark = 0; }
u32 q_used(Queue *q) { return q->in - q->out; }
u32 q_free(Queue *q) { return q->size - q_used(q); }
short q_write(Queue *q, const u8 *p, u32 n)
{
	if (n > q_free(q)) return -400;
	while (n--) q->buf[q->in++ % q->size] = *p++;
	return 0;
}
short q_skip(Queue *q, u32 n)
{
	if (n > q_used(q)) return -401;
	q->out += n; q->mark += n;
	return 0;
}
short q_read(Queue *q, u8 *p, u32 n)
{
	u32 i;
	if (n > q_used(q)) return -401;
	for (i = 0; i < n; i++) p[i] = q->buf[(q->out + i) % q->size];
	return q_skip(q, n);
}
short q_begin(Queue *q) { q->mark = 0; return 0; }
short q_finish(Queue *q, u32 n) { assert(q->mark <= n); return q_skip(q, n - q->mark); }

/* time passes only while the driver idles */
static void frame(void)
{
	budget = 4;
	host_ticks++;
	line_read(0, 0);
	line_write(0, 0);
}
void os_idle(short c) { (void)c; frame(); }
void play_sound(u16 id, long f) { (void)id; (void)f; sounds++; }
short net_idle(LinkInfo *i) { return line_idle(i); }
short net_error(void) { return 0; }

static u8 got[64][600];
static u16 got_len[64];
static int got_n, consume_partly;
short packet_arrived(Queue *q, u16 state, u16 n)
{
	assert(state == OPEN && n && n <= sizeof got[0]);
	got_len[got_n] = n;
	assert(!q_read(q, got[got_n++], consume_partly ? 1 : n));
	return 0;
}

static void start(void)
{
	in_len = in_pos = out_len = got_n = sounds = consume_partly = tx_stuck = 0;
	memset(host_stats_at, 0, sizeof host_stats_at);
	init();
	assert(!connect_async(0, 0));
}

static void send(const u8 *body, u16 n)
{
	u8 head[4] = {0, 0x10, 0x03, 0x10};         /* header 0, awkward start */
	Packet p = {4, head, n, (u8 *)body};
	assert(!send_sync(&p));
}

static void loop_back(void) { memcpy(line_in + in_len, line_out, out_len); in_len += out_len; out_len = 0; }
static void drain(void) { int i; for (i = 0; i < 60000 && (in_pos < in_len || q_used(&D->frames)); i++) line_idle(0); }

int main(void)
{
	u8 body[600];
	int i, k, stat;

	/* a known packet: crc by the plain bitwise definition */
	start();
	{
		u8 h[1] = {0}, b[3] = {0x41, 0x10, 0x42}, raw[4] = {0, 0x41, 0x10, 0x42};
		Packet p = {1, h, 3, b};
		u16 crc = 0xFFFF;
		for (i = 0; i < 4; i++)
			for (crc ^= raw[i] << 8, k = 0; k < 8; k++)
				crc = crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1;
		crc = ~crc;
		assert(!send_sync(&p));
		u8 want[] = {0, 0x41, 0x10, 0x10, 0x42, crc >> 8, crc, 0x10, 0x03};
		assert(out_len == sizeof want && !memcmp(line_out, want, sizeof want));
	}

	/* random packets, many control characters, all come back unchanged */
	start();
	srand(1);
	for (i = 0; i < 2000; i++) {
		u16 n = rand() % 500;
		for (k = 0; k < n; k++)
			body[k] = rand() % 3 ? rand() : rand() % 2 ? 0x10 : 0x03;
		got_n = 0;
		in_len = in_pos = out_len = 0;
		send(body, n);
		loop_back();
		drain();
		assert(got_n == 1 && got_len[0] == n + 3 && !memcmp(got[0] + 3, body, n));
	}

	/* a damaged byte costs exactly one packet */
	for (i = 0; i < 300; i++) {
		start();
		memset(body, i, 40);
		send(body, 40);
		u32 first = out_len;
		send(body, 40);
		send(body, 40);
		loop_back();
		u32 hit = first + rand() % (first - 2);
		if (line_in[hit] == 0x10 || (line_in[hit] ^ 0x40) == 0x10 || line_in[hit - 1] == 0x10)
			continue;           /* would move a packet boundary */
		line_in[hit] ^= 0x40;
		drain();
		assert(got_n == 2 && *(u16 *)(host_stats + STAT_BAD_CRC) == 1);
		assert(q_used(&D->rx) == 0);
	}

	/* rubbish, then a good packet: nothing wrong delivered, line recovers */
	stat = 0;
	for (i = 0; i < 300; i++) {
		start();
		for (in_len = 0; in_len < 3000; in_len++)
			line_in[in_len] = rand() % 4 ? rand() : 0x10;
		line_in[in_len++] = 0x55;
		line_in[in_len++] = 0x10;
		line_in[in_len++] = 0x03;
		send(body, 40);
		in_pos = 0;
		loop_back();
		drain();
		stat += got_n && got_len[got_n - 1] == 43;
		assert(got_n <= 1);
	}
	assert(stat == 300);

	/* more than the buffer holds while nobody collects: packets are lost, not mixed */
	start();
	for (i = 0; i < 10; i++) { memset(body, 0x20 + i, 400); send(body, 400); }
	loop_back();
	while (in_pos < in_len) frame();
	drain();
	assert(got_n >= 4 && got_n < 10 && q_used(&D->rx) == 0);
	for (i = 0; i < got_n; i++) assert(got_len[i] == 403 && got[i][3] == got[i][402]);
	send(body, 40); loop_back(); k = got_n; drain();
	assert(got_n == k + 1);

	/* transport takes only part of a packet */
	start(); consume_partly = 1;
	send(body, 40); send(body, 40); loop_back(); drain();
	assert(got_n == 2 && q_used(&D->rx) == 0);

	/* empty packets are ignored, overrun is counted, too big is refused */
	start();
	{
		u8 h[1] = {0};
		Packet p = {1, h, 0, 0};
		assert(!send_sync(&p)); loop_back(); overrun = 1; drain(); frame();
		assert(!got_n && *(u16 *)(host_stats + STAT_OVERRUN) == 1);
		p.bodyLen = 1100; p.body = body;
		assert(send_sync(&p) == ERR_TOO_BIG);
	}

	/* calls: ring, answer, game line without packet service */
	start();
	hang_up();
	assert(D->state == CLOSED && !D->running && send_async(&(Packet){0}) == ERR_NOT_OPEN);
	listen_async(0, NO_SERVERTALK);
	in_len = in_pos = 0; budget = 4;
	assert(!incoming_call(1));
	line_in[in_len++] = 0x55; line_in[in_len++] = CALL;
	assert(!incoming_call(1) && incoming_call(1) && sounds == 1);
	answer();
	line_in[in_len++] = 0x77;
	frame();
	{ u8 b; assert(D->state == OPEN && !line_get(&b) && b == 0x77 && line_get(&b) == ERR_NO_BYTE); }
	tx_stuck = 1;
	assert(line_put(0x4100) == ERR_TX_FULL);
	tx_stuck = 0; out_len = 0;
	assert(!line_put(0x4100) && line_out[0] == 0x41);

	/* a call during the game that shortens the wait: the firmware restarts,
	 * then waits for the next ring, but the line rings only once */
	ringing = 0x08; init(); ringing = 0;
	in_len = in_pos = 0;
	listen_async(0, NO_SERVERTALK);
	assert(incoming_call(0) && !incoming_call(0));
	/* the ring of an earlier game does not count once the box has dialled */
	ringing = 0x08; init(); ringing = 0;
	connect_async(0, 0);
	hang_up();
	listen_async(0, NO_SERVERTALK);
	assert(!incoming_call(0));
	/* a replica of the box may lack the register: that is not a ring */
	ringing = 0xFF; init(); ringing = 0;
	listen_async(0, NO_SERVERTALK);
	assert(!incoming_call(0));

	puts("driver tests passed");
	return 0;
}
