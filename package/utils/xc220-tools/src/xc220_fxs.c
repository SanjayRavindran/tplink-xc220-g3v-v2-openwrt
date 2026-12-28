#define _POSIX_C_SOURCE 200809L
#include "dtmf_codec.h"
#include "linux/en75xx_voice.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig)
{
	(void)sig;
	g_stop = 1;
}

static const char *linefeed_name(uint32_t lf)
{
	switch (lf) {
	case EN75XX_VOICE_LINEFEED_OPEN:
		return "open";
	case EN75XX_VOICE_LINEFEED_STANDBY:
		return "standby";
	case EN75XX_VOICE_LINEFEED_ACTIVE:
		return "active";
	case EN75XX_VOICE_LINEFEED_REVERSE:
		return "reverse";
	default:
		return "unknown";
	}
}

static int parse_linefeed(const char *s, uint32_t *out)
{
	if (!strcmp(s, "open"))
		*out = EN75XX_VOICE_LINEFEED_OPEN;
	else if (!strcmp(s, "standby"))
		*out = EN75XX_VOICE_LINEFEED_STANDBY;
	else if (!strcmp(s, "active"))
		*out = EN75XX_VOICE_LINEFEED_ACTIVE;
	else if (!strcmp(s, "reverse"))
		*out = EN75XX_VOICE_LINEFEED_REVERSE;
	else
		return -1;
	return 0;
}

static void json_escape(const char *s, char *out, size_t out_sz)
{
	size_t j = 0;
	if (!out || out_sz == 0) return;
	for (size_t i = 0; s[i] && j + 2 < out_sz; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '"' || c == '\\') {
			out[j++] = '\\';
			out[j++] = (char)c;
		} else if (c >= 0x20 && c < 0x7f) {
			out[j++] = (char)c;
		}
	}
	out[j] = '\0';
}

static int open_fxs(const char *dev, int rw)
{
	int fd = open(dev, rw ? O_RDWR : O_RDONLY);
	if (fd < 0)
		fprintf(stderr, "xc220-fxs: open(%s): %s\n", dev, strerror(errno));
	return fd;
}

