#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define MAX_PORTS 8
#define LOOP_ETHERTYPE 0x88b5
#define LOOP_MAGIC "XC2L"
#define LOOP_FRAME_LEN 60

typedef struct {
	char ifname[IFNAMSIZ];
	int fd;
	int ifindex;
	uint8_t mac[6];
	int blocked;
	time_t unblock_at;
	uint64_t tx_probes;
	uint64_t rx_loops;
	char last_loop_from[IFNAMSIZ];
	time_t last_loop_ts;
} port_ctx_t;


/* Exposed as non-static when unit-tested */
size_t xc_loopd_build_probe(uint8_t out[LOOP_FRAME_LEN],
			    const uint8_t src_mac[6],
			    const uint8_t inst_id[6],
			    uint8_t port_idx,
			    uint32_t seq)
{
	memset(out, 0, LOOP_FRAME_LEN);
	memset(out, 0xff, 6);
	memcpy(out + 6, src_mac, 6);
	out[12] = (uint8_t)(LOOP_ETHERTYPE >> 8);
	out[13] = (uint8_t)(LOOP_ETHERTYPE & 0xff);
	memcpy(out + 14, LOOP_MAGIC, 4);
	memcpy(out + 18, inst_id, 6);
	out[24] = port_idx;
	out[25] = (uint8_t)(seq >> 24);
	out[26] = (uint8_t)(seq >> 16);
	out[27] = (uint8_t)(seq >> 8);
	out[28] = (uint8_t)(seq & 0xff);
	return LOOP_FRAME_LEN;
}

int xc_loopd_parse_probe(const uint8_t *frame,
			 size_t len,
			 const uint8_t expected_inst_id[6],
			 uint8_t *out_port_idx,
			 uint32_t *out_seq)
{
	if (!frame || len < 29)
		return -1;
	uint16_t etype = ((uint16_t)frame[12] << 8) | frame[13];
	if (etype != LOOP_ETHERTYPE)
		return -1;
	if (memcmp(frame + 14, LOOP_MAGIC, 4) != 0)
		return -1;
	if (memcmp(frame + 18, expected_inst_id, 6) != 0)
		return -1;
	if (out_port_idx)
		*out_port_idx = frame[24];
	if (out_seq) {
		*out_seq = ((uint32_t)frame[25] << 24) | ((uint32_t)frame[26] << 16) |
			   ((uint32_t)frame[27] << 8) | (uint32_t)frame[28];
	}
	return 0;
}

#ifndef XC220_UNIT_TEST
static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig)
{
	(void)sig;
	g_stop = 1;
}

static int set_iface_up(const char *ifname, int up)
{
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0)
		return -1;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifname);
	if (ioctl(fd, SIOCGIFFLAGS, &ifr) < 0) {
		close(fd);
		return -1;
	}
	if (up)
		ifr.ifr_flags |= IFF_UP;
	else
		ifr.ifr_flags &= ~IFF_UP;
	int rc = ioctl(fd, SIOCSIFFLAGS, &ifr);
	close(fd);
	return rc;
}

static void write_state_json(const char *path, const port_ctx_t *ports, int nports, int block_mode)
{
	char tmp[256];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *fp = fopen(tmp, "w");
	if (!fp)
		return;
	fprintf(fp, "{\"timestamp\":%ld,\"block_mode\":%s,\"ports\":[",
		(long)time(NULL), block_mode ? "true" : "false");
	for (int i = 0; i < nports; i++) {
		fprintf(fp,
			"%s{\"ifname\":\"%s\",\"blocked\":%s,\"unblock_at\":%ld,"
			"\"tx_probes\":%llu,\"rx_loops\":%llu,\"last_loop_from\":\"%s\","
			"\"last_loop_ts\":%ld}",
			i ? "," : "",
			ports[i].ifname,
			ports[i].blocked ? "true" : "false",
			(long)ports[i].unblock_at,
			(unsigned long long)ports[i].tx_probes,
			(unsigned long long)ports[i].rx_loops,
			ports[i].last_loop_from,
			(long)ports[i].last_loop_ts);
	}
	fprintf(fp, "]}\n");
	fclose(fp);
	(void)rename(tmp, path);
}

