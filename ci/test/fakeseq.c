/*
 * Test only: a pretend MPC One on the ALSA sequencer (LD_PRELOAD). FAKESEQ = file with "<ms> <port> <channel 1-16> <note> <velocity>" lines
 * (velocity 0 = off; port 0 = Public, 1 = Private, 2 = the MIDI socket). Times count from the program's start.
 */
#include <alsa/asoundlib.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static int fds[2];
static const char *portNames[3] = { "MPC One Public", "MPC One Private", "MPC One MIDI Port" };
static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static void *play(void *f)
{
	int at, port, channel, note, velocity;
	const long start = ms();
	while (fscanf(f, "%d %i %i %i %i", &at, &port, &channel, &note, &velocity) == 5)
	{
		while (ms() - start < at) usleep(2000);
		snd_seq_event_t e;
		memset(&e, 0, sizeof (e));
		e.type = velocity ? SND_SEQ_EVENT_NOTEON : SND_SEQ_EVENT_NOTEOFF;
		e.source.client = 16;
		e.source.port = port;
		e.data.note.channel = channel - 1;
		e.data.note.note = note;
		e.data.note.velocity = velocity;
		if (write(fds[1], &e, sizeof (e)) < 0) break;
	}
	return NULL;
}
int snd_seq_open(snd_seq_t **s, const char *n, int a, int b)
{
	(void)n; (void)a; (void)b;
	pthread_t t;
	FILE *f = fopen(getenv("FAKESEQ"), "r");
	if (f == NULL || pipe2(fds, O_NONBLOCK)) return -1;
	*s = (snd_seq_t *)fds;
	return pthread_create(&t, NULL, play, f) ? -1 : 0;
}
int snd_seq_close(snd_seq_t *s) { (void)s; return 0; }
int snd_seq_client_id(snd_seq_t *s) { (void)s; return 128; }
int snd_seq_set_client_name(snd_seq_t *s, const char *n) { (void)s; (void)n; return 0; }
int snd_seq_create_simple_port(snd_seq_t *s, const char *n, unsigned c, unsigned t) { (void)s; (void)n; (void)c; (void)t; return 0; }
int snd_seq_connect_from(snd_seq_t *s, int p, int c, int q) { (void)s; (void)p; (void)c; (void)q; return 0; }
int snd_seq_query_next_client(snd_seq_t *s, snd_seq_client_info_t *i)
{
	(void)s;
	if (snd_seq_client_info_get_client(i) >= 16) return -1;
	snd_seq_client_info_set_client(i, 16);
	snd_seq_client_info_set_name(i, "MPC One");
	return 0;
}
int snd_seq_get_any_client_info(snd_seq_t *s, int c, snd_seq_client_info_t *i) { (void)s; snd_seq_client_info_set_client(i, c); snd_seq_client_info_set_name(i, "MPC One"); return 0; }
int snd_seq_get_any_port_info(snd_seq_t *s, int c, int p, snd_seq_port_info_t *i)
{
	(void)s;
	if (p > 2) return -1;
	snd_seq_port_info_set_client(i, c);
	snd_seq_port_info_set_port(i, p);
	snd_seq_port_info_set_name(i, portNames[p]);
	snd_seq_port_info_set_capability(i, SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ);
	return 0;
}
int snd_seq_query_next_port(snd_seq_t *s, snd_seq_port_info_t *i) { return snd_seq_get_any_port_info(s, 16, (snd_seq_port_info_get_port(i) + 1) & 255, i); }
int snd_seq_poll_descriptors_count(snd_seq_t *s, short e) { (void)s; (void)e; return 1; }
int snd_seq_poll_descriptors(snd_seq_t *s, struct pollfd *p, unsigned n, short e) { (void)s; (void)n; p->fd = fds[0]; p->events = e; return 1; }
int snd_seq_event_input(snd_seq_t *s, snd_seq_event_t **e) { static snd_seq_event_t ev; (void)s; if (read(fds[0], &ev, sizeof (ev)) != sizeof (ev)) return -11; *e = &ev; return 28; }