static void usage(void)
{
	fprintf(stderr,
		"Usage: xc220-fxs [-d /dev/en75xx-fxs0] [--json] <cmd> [args]\n"
		"Commands:\n"
		"  info\n"
		"  state\n"
		"  stats\n"
		"  linefeed <open|standby|active|reverse>\n"
		"  ring <on|off> [on_ms off_ms]\n"
		"  tone <dial|ringback|busy|reorder|stop|custom f1 f2 dbm on_ms off_ms>\n"
		"  alc <0|1>\n"
		"  flush\n"
		"  monitor [seconds]\n"
		"  loopback [seconds]\n"
		"  dtmf-listen [seconds]\n");
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/en75xx-fxs0";
	int json = 0;
	int argi = 1;

	while (argi < argc) {
		if (!strcmp(argv[argi], "-d") && argi + 1 < argc) {
			dev = argv[argi + 1];
			argi += 2;
		} else if (!strcmp(argv[argi], "--json")) {
			json = 1;
			argi++;
		} else if (!strcmp(argv[argi], "-h") || !strcmp(argv[argi], "--help")) {
			usage();
			return 0;
		} else {
			break;
		}
	}

	if (argi >= argc) {
		usage();
		return 1;
	}

	const char *cmd = argv[argi++];
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	if (!strcmp(cmd, "info")) {
		int fd = open_fxs(dev, 0);
		if (fd < 0)
			return 1;
		struct en75xx_voice_info info;
		memset(&info, 0, sizeof(info));
		if (ioctl(fd, EN75XX_VOICE_GET_INFO, &info) < 0) {
			perror("EN75XX_VOICE_GET_INFO");
			close(fd);
			return 1;
		}
		close(fd);
		info.slic[sizeof(info.slic) - 1] = '\0';
		if (json) {
			char esc[64];
			json_escape(info.slic, esc, sizeof(esc));
			printf("{\"abi_version\":%u,\"line\":%u,\"pcm_channel\":%u,"
			       "\"sample_rate\":%u,\"sample_bits\":%u,\"frame_samples\":%u,"
			       "\"capabilities\":%u,\"slic\":\"%s\"}\n",
			       info.abi_version, info.line, info.pcm_channel,
			       info.sample_rate, info.sample_bits, info.frame_samples,
			       info.capabilities, esc);
		} else {
			printf("slic=%s abi=%u line=%u pcm_ch=%u rate=%uHz/%ubits frame=%u caps=0x%x\n",
			       info.slic, info.abi_version, info.line, info.pcm_channel,
			       info.sample_rate, info.sample_bits, info.frame_samples,
			       info.capabilities);
		}
		return 0;
	}

	if (!strcmp(cmd, "state")) {
		int fd = open_fxs(dev, 0);
		if (fd < 0)
			return 1;
		struct en75xx_voice_line_state st;
		memset(&st, 0, sizeof(st));
		if (ioctl(fd, EN75XX_VOICE_GET_STATE, &st) < 0) {
			perror("EN75XX_VOICE_GET_STATE");
			close(fd);
			return 1;
		}
		close(fd);
		if (json) {
			printf("{\"hook\":\"%s\",\"offhook\":%s,\"linefeed\":\"%s\","
			       "\"ringing\":%s,\"faults\":%u}\n",
			       st.hook == EN75XX_VOICE_OFFHOOK ? "offhook" : "onhook",
			       st.hook == EN75XX_VOICE_OFFHOOK ? "true" : "false",
			       linefeed_name(st.linefeed),
			       st.ringing ? "true" : "false",
			       st.faults);
		} else {
			printf("hook=%s linefeed=%s ringing=%u faults=0x%x\n",
			       st.hook == EN75XX_VOICE_OFFHOOK ? "offhook" : "onhook",
			       linefeed_name(st.linefeed), st.ringing, st.faults);
		}
		return 0;
	}

	if (!strcmp(cmd, "stats")) {
		int fd = open_fxs(dev, 0);
		if (fd < 0)
			return 1;
		struct en75xx_voice_stats s;
		memset(&s, 0, sizeof(s));
		if (ioctl(fd, EN75XX_VOICE_GET_STATS, &s) < 0) {
			perror("EN75XX_VOICE_GET_STATS");
			close(fd);
			return 1;
		}
		close(fd);
		if (json) {
			printf("{\"rx_bytes\":%llu,\"tx_bytes\":%llu,"
			       "\"rx_overruns\":%llu,\"tx_underruns\":%llu,"
			       "\"hook_changes\":%llu,\"dma_errors\":%llu}\n",
			       (unsigned long long)s.rx_bytes,
			       (unsigned long long)s.tx_bytes,
			       (unsigned long long)s.rx_overruns,
			       (unsigned long long)s.tx_underruns,
			       (unsigned long long)s.hook_changes,
			       (unsigned long long)s.dma_errors);
		} else {
			printf("rx_bytes=%llu tx_bytes=%llu rx_overruns=%llu tx_underruns=%llu hook_changes=%llu dma_errors=%llu\n",
			       (unsigned long long)s.rx_bytes,
			       (unsigned long long)s.tx_bytes,
			       (unsigned long long)s.rx_overruns,
			       (unsigned long long)s.tx_underruns,
			       (unsigned long long)s.hook_changes,
			       (unsigned long long)s.dma_errors);
		}
		return 0;
	}

	if (!strcmp(cmd, "linefeed")) {
		uint32_t lf;
		if (argi >= argc || parse_linefeed(argv[argi], &lf) < 0) {
			usage();
			return 1;
		}
		int fd = open_fxs(dev, 1);
		if (fd < 0)
			return 1;
		int rc = ioctl(fd, EN75XX_VOICE_SET_LINEFEED, &lf);
		if (rc < 0)
			perror("EN75XX_VOICE_SET_LINEFEED");
		close(fd);
		return rc < 0 ? 1 : 0;
	}

	if (!strcmp(cmd, "ring")) {
		if (argi >= argc) {
			usage();
			return 1;
		}
		struct en75xx_voice_ring rng;
		memset(&rng, 0, sizeof(rng));
		if (!strcmp(argv[argi], "on")) {
			rng.enable = 1;
			rng.cadence_on_ms = (argi + 1 < argc) ? (uint32_t)atoi(argv[argi + 1]) : 1000u;
			rng.cadence_off_ms = (argi + 2 < argc) ? (uint32_t)atoi(argv[argi + 2]) : 4000u;
		} else if (!strcmp(argv[argi], "off")) {
			rng.enable = 0;
		} else {
			usage();
			return 1;
		}
		int fd = open_fxs(dev, 1);
		if (fd < 0)
			return 1;
		int rc = ioctl(fd, EN75XX_VOICE_SET_RING, &rng);
		if (rc < 0)
			perror("EN75XX_VOICE_SET_RING");
		close(fd);
		return rc < 0 ? 1 : 0;
	}

	if (!strcmp(cmd, "tone")) {
		if (argi >= argc) {
			usage();
			return 1;
		}
		struct en75xx_voice_tone tn;
		memset(&tn, 0, sizeof(tn));
		const char *preset = argv[argi++];
		if (!strcmp(preset, "stop")) {
			/* zero frequencies stop tone */
		} else if (!strcmp(preset, "dial")) {
			tn.freq1_hz = 350;
			tn.freq2_hz = 440;
			tn.level_dbm = -13;
		} else if (!strcmp(preset, "ringback")) {
			tn.freq1_hz = 440;
			tn.freq2_hz = 480;
			tn.level_dbm = -16;
			tn.on_ms = 2000;
			tn.off_ms = 4000;
		} else if (!strcmp(preset, "busy")) {
			tn.freq1_hz = 480;
			tn.freq2_hz = 620;
			tn.level_dbm = -16;
			tn.on_ms = 500;
			tn.off_ms = 500;
		} else if (!strcmp(preset, "reorder")) {
			tn.freq1_hz = 480;
			tn.freq2_hz = 620;
			tn.level_dbm = -16;
			tn.on_ms = 250;
			tn.off_ms = 250;
		} else if (!strcmp(preset, "custom") && argi + 4 < argc) {
			tn.freq1_hz = (uint32_t)atoi(argv[argi]);
			tn.freq2_hz = (uint32_t)atoi(argv[argi + 1]);
			tn.level_dbm = (int32_t)atoi(argv[argi + 2]);
			tn.on_ms = (uint32_t)atoi(argv[argi + 3]);
			tn.off_ms = (uint32_t)atoi(argv[argi + 4]);
		} else {
			usage();
			return 1;
		}
		int fd = open_fxs(dev, 1);
		if (fd < 0)
			return 1;
		int rc = ioctl(fd, EN75XX_VOICE_SET_TONE, &tn);
		if (rc < 0)
			perror("EN75XX_VOICE_SET_TONE");
		close(fd);
		return rc < 0 ? 1 : 0;
	}

	if (!strcmp(cmd, "alc")) {
		if (argi >= argc) {
			usage();
			return 1;
		}
		uint32_t alc = (uint32_t)(atoi(argv[argi]) != 0);
		int fd = open_fxs(dev, 1);
		if (fd < 0)
			return 1;
		int rc = ioctl(fd, EN75XX_VOICE_SET_ALC, &alc);
		if (rc < 0)
			perror("EN75XX_VOICE_SET_ALC");
		close(fd);
		return rc < 0 ? 1 : 0;
	}

	if (!strcmp(cmd, "flush")) {
		int fd = open_fxs(dev, 1);
		if (fd < 0)
			return 1;
		int rc = ioctl(fd, EN75XX_VOICE_FLUSH);
		if (rc < 0)
			perror("EN75XX_VOICE_FLUSH");
		close(fd);
		return rc < 0 ? 1 : 0;
	}

	if (!strcmp(cmd, "monitor") || !strcmp(cmd, "loopback") || !strcmp(cmd, "dtmf-listen")) {
		int secs = (argi < argc) ? atoi(argv[argi]) : 15;
		if (secs <= 0)
			secs = 15;
		int fd = open_fxs(dev, 1);
		if (fd < 0)
			return 1;

		time_t end_t = time(NULL) + secs;
		if (!strcmp(cmd, "monitor")) {
			uint32_t prev_hook = 0xffffffffu, prev_lf = 0xffffffffu;
			while (!g_stop && time(NULL) < end_t) {
				struct en75xx_voice_line_state st;
				if (ioctl(fd, EN75XX_VOICE_GET_STATE, &st) == 0) {
					if (st.hook != prev_hook || st.linefeed != prev_lf) {
						printf("t=%ld hook=%s linefeed=%s ringing=%u faults=0x%x\n",
						       (long)time(NULL),
						       st.hook == EN75XX_VOICE_OFFHOOK ? "offhook" : "onhook",
						       linefeed_name(st.linefeed), st.ringing, st.faults);
						fflush(stdout);
						prev_hook = st.hook;
						prev_lf = st.linefeed;
					}
				}
				struct timespec ts = { 0, 50000000L };
				nanosleep(&ts, NULL);
			}
		} else {
			uint32_t active = EN75XX_VOICE_LINEFEED_ACTIVE;
			uint32_t standby = EN75XX_VOICE_LINEFEED_STANDBY;
			ioctl(fd, EN75XX_VOICE_SET_LINEFEED, &active);
			ioctl(fd, EN75XX_VOICE_FLUSH);

			int is_loop = !strcmp(cmd, "loopback");
			int16_t pcm[DTMF_FRAME_SAMPLES];
			dtmf_detector_t det;
			xc_dtmf_init(&det);

			while (!g_stop && time(NULL) < end_t) {
				struct pollfd pfd = { .fd = fd, .events = POLLIN };
				int pr = poll(&pfd, 1, 200);
				if (pr <= 0)
					continue;
				ssize_t n = read(fd, pcm, sizeof(pcm));
				if (n <= 0)
					continue;
				if (is_loop) {
					if (write(fd, pcm, (size_t)n) < 0) break;
				} else if (n == (ssize_t)sizeof(pcm)) {
					char d = xc_dtmf_process_frame(&det, pcm, DTMF_FRAME_SAMPLES);
					if (d) {
						printf("%c", d);
						fflush(stdout);
					}
				}
			}
			if (!is_loop)
				printf("\n");
			ioctl(fd, EN75XX_VOICE_SET_LINEFEED, &standby);
		}
		close(fd);
		return 0;
	}

	usage();
	return 1;
}