static int setup_port(port_ctx_t *p, const char *name)
{
	memset(p, 0, sizeof(*p));
	snprintf(p->ifname, sizeof(p->ifname), "%s", name);
	p->fd = socket(AF_PACKET, SOCK_RAW, htons(LOOP_ETHERTYPE));
	if (p->fd < 0)
		return -1;

	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
	if (ioctl(p->fd, SIOCGIFINDEX, &ifr) < 0) {
		close(p->fd);
		p->fd = -1;
		return -1;
	}
	p->ifindex = ifr.ifr_ifindex;

	if (ioctl(p->fd, SIOCGIFHWADDR, &ifr) == 0)
		memcpy(p->mac, ifr.ifr_hwaddr.sa_data, 6);

	struct sockaddr_ll sll;
	memset(&sll, 0, sizeof(sll));
	sll.sll_family = AF_PACKET;
	sll.sll_protocol = htons(LOOP_ETHERTYPE);
	sll.sll_ifindex = p->ifindex;
	if (bind(p->fd, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
		close(p->fd);
		p->fd = -1;
		return -1;
	}
	int flags = fcntl(p->fd, F_GETFL, 0);
	if (flags >= 0)
		fcntl(p->fd, F_SETFL, flags | O_NONBLOCK);
	return 0;
}

int main(int argc, char **argv)
{
	const char *iflist = "lan1,lan2,lan3,lan4";
	const char *state_path = "/var/run/xc220-loopd.json";
	int interval_sec = 3;
	int block_mode = 0;
	int recover_sec = 60;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-i") && i + 1 < argc)
			iflist = argv[++i];
		else if (!strcmp(argv[i], "-t") && i + 1 < argc)
			interval_sec = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-b") && i + 1 < argc)
			block_mode = atoi(argv[++i]) != 0;
		else if (!strcmp(argv[i], "-r") && i + 1 < argc)
			recover_sec = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-s") && i + 1 < argc)
			state_path = argv[++i];
		else {
			fprintf(stderr, "Usage: xc220-loopd [-i lan1,lan2,lan3,lan4] [-t sec] [-b 0|1] [-r rec_sec] [-s json]\n");
			return 1;
		}
	}
	if (interval_sec < 1)
		interval_sec = 1;
	if (recover_sec < 5)
		recover_sec = 5;

	openlog("xc220-loopd", LOG_PID, LOG_DAEMON);
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	port_ctx_t ports[MAX_PORTS];
	int nports = 0;
	char buf[256];
	snprintf(buf, sizeof(buf), "%s", iflist);
	char *saveptr = NULL;
	for (char *tok = strtok_r(buf, ",", &saveptr); tok && nports < MAX_PORTS;
	     tok = strtok_r(NULL, ",", &saveptr)) {
		if (setup_port(&ports[nports], tok) == 0)
			nports++;
		else
			syslog(LOG_WARNING, "failed to bind %s: %s", tok, strerror(errno));
	}
	if (nports == 0) {
		syslog(LOG_ERR, "no valid interfaces bound, exiting");
		return 1;
	}

	uint8_t inst_id[6];
	memcpy(inst_id, ports[0].mac, 4);
	inst_id[4] = (uint8_t)(getpid() >> 8);
	inst_id[5] = (uint8_t)(getpid() & 0xff);

	uint32_t seq = 1;
	time_t last_tx = 0;
	write_state_json(state_path, ports, nports, block_mode);

	while (!g_stop) {
		time_t now = time(NULL);

		for (int i = 0; i < nports; i++) {
			if (ports[i].blocked && now >= ports[i].unblock_at) {
				if (set_iface_up(ports[i].ifname, 1) == 0) {
					ports[i].blocked = 0;
					ports[i].unblock_at = 0;
					syslog(LOG_NOTICE, "re-enabled %s after loop cooldown", ports[i].ifname);
				}
			}
		}

		if (now - last_tx >= interval_sec) {
			for (int i = 0; i < nports; i++) {
				if (ports[i].blocked)
					continue;
				uint8_t frame[LOOP_FRAME_LEN];
				xc_loopd_build_probe(frame, ports[i].mac, inst_id, (uint8_t)i, seq);
				struct sockaddr_ll dst;
				memset(&dst, 0, sizeof(dst));
				dst.sll_family = AF_PACKET;
				dst.sll_protocol = htons(LOOP_ETHERTYPE);
				dst.sll_ifindex = ports[i].ifindex;
				dst.sll_halen = 6;
				memset(dst.sll_addr, 0xff, 6);
				if (sendto(ports[i].fd, frame, sizeof(frame), 0,
					   (struct sockaddr *)&dst, sizeof(dst)) > 0) {
					ports[i].tx_probes++;
				}
			}
			seq++;
			last_tx = now;
			write_state_json(state_path, ports, nports, block_mode);
		}

		struct pollfd pfds[MAX_PORTS];
		for (int i = 0; i < nports; i++) {
			pfds[i].fd = ports[i].fd;
			pfds[i].events = POLLIN;
		}
		if (poll(pfds, (nfds_t)nports, 500) <= 0)
			continue;

		for (int i = 0; i < nports; i++) {
			if (!(pfds[i].revents & POLLIN))
				continue;
			uint8_t rx[256];
			struct sockaddr_ll src;
			socklen_t slen = sizeof(src);
			ssize_t n = recvfrom(ports[i].fd, rx, sizeof(rx), 0,
					     (struct sockaddr *)&src, &slen);
			if (n <= 0 || src.sll_pkttype == PACKET_OUTGOING)
				continue;
			uint8_t tx_idx = 0;
			uint32_t rx_seq = 0;
			if (xc_loopd_parse_probe(rx, (size_t)n, inst_id, &tx_idx, &rx_seq) == 0 &&
			    tx_idx < nports) {
				ports[i].rx_loops++;
				ports[i].last_loop_ts = now;
				snprintf(ports[i].last_loop_from, sizeof(ports[i].last_loop_from),
					 "%s", ports[tx_idx].ifname);
				syslog(LOG_WARNING, "L2 LOOP DETECTED: tx=%s rx=%s seq=%u",
				       ports[tx_idx].ifname, ports[i].ifname, rx_seq);
				if (block_mode) {
					int target = (i > (int)tx_idx) ? i : (int)tx_idx;
					if (!ports[target].blocked && set_iface_up(ports[target].ifname, 0) == 0) {
						ports[target].blocked = 1;
						ports[target].unblock_at = now + recover_sec;
						syslog(LOG_ERR, "blocked looping port %s for %ds",
						       ports[target].ifname, recover_sec);
					}
				}
				write_state_json(state_path, ports, nports, block_mode);
			}
		}
	}

	for (int i = 0; i < nports; i++) {
		if (ports[i].blocked)
			(void)set_iface_up(ports[i].ifname, 1);
		close(ports[i].fd);
	}
	closelog();
	return 0;
}
#endif /* XC220_UNIT_TEST */
