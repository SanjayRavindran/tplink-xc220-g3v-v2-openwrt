#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "dtmf_codec.h"
#include "linux/en75xx_voice.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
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

typedef enum {
	CALL_IDLE = 0,
	CALL_DIALING,
	CALL_CALLING,
	CALL_RINGING_IN,
	CALL_ACTIVE,
	CALL_BUSY,
} call_state_t;

typedef struct {
	char server[128];
	int port;
	char username[64];
	char password[64];
	char display_name[64];
	char local_ip[64];
	int local_sip_port;
	int local_rtp_port;
	int prefer_alaw;
	int dial_timeout;
	char fxs_dev[64];
	char led_path[128];
	char state_file[128];
	char bind_ifname[IFNAMSIZ];
	int keepalive_interval;
	char outbound_proxy[256];
	char auth_user[128];
	int reg_expires;
	int active_server_port;
	char active_server_ip[64];
	int cid_mode; /* 0=none, 1=fsk, 2=dtmf */
} sip_cfg_t;

/* ---- Portable SIP/SDP parsing & formatting helpers ---- */

static void xc_sip_extract_display_name(const char *hdr, char *out, size_t out_sz)
{
	if (!out || out_sz == 0)
		return;
	out[0] = '\0';
	if (!hdr)
		return;
	const char *p = hdr;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '"') {
		p++;
		const char *end = strchr(p, '"');
		if (end && end > p) {
			size_t n = (size_t)(end - p);
			if (n >= out_sz)
				n = out_sz - 1;
			memcpy(out, p, n);
			out[n] = '\0';
		}
		return;
	}
	const char *lt = strchr(p, '<');
	if (lt && lt > p) {
		while (lt > p && (lt[-1] == ' ' || lt[-1] == '\t'))
			lt--;
		size_t n = (size_t)(lt - p);
		if (n >= out_sz)
			n = out_sz - 1;
		memcpy(out, p, n);
		out[n] = '\0';
	}
}

int xc_sip_parse_status(const char *msg)
{
	if (!msg || strncmp(msg, "SIP/2.0 ", 8) != 0)
		return 0;
	return atoi(msg + 8);
}

int xc_sip_find_header(const char *msg, const char *name, char *out, size_t out_sz)
{
	if (!msg || !name || !out || out_sz == 0)
		return -1;
	size_t nlen = strlen(name);
	const char *p = strstr(msg, "\r\n");
	if (!p)
		p = strchr(msg, '\n');
	if (!p)
		return -1;
	p += (*p == '\r' && p[1] == '\n') ? 2 : 1;

	while (*p && *p != '\r' && *p != '\n') {
		const char *eol = strchr(p, '\n');
		size_t llen = eol ? (size_t)(eol - p) : strlen(p);
		if (llen > 0 && p[llen - 1] == '\r')
			llen--;
		if (llen > nlen + 1 && strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
			const char *v = p + nlen + 1;
			const char *end = p + llen;
			while (v < end && (*v == ' ' || *v == '\t'))
				v++;
			size_t cpy = (size_t)(end - v);
			if (cpy >= out_sz)
				cpy = out_sz - 1;
			memcpy(out, v, cpy);
			out[cpy] = '\0';
			return 0;
		}
		if (!eol)
			break;
		p = eol + 1;
	}
	return -1;
}

int xc_sip_extract_uri_user(const char *uri_or_hdr, char *out, size_t out_sz)
{
	if (!uri_or_hdr || !out || out_sz == 0)
		return -1;
	const char *sip = strstr(uri_or_hdr, "sip:");
	if (!sip)
		sip = strstr(uri_or_hdr, "SIP:");
	if (!sip)
		return -1;
	sip += 4;
	size_t j = 0;
	while (sip[j] && sip[j] != '@' && sip[j] != '>' && sip[j] != ';' &&
	       !isspace((unsigned char)sip[j]) && j + 1 < out_sz) {
		out[j] = sip[j];
		j++;
	}
	out[j] = '\0';
	return j > 0 ? 0 : -1;
}

int xc_sip_extract_sdp(const char *msg, char *ip_out, size_t ipsz, uint16_t *port_out, int *pt_out)
{
	if (!msg || !ip_out || !port_out || !pt_out)
		return -1;
	const char *body = strstr(msg, "\r\n\r\n");
	if (body)
		body += 4;
	else {
		body = strstr(msg, "\n\n");
		if (!body)
			return -1;
		body += 2;
	}

	ip_out[0] = '\0';
	*port_out = 0;
	*pt_out = 0;

	const char *c = strstr(body, "c=IN IP4 ");
	if (c) {
		c += 9;
		size_t j = 0;
		while (c[j] && c[j] != '\r' && c[j] != '\n' && c[j] != ' ' && j + 1 < ipsz) {
			ip_out[j] = c[j];
			j++;
		}
		ip_out[j] = '\0';
	}

	const char *m = strstr(body, "m=audio ");
	if (m) {
		unsigned port = 0;
		if (sscanf(m + 8, "%u", &port) == 1 && port > 0 && port <= 65535)
			*port_out = (uint16_t)port;
		if (strstr(m, " 8 ") || strstr(m, " 8\r") || strstr(m, " 8\n")) {
			if (!strstr(m, " 0 ") && !strstr(m, " 0\r") && !strstr(m, " 0\n"))
				*pt_out = 8;
		}
	}
	return (ip_out[0] && *port_out > 0) ? 0 : -1;
}

int xc_sip_select_sdp_pt(const char *msg, int prefer_alaw)
{
	if (!msg)
		return prefer_alaw ? 8 : 0;
	const char *body = strstr(msg, "\r\n\r\n");
	body = body ? body + 4 : strstr(msg, "\n\n");
	if (!body)
		return prefer_alaw ? 8 : 0;
	const char *m = strstr(body, "m=audio ");
	if (!m)
		return prefer_alaw ? 8 : 0;
	const char *eol = strpbrk(m, "\r\n");
	size_t mlen = eol ? (size_t)(eol - m) : strlen(m);
	char mline[256];
	if (mlen >= sizeof(mline))
		mlen = sizeof(mline) - 1;
	memcpy(mline, m, mlen);
	mline[mlen] = '\0';
	int has_0 = (strstr(mline, " 0 ") || (mlen >= 2 && strcmp(mline + mlen - 2, " 0") == 0));
	int has_8 = (strstr(mline, " 8 ") || (mlen >= 2 && strcmp(mline + mlen - 2, " 8") == 0));
	if (prefer_alaw && has_8)
		return 8;
	if (!prefer_alaw && has_0)
		return 0;
	if (has_8)
		return 8;
	return 0;
}

size_t xc_sip_build_sdp(char *out, size_t out_sz, const char *local_ip, int rtp_port, int prefer_alaw)
{
	const char *fmt_list = prefer_alaw ? "8 0 101" : "0 8 101";
	const char *rtpmap_1 = prefer_alaw ? "a=rtpmap:8 PCMA/8000\r\n" : "a=rtpmap:0 PCMU/8000\r\n";
	const char *rtpmap_2 = prefer_alaw ? "a=rtpmap:0 PCMU/8000\r\n" : "a=rtpmap:8 PCMA/8000\r\n";
	int n = snprintf(out, out_sz,
			 "v=0\r\n"
			 "o=- 1 1 IN IP4 %s\r\n"
			 "s=xc220-sipd\r\n"
			 "c=IN IP4 %s\r\n"
			 "t=0 0\r\n"
			 "m=audio %d RTP/AVP %s\r\n"
			 "%s%s"
			 "a=rtpmap:101 telephone-event/8000\r\n"
			 "a=fmtp:101 0-15\r\n"
			 "a=ptime:20\r\n"
			 "a=sendrecv\r\n",
			 local_ip, local_ip, rtp_port, fmt_list, rtpmap_1, rtpmap_2);
	return (n > 0 && (size_t)n < out_sz) ? (size_t)n : 0;
}

int xc_sip_parse_proxy_list(const char *spec, int default_port,
			    char hosts[][128], int *ports, int max)
{
	int count = 0;
	if (!spec || !spec[0] || !hosts || !ports || max <= 0)
		return 0;
	const char *p = spec;
	while (*p && count < max) {
		while (*p && (*p == ',' || isspace((unsigned char)*p)))
			p++;
		if (!*p)
			break;
		const char *start = p;
		while (*p && *p != ',' && !isspace((unsigned char)*p))
			p++;
		size_t len = (size_t)(p - start);
		if (len >= 128)
			len = 127;
		char tok[128];
		memcpy(tok, start, len);
		tok[len] = '\0';
		int port = default_port > 0 ? default_port : 5060;
		char *colon = strrchr(tok, ':');
		if (colon && colon != tok) {
			int pnum = atoi(colon + 1);
			if (pnum > 0 && pnum <= 65535) {
				port = pnum;
				*colon = '\0';
			}
		}
		if (tok[0]) {
			snprintf(hosts[count], 128, "%s", tok);
			ports[count] = port;
			count++;
		}
	}
	return count;
}

void xc_sip_format_route_hdr(const sip_cfg_t *cfg, char *out, size_t out_sz)
{
	if (!out || out_sz == 0)
		return;
	out[0] = '\0';
	if (!cfg || !cfg->outbound_proxy[0])
		return;
	char host[128] = "";
	int port = cfg->active_server_port > 0 ? cfg->active_server_port : (cfg->port > 0 ? cfg->port : 5060);
	if (cfg->active_server_ip[0]) {
		snprintf(host, sizeof(host), "%s", cfg->active_server_ip);
	} else {
		char hosts[1][128];
		int ports[1];
		if (xc_sip_parse_proxy_list(cfg->outbound_proxy, cfg->port, hosts, ports, 1) > 0) {
			snprintf(host, sizeof(host), "%s", hosts[0]);
			port = ports[0];
		}
	}
	if (host[0])
		snprintf(out, out_sz, "Route: <sip:%s:%d;lr>\r\n", host, port);
}

size_t xc_sip_build_options(char *out, size_t out_sz, const sip_cfg_t *cfg,
			    const char *call_id, uint32_t cseq, const char *branch,
			    const char *from_tag)
{
	char route_line[224] = "";
	xc_sip_format_route_hdr(cfg, route_line, sizeof(route_line));
	int n = snprintf(out, out_sz,
			 "OPTIONS sip:%s:%d SIP/2.0\r\n"
			 "Via: SIP/2.0/UDP %s:%d;branch=%s;rport\r\n"
			 "%s"
			 "Max-Forwards: 70\r\n"
			 "From: \"%s\" <sip:%s@%s>;tag=%s\r\n"
			 "To: <sip:%s:%d>\r\n"
			 "Call-ID: %s\r\n"
			 "CSeq: %u OPTIONS\r\n"
			 "Accept: application/sdp\r\n"
			 "User-Agent: xc220-sipd/1.0\r\n"
			 "Content-Length: 0\r\n\r\n",
			 cfg->server, cfg->port,
			 cfg->local_ip, cfg->local_sip_port, branch,
			 route_line,
			 cfg->display_name[0] ? cfg->display_name : cfg->username,
			 cfg->username, cfg->server, from_tag,
			 cfg->server, cfg->port,
			 call_id, cseq);
	return (n > 0 && (size_t)n < out_sz) ? (size_t)n : 0;
}

size_t xc_sip_build_register(char *out, size_t out_sz, const sip_cfg_t *cfg,
			     const char *call_id, uint32_t cseq, const char *branch,
			     const char *from_tag, const char *auth_hdr, int expires)
{
	char route_line[224] = "";
	char auth_line[768] = "";
	xc_sip_format_route_hdr(cfg, route_line, sizeof(route_line));
	if (auth_hdr && auth_hdr[0])
		snprintf(auth_line, sizeof(auth_line), "Authorization: %s\r\n", auth_hdr);
	int n = snprintf(out, out_sz,
			 "REGISTER sip:%s:%d SIP/2.0\r\n"
			 "Via: SIP/2.0/UDP %s:%d;branch=%s;rport\r\n"
			 "%s"
			 "Max-Forwards: 70\r\n"
			 "From: \"%s\" <sip:%s@%s>;tag=%s\r\n"
			 "To: \"%s\" <sip:%s@%s>\r\n"
			 "Call-ID: %s\r\n"
			 "CSeq: %u REGISTER\r\n"
			 "Contact: <sip:%s@%s:%d>\r\n"
			 "Expires: %d\r\n"
			 "%s"
			 "User-Agent: xc220-sipd/1.0\r\n"
			 "Content-Length: 0\r\n\r\n",
			 cfg->server, cfg->port,
			 cfg->local_ip, cfg->local_sip_port, branch,
			 route_line,
			 cfg->display_name[0] ? cfg->display_name : cfg->username,
			 cfg->username, cfg->server, from_tag,
			 cfg->display_name[0] ? cfg->display_name : cfg->username,
			 cfg->username, cfg->server,
			 call_id, cseq,
			 cfg->username, cfg->local_ip, cfg->local_sip_port,
			 expires, auth_line);
	return (n > 0 && (size_t)n < out_sz) ? (size_t)n : 0;
}

#ifndef XC220_UNIT_TEST

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig)
{
	(void)sig;
	g_stop = 1;
}

static void set_led(const char *path, int on)
{
	if (!path || !path[0])
		return;
	int fd = open(path, O_WRONLY);
	if (fd >= 0) {
		const char *v = on ? "1\n" : "0\n";
		if (write(fd, v, 2) < 0) {}
		close(fd);
	}
}

static const char *state_name(call_state_t st)
{
	switch (st) {
	case CALL_IDLE: return "idle";
	case CALL_DIALING: return "dialing";
	case CALL_CALLING: return "calling";
	case CALL_RINGING_IN: return "ringing";
	case CALL_ACTIVE: return "active";
	case CALL_BUSY: return "busy";
	default: return "unknown";
	}
}

static int resolve_udp_rr(const char *host, int port, struct sockaddr_in *addrs, int max_addrs)
{
	struct addrinfo hints, *res = NULL, *ai;
	char pbuf[16];
	int count = 0;

	if (!host || !addrs || max_addrs <= 0)
		return 0;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	snprintf(pbuf, sizeof(pbuf), "%d", port);
	if (getaddrinfo(host, pbuf, &hints, &res) != 0 || !res)
		return 0;
	for (ai = res; ai && count < max_addrs; ai = ai->ai_next) {
		const struct sockaddr_in *sin = (const struct sockaddr_in *)ai->ai_addr;
		int dup = 0;
		for (int i = 0; i < count; i++) {
			if (addrs[i].sin_addr.s_addr == sin->sin_addr.s_addr) {
				dup = 1;
				break;
			}
		}
		if (!dup)
			addrs[count++] = *sin;
	}
	freeaddrinfo(res);
	return count;
}

static int resolve_udp(const char *host, int port, struct sockaddr_in *out)
{
	return resolve_udp_rr(host, port, out, 1) > 0 ? 0 : -1;
}

static int xc_sip_resolve_targets(const sip_cfg_t *cfg, struct sockaddr_in *addrs, int max_addrs)
{
	if (!cfg || !addrs || max_addrs <= 0)
		return 0;
	if (!cfg->outbound_proxy[0])
		return resolve_udp_rr(cfg->server, cfg->port, addrs, max_addrs);
	char hosts[8][128];
	int ports[8];
	int nhosts = xc_sip_parse_proxy_list(cfg->outbound_proxy, cfg->port, hosts, ports, 8);
	int count = 0;
	for (int i = 0; i < nhosts && count < max_addrs; i++) {
		struct sockaddr_in tmp[8];
		int n = resolve_udp_rr(hosts[i], ports[i], tmp, 8);
		for (int j = 0; j < n && count < max_addrs; j++) {
			int dup = 0;
			for (int k = 0; k < count; k++) {
				if (addrs[k].sin_addr.s_addr == tmp[j].sin_addr.s_addr &&
				    addrs[k].sin_port == tmp[j].sin_port) {
					dup = 1;
					break;
				}
			}
			if (!dup)
				addrs[count++] = tmp[j];
		}
	}
	return count;
}

static int get_if_ipv4(const char *ifname, struct in_addr *out)
{
	struct ifreq ifr;
	int s;

	if (!ifname || !ifname[0] || !out)
		return -1;
	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return -1;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifname);
	if (ioctl(s, SIOCGIFADDR, &ifr) < 0) {
		close(s);
		return -1;
	}
	close(s);
	*out = ((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr;
	return 0;
}

static int discover_local_ip(const struct sockaddr_in *remote, const char *ifname, char *out, size_t out_sz)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return -1;
	if (ifname && ifname[0])
		(void)setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, ifname, (socklen_t)(strlen(ifname) + 1));
	if (connect(s, (const struct sockaddr *)remote, sizeof(*remote)) < 0) {
		close(s);
		return -1;
	}
	struct sockaddr_in local;
	socklen_t sl = sizeof(local);
	if (getsockname(s, (struct sockaddr *)&local, &sl) < 0) {
		close(s);
		return -1;
	}
	close(s);
	inet_ntop(AF_INET, &local.sin_addr, out, (socklen_t)out_sz);
	return 0;
}

static void write_runtime_json(const sip_cfg_t *cfg, int registered, int reg_status,
			       call_state_t st, const char *peer,
			       uint64_t rtp_rx, uint64_t rtp_tx)
{
	char tmp[160];
	snprintf(tmp, sizeof(tmp), "%s.tmp", cfg->state_file);
	FILE *fp = fopen(tmp, "w");
	if (!fp)
		return;
	fprintf(fp,
		"{\"timestamp\":%ld,\"server\":\"%s:%d\",\"server_ip\":\"%s\","
		"\"outbound_proxy\":\"%s\",\"username\":\"%s\",\"auth_user\":\"%s\","
		"\"bind_ifname\":\"%s\",\"reg_expires\":%d,\"keepalive_interval\":%d,"
		"\"registered\":%s,\"reg_status\":%d,\"call_state\":\"%s\","
		"\"peer\":\"%s\",\"rtp_rx_pkts\":%llu,\"rtp_tx_pkts\":%llu}\n",
		(long)time(NULL), cfg->server, cfg->port, cfg->active_server_ip,
		cfg->outbound_proxy, cfg->username, cfg->auth_user[0] ? cfg->auth_user : cfg->username,
		cfg->bind_ifname, cfg->reg_expires, cfg->keepalive_interval,
		registered ? "true" : "false", reg_status, state_name(st),
		peer ? peer : "",
		(unsigned long long)rtp_rx, (unsigned long long)rtp_tx);
	fclose(fp);
	(void)rename(tmp, cfg->state_file);
}

static void slic_set_lf(int fd, uint32_t lf)
{
	if (fd >= 0)
		(void)ioctl(fd, EN75XX_VOICE_SET_LINEFEED, &lf);
}

static void slic_ring(int fd, int enable)
{
	if (fd < 0)
		return;
	struct en75xx_voice_ring rng = {
		.enable = enable ? 1u : 0u,
		.cadence_on_ms = enable ? 1000u : 0u,
		.cadence_off_ms = enable ? 4000u : 0u,
		.reserved = 0
	};
	(void)ioctl(fd, EN75XX_VOICE_SET_RING, &rng);
}

static void slic_tone(int fd, uint32_t f1, uint32_t f2, int32_t dbm, uint32_t on_ms, uint32_t off_ms)
{
	if (fd < 0)
		return;
	struct en75xx_voice_tone tn = {
		.freq1_hz = f1,
		.freq2_hz = f2,
		.level_dbm = dbm,
		.on_ms = on_ms,
		.off_ms = off_ms,
		.reserved = 0
	};
	(void)ioctl(fd, EN75XX_VOICE_SET_TONE, &tn);
}

int main(int argc, char **argv)
{
	sip_cfg_t cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.port = 5060;
	cfg.local_sip_port = 5060;
	cfg.local_rtp_port = 10000;
	cfg.dial_timeout = 4;
	cfg.reg_expires = 180;
	cfg.cid_mode = 1; /* default Bellcore FSK */
	snprintf(cfg.fxs_dev, sizeof(cfg.fxs_dev), "/dev/en75xx-fxs0");
	snprintf(cfg.led_path, sizeof(cfg.led_path), "/sys/class/leds/green:voip-27/brightness");
	snprintf(cfg.state_file, sizeof(cfg.state_file), "/var/run/xc220-sipd.json");

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-s") && i + 1 < argc)
			snprintf(cfg.server, sizeof(cfg.server), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-p") && i + 1 < argc)
			cfg.port = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-u") && i + 1 < argc)
			snprintf(cfg.username, sizeof(cfg.username), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-P") && i + 1 < argc)
			snprintf(cfg.password, sizeof(cfg.password), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-n") && i + 1 < argc)
			snprintf(cfg.display_name, sizeof(cfg.display_name), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-l") && i + 1 < argc)
			cfg.local_sip_port = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-r") && i + 1 < argc)
			cfg.local_rtp_port = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-c") && i + 1 < argc)
			cfg.prefer_alaw = !strcasecmp(argv[++i], "pcma");
		else if (!strcmp(argv[i], "-T") && i + 1 < argc)
			cfg.dial_timeout = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-d") && i + 1 < argc)
			snprintf(cfg.fxs_dev, sizeof(cfg.fxs_dev), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-L") && i + 1 < argc)
			snprintf(cfg.led_path, sizeof(cfg.led_path), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-j") && i + 1 < argc)
			snprintf(cfg.state_file, sizeof(cfg.state_file), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-I") && i + 1 < argc)
			snprintf(cfg.bind_ifname, sizeof(cfg.bind_ifname), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-O") && i + 1 < argc)
			snprintf(cfg.outbound_proxy, sizeof(cfg.outbound_proxy), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-A") && i + 1 < argc)
			snprintf(cfg.auth_user, sizeof(cfg.auth_user), "%s", argv[++i]);
		else if (!strcmp(argv[i], "-e") && i + 1 < argc) {
			cfg.reg_expires = atoi(argv[++i]);
			if (cfg.reg_expires < 60) cfg.reg_expires = 60;
			if (cfg.reg_expires > 3600) cfg.reg_expires = 3600;
		}
		else if (!strcmp(argv[i], "-k") && i + 1 < argc) {
			cfg.keepalive_interval = atoi(argv[++i]);
			if (cfg.keepalive_interval < 0) cfg.keepalive_interval = 0;
			if (cfg.keepalive_interval > 300) cfg.keepalive_interval = 300;
		}
		else if (!strcmp(argv[i], "-C") && i + 1 < argc) {
			const char *cm = argv[++i];
			if (!strcasecmp(cm, "none")) cfg.cid_mode = 0;
			else if (!strcasecmp(cm, "dtmf")) cfg.cid_mode = 2;
			else cfg.cid_mode = 1;
		} else {
			fprintf(stderr, "Usage: xc220-sipd -s server -u user -P pass [-p 5060] [-O proxy1,proxy2] [-A auth_user] [-e 60..3600] [-c pcmu|pcma] [-C fsk|dtmf|none] [-I ifname] [-k 0..300]\n");
			return 1;
		}
	}

	if (!cfg.server[0] || !cfg.username[0]) {
		fprintf(stderr, "xc220-sipd: -s <server> and -u <username> required\n");
		return 1;
	}

	openlog("xc220-sipd", LOG_PID, LOG_DAEMON);
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	struct sockaddr_in dns_addrs[8];
	int dns_idx = 0;
	int dns_count = xc_sip_resolve_targets(&cfg, dns_addrs, 8);
	if (dns_count <= 0) {
		syslog(LOG_ERR, "failed to resolve SIP target %s (proxy=%s)", cfg.server, cfg.outbound_proxy);
		return 1;
	}
	struct sockaddr_in reg_addr = dns_addrs[0];
	cfg.active_server_port = ntohs(reg_addr.sin_port);
	inet_ntop(AF_INET, &reg_addr.sin_addr, cfg.active_server_ip, sizeof(cfg.active_server_ip));

	struct in_addr bind_ip = { .s_addr = INADDR_ANY };
	if (cfg.bind_ifname[0] && get_if_ipv4(cfg.bind_ifname, &bind_ip) == 0) {
		inet_ntop(AF_INET, &bind_ip, cfg.local_ip, sizeof(cfg.local_ip));
	} else if (discover_local_ip(&reg_addr, cfg.bind_ifname, cfg.local_ip, sizeof(cfg.local_ip)) < 0) {
		snprintf(cfg.local_ip, sizeof(cfg.local_ip), "192.168.1.1");
	}

	int sip_fd = socket(AF_INET, SOCK_DGRAM, 0);
	int rtp_fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (sip_fd < 0 || rtp_fd < 0)
		return 1;
	if (cfg.bind_ifname[0]) {
		socklen_t iflen = (socklen_t)(strlen(cfg.bind_ifname) + 1);
		if (setsockopt(sip_fd, SOL_SOCKET, SO_BINDTODEVICE, cfg.bind_ifname, iflen) < 0)
			syslog(LOG_WARNING, "SO_BINDTODEVICE(%s) SIP failed: %s", cfg.bind_ifname, strerror(errno));
		if (setsockopt(rtp_fd, SOL_SOCKET, SO_BINDTODEVICE, cfg.bind_ifname, iflen) < 0)
			syslog(LOG_WARNING, "SO_BINDTODEVICE(%s) RTP failed: %s", cfg.bind_ifname, strerror(errno));
	}

	struct sockaddr_in bind_sip = { .sin_family = AF_INET, .sin_port = htons((uint16_t)cfg.local_sip_port) };
	bind_sip.sin_addr = bind_ip;
	if (bind(sip_fd, (struct sockaddr *)&bind_sip, sizeof(bind_sip)) < 0) {
		syslog(LOG_ERR, "bind SIP :%d failed: %s", cfg.local_sip_port, strerror(errno));
		return 1;
	}
	struct sockaddr_in bind_rtp = { .sin_family = AF_INET, .sin_port = htons((uint16_t)cfg.local_rtp_port) };
	bind_rtp.sin_addr = bind_ip;
	if (bind(rtp_fd, (struct sockaddr *)&bind_rtp, sizeof(bind_rtp)) < 0) {
		syslog(LOG_ERR, "bind RTP :%d failed: %s", cfg.local_rtp_port, strerror(errno));
		return 1;
	}

	int fxs_fd = open(cfg.fxs_dev, O_RDWR | O_NONBLOCK);
	if (fxs_fd < 0) {
		syslog(LOG_ERR, "open %s failed: %s", cfg.fxs_dev, strerror(errno));
		return 1;
	}
	slic_set_lf(fxs_fd, EN75XX_VOICE_LINEFEED_STANDBY);
	set_led(cfg.led_path, 0);

	int registered = 0, reg_status = 0;
	uint32_t reg_cseq = 1, call_cseq = 1;
	char reg_call_id[128];
	snprintf(reg_call_id, sizeof(reg_call_id), "xc220-reg-%d@%s", getpid(), cfg.local_ip);
	time_t last_reg = 0, last_ka = 0, state_ts = 0, last_digit_ts = 0;
	int reg_unanswered = 0;
	uint32_t ka_cseq = 1;
	char ka_call_id[128];
	snprintf(ka_call_id, sizeof(ka_call_id), "xc220-ka-%d@%s", getpid(), cfg.local_ip);

	call_state_t call_st = CALL_IDLE;
	char dial_buf[64] = "";
	size_t dial_len = 0;
	char cur_peer[64] = "";
	char cur_call_id[96] = "";
	char in_via[256] = "", in_from[256] = "", in_to[256] = "", in_cseq[64] = "";
	char out_from_tag[32] = "xc220tag";
	char out_to_hdr[256] = "";
	struct sockaddr_in peer_sip_addr = reg_addr;
	struct sockaddr_in rtp_peer = { 0 };
	int active_pt = cfg.prefer_alaw ? 8 : 0;
	uint16_t rtp_seq = 1;
	uint32_t rtp_ts = 0;
	uint32_t rtp_ssrc = (uint32_t)(0x58430000u ^ (unsigned)getpid());
	uint64_t rtp_rx = 0, rtp_tx = 0;
	dtmf_detector_t dtmf_det;
	xc_dtmf_init(&dtmf_det);
	uint32_t prev_hook = EN75XX_VOICE_ONHOOK;
	int16_t cid_buf[24000];
	size_t cid_len = 0, cid_pos = 0;
	int cid_state = 0; /* 0=idle, 1=wait silent window after 1st ring, 2=sending PCM */
	struct timespec cid_arm_ts = { 0, 0 };
	struct timespec cid_last_chunk = { 0, 0 };

	write_runtime_json(&cfg, registered, reg_status, call_st, cur_peer, rtp_rx, rtp_tx);

	while (!g_stop) {
		time_t now = time(NULL);

		/* Periodic SIP REGISTER (with proxy/DNS round-robin failover on 2 missed tries) */
		int reg_period = (cfg.reg_expires * 2) / 3;
		if (reg_period < 30) reg_period = 30;
		if (last_reg == 0 || now - last_reg >= reg_period) {
			if (last_reg != 0 && ++reg_unanswered >= 2 && dns_count > 0) {
				dns_idx++;
				if (dns_idx >= dns_count) {
					int nc = xc_sip_resolve_targets(&cfg, dns_addrs, 8);
					if (nc > 0)
						dns_count = nc;
					dns_idx = 0;
				}
				reg_addr = dns_addrs[dns_idx];
				peer_sip_addr = reg_addr;
				cfg.active_server_port = ntohs(reg_addr.sin_port);
				inet_ntop(AF_INET, &reg_addr.sin_addr, cfg.active_server_ip, sizeof(cfg.active_server_ip));
				reg_unanswered = 0;
				syslog(LOG_INFO, "REGISTER timeout: rotating SIP target to %s:%d (idx %d/%d)",
				       cfg.active_server_ip, cfg.active_server_port, dns_idx + 1, dns_count);
			}
			char pkt[2048], branch[48];
			snprintf(branch, sizeof(branch), "z9hG4bK-%ld-%u", (long)now, reg_cseq);
			size_t len = xc_sip_build_register(pkt, sizeof(pkt), &cfg, reg_call_id,
							   reg_cseq++, branch, "reg1", NULL, cfg.reg_expires);
			if (len)
				sendto(sip_fd, pkt, len, 0, (struct sockaddr *)&reg_addr, sizeof(reg_addr));
			last_reg = now;
		}

		/* BSNL 240612 SIP OPTIONS keep-alive */
		if (cfg.keepalive_interval > 0 && peer_sip_addr.sin_port != 0 &&
		    now - last_ka >= cfg.keepalive_interval) {
			char kp[1024], kb[48];
			snprintf(kb, sizeof(kb), "z9hG4bKka-%ld-%u", (long)now, ka_cseq);
			size_t klen = xc_sip_build_options(kp, sizeof(kp), &cfg, ka_call_id,
							   ka_cseq++, kb, "ka1");
			if (klen)
				sendto(sip_fd, kp, klen, 0, (struct sockaddr *)&peer_sip_addr, sizeof(peer_sip_addr));
			last_ka = now;
		}

		/* Poll FXS hook status */
		struct en75xx_voice_line_state ls;
		if (ioctl(fxs_fd, EN75XX_VOICE_GET_STATE, &ls) == 0 && ls.hook != prev_hook) {
			prev_hook = ls.hook;
			if (ls.hook == EN75XX_VOICE_OFFHOOK) {
				if (call_st == CALL_IDLE) {
					call_st = CALL_DIALING;
					dial_len = 0;
					dial_buf[0] = '\0';
					xc_dtmf_init(&dtmf_det);
					slic_set_lf(fxs_fd, EN75XX_VOICE_LINEFEED_ACTIVE);
					(void)ioctl(fxs_fd, EN75XX_VOICE_FLUSH);
					slic_tone(fxs_fd, 350, 440, -13, 0, 0);
					last_digit_ts = now;
				} else if (call_st == CALL_RINGING_IN) {
					cid_state = 0;
					cid_pos = 0;
					cid_len = 0;
					slic_ring(fxs_fd, 0);
					slic_set_lf(fxs_fd, EN75XX_VOICE_LINEFEED_ACTIVE);
					(void)ioctl(fxs_fd, EN75XX_VOICE_FLUSH);
					set_led(cfg.led_path, 1);
					char sdp[512], resp[2048];
					size_t slen = xc_sip_build_sdp(sdp, sizeof(sdp), cfg.local_ip,
								       cfg.local_rtp_port, cfg.prefer_alaw);
					int rlen = snprintf(resp, sizeof(resp),
							    "SIP/2.0 200 OK\r\n"
							    "Via: %s\r\nFrom: %s\r\nTo: %s;tag=xc220ans\r\n"
							    "Call-ID: %s\r\nCSeq: %s\r\n"
							    "Contact: <sip:%s@%s:%d>\r\n"
							    "Content-Type: application/sdp\r\nContent-Length: %zu\r\n\r\n%s",
							    in_via, in_from, in_to, cur_call_id, in_cseq,
							    cfg.username, cfg.local_ip, cfg.local_sip_port, slen, sdp);
					if (rlen > 0)
						sendto(sip_fd, resp, (size_t)rlen, 0,
						       (struct sockaddr *)&peer_sip_addr, sizeof(peer_sip_addr));
					call_st = CALL_ACTIVE;
					state_ts = now;
				}
			} else {
				/* ONHOOK: tear down any call */
				slic_ring(fxs_fd, 0);
				slic_tone(fxs_fd, 0, 0, 0, 0, 0);
				if (call_st == CALL_ACTIVE) {
					uint32_t seq = call_cseq++;
					char bye[1024];
					char route_line[224] = "";
					xc_sip_format_route_hdr(&cfg, route_line, sizeof(route_line));
					int blen = snprintf(bye, sizeof(bye),
							    "BYE sip:%s@%s:%d SIP/2.0\r\n"
							    "Via: SIP/2.0/UDP %s:%d;branch=z9hG4bKbye%u;rport\r\n"
							    "%s"
							    "Max-Forwards: 70\r\nFrom: \"%s\" <sip:%s@%s>;tag=%s\r\n"
							    "To: %s\r\nCall-ID: %s\r\nCSeq: %u BYE\r\nContent-Length: 0\r\n\r\n",
							    cur_peer[0] ? cur_peer : cfg.username, cfg.server, cfg.port,
							    cfg.local_ip, cfg.local_sip_port, seq, route_line,
							    cfg.username, cfg.username, cfg.server, out_from_tag,
							    out_to_hdr[0] ? out_to_hdr : in_from, cur_call_id, seq);
					if (blen > 0)
						sendto(sip_fd, bye, (size_t)blen, 0,
						       (struct sockaddr *)&peer_sip_addr, sizeof(peer_sip_addr));
				}
				slic_set_lf(fxs_fd, EN75XX_VOICE_LINEFEED_STANDBY);
				call_st = CALL_IDLE;
				cur_peer[0] = '\0';
				set_led(cfg.led_path, registered ? 1 : 0);
			}
			write_runtime_json(&cfg, registered, reg_status, call_st, cur_peer, rtp_rx, rtp_tx);
		}

		/* Outgoing dial completion timeout */
		if (call_st == CALL_DIALING && dial_len > 0 && (now - last_digit_ts >= cfg.dial_timeout)) {
			slic_tone(fxs_fd, 0, 0, 0, 0, 0);
			snprintf(cur_peer, sizeof(cur_peer), "%s", dial_buf);
			snprintf(cur_call_id, sizeof(cur_call_id), "xc220-inv-%ld-%u@%s",
				 (long)now, call_cseq, cfg.local_ip);
			snprintf(out_to_hdr, sizeof(out_to_hdr), "<sip:%s@%s:%d>", cur_peer, cfg.server, cfg.port);
			peer_sip_addr = reg_addr;

			uint32_t seq = call_cseq++;
			char sdp[512], inv[2048];
			size_t slen = xc_sip_build_sdp(sdp, sizeof(sdp), cfg.local_ip,
						       cfg.local_rtp_port, cfg.prefer_alaw);
			char route_line[224] = "";
			xc_sip_format_route_hdr(&cfg, route_line, sizeof(route_line));
			int ilen = snprintf(inv, sizeof(inv),
					    "INVITE sip:%s@%s:%d SIP/2.0\r\n"
					    "Via: SIP/2.0/UDP %s:%d;branch=z9hG4bKinv%u;rport\r\n"
					    "%s"
					    "Max-Forwards: 70\r\n"
					    "From: \"%s\" <sip:%s@%s>;tag=%s\r\n"
					    "To: %s\r\nCall-ID: %s\r\nCSeq: %u INVITE\r\n"
					    "Contact: <sip:%s@%s:%d>\r\n"
					    "Content-Type: application/sdp\r\nContent-Length: %zu\r\n\r\n%s",
					    cur_peer, cfg.server, cfg.port,
					    cfg.local_ip, cfg.local_sip_port, seq, route_line,
					    cfg.username, cfg.username, cfg.server, out_from_tag,
					    out_to_hdr, cur_call_id, seq,
					    cfg.username, cfg.local_ip, cfg.local_sip_port, slen, sdp);
			if (ilen > 0)
				sendto(sip_fd, inv, (size_t)ilen, 0,
				       (struct sockaddr *)&peer_sip_addr, sizeof(peer_sip_addr));
			call_st = CALL_CALLING;
			state_ts = now;
			write_runtime_json(&cfg, registered, reg_status, call_st, cur_peer, rtp_rx, rtp_tx);
		}

		struct pollfd pfds[3] = {
			{ .fd = sip_fd, .events = POLLIN },
			{ .fd = rtp_fd, .events = POLLIN },
			{ .fd = fxs_fd, .events = (call_st == CALL_DIALING || call_st == CALL_ACTIVE) ? POLLIN : 0 },
		};
		poll(pfds, 3, 25);

		/* Handle SIP packet */
		if (pfds[0].revents & POLLIN) {
			char msg[4096];
			struct sockaddr_in from;
			socklen_t flen = sizeof(from);
			ssize_t n = recvfrom(sip_fd, msg, sizeof(msg) - 1, 0, (struct sockaddr *)&from, &flen);
			if (n > 0) {
				msg[n] = '\0';
				int code = xc_sip_parse_status(msg);
				if (code > 0) {
					char cseq_h[64] = "";
					xc_sip_find_header(msg, "CSeq", cseq_h, sizeof(cseq_h));
					if (strstr(cseq_h, "OPTIONS")) {
						/* Keep-alive response; leave reg/call state untouched. */
					} else if (strstr(cseq_h, "REGISTER")) {
						reg_unanswered = 0;
						reg_status = code;
						if (code >= 500 && dns_count > 1) {
							dns_idx = (dns_idx + 1) % dns_count;
							reg_addr = dns_addrs[dns_idx];
							peer_sip_addr = reg_addr;
							cfg.active_server_port = ntohs(reg_addr.sin_port);
							inet_ntop(AF_INET, &reg_addr.sin_addr, cfg.active_server_ip, sizeof(cfg.active_server_ip));
							syslog(LOG_INFO, "REGISTER %d: rotating SIP target to %s:%d",
							       code, cfg.active_server_ip, cfg.active_server_port);
						}
						if (code == 200) {
							registered = 1;
							if (call_st == CALL_IDLE)
								set_led(cfg.led_path, 1);
						} else if (code == 401 || code == 407) {
							char chal[512] = "", auth[768] = "", pkt[2048], uri[160];
							const char *chdr = (code == 401) ? "WWW-Authenticate" : "Proxy-Authenticate";
							xc_sip_find_header(msg, chdr, chal, sizeof(chal));
							snprintf(uri, sizeof(uri), "sip:%s:%d", cfg.server, cfg.port);
							const char *auser = cfg.auth_user[0] ? cfg.auth_user : cfg.username;
							if (xc_sip_build_digest_auth("REGISTER", uri, auser, cfg.password,
										     chal, 1, "xc220cn", auth, sizeof(auth)) == 0) {
								char branch[48];
								snprintf(branch, sizeof(branch), "z9hG4bK-%ld-%u", (long)now, reg_cseq);
								size_t len = xc_sip_build_register(pkt, sizeof(pkt), &cfg, reg_call_id,
												   reg_cseq++, branch, "reg1", auth, cfg.reg_expires);
								if (len)
									sendto(sip_fd, pkt, len, 0,
									       (struct sockaddr *)&reg_addr, sizeof(reg_addr));
							}
						} else if (code >= 300) {
							registered = 0;
						}
						write_runtime_json(&cfg, registered, reg_status, call_st, cur_peer, rtp_rx, rtp_tx);
					} else if (strstr(cseq_h, "INVITE") && call_st == CALL_CALLING) {
						if (code >= 300) {
							char rto[256] = "", ack[1024];
							xc_sip_find_header(msg, "To", rto, sizeof(rto));
							char route_line[224] = "";
							xc_sip_format_route_hdr(&cfg, route_line, sizeof(route_line));
							int alen = snprintf(ack, sizeof(ack),
									    "ACK sip:%s@%s:%d SIP/2.0\r\n"
									    "Via: SIP/2.0/UDP %s:%d;branch=z9hG4bKackf%u;rport\r\n"
									    "%s"
									    "Max-Forwards: 70\r\nFrom: \"%s\" <sip:%s@%s>;tag=%s\r\n"
									    "To: %s\r\nCall-ID: %s\r\nCSeq: %u ACK\r\nContent-Length: 0\r\n\r\n",
									    cur_peer, cfg.server, cfg.port,
									    cfg.local_ip, cfg.local_sip_port, call_cseq, route_line,
									    cfg.username, cfg.username, cfg.server, out_from_tag,
									    rto[0] ? rto : out_to_hdr, cur_call_id, call_cseq - 1);
							if (alen > 0)
								sendto(sip_fd, ack, (size_t)alen, 0,
								       (struct sockaddr *)&peer_sip_addr, sizeof(peer_sip_addr));
						}
						if (code == 180 || code == 183) {
							slic_tone(fxs_fd, 440, 480, -16, 2000, 4000);
						} else if (code == 200) {
							char rip[64];
							uint16_t rport = 0;
							if (xc_sip_extract_sdp(msg, rip, sizeof(rip), &rport, &active_pt) == 0 && ((active_pt = xc_sip_select_sdp_pt(msg, cfg.prefer_alaw)) >= 0))
								resolve_udp(rip, rport, &rtp_peer);
							xc_sip_find_header(msg, "To", out_to_hdr, sizeof(out_to_hdr));
							slic_tone(fxs_fd, 0, 0, 0, 0, 0);
							char ack[1024];
							char route_line[224] = "";
							xc_sip_format_route_hdr(&cfg, route_line, sizeof(route_line));
							int alen = snprintf(ack, sizeof(ack),
									    "ACK sip:%s@%s:%d SIP/2.0\r\n"
									    "Via: SIP/2.0/UDP %s:%d;branch=z9hG4bKack%u;rport\r\n"
									    "%s"
									    "Max-Forwards: 70\r\nFrom: \"%s\" <sip:%s@%s>;tag=%s\r\n"
									    "To: %s\r\nCall-ID: %s\r\nCSeq: %u ACK\r\nContent-Length: 0\r\n\r\n",
									    cur_peer, cfg.server, cfg.port,
									    cfg.local_ip, cfg.local_sip_port, call_cseq, route_line,
									    cfg.username, cfg.username, cfg.server, out_from_tag,
									    out_to_hdr, cur_call_id, call_cseq - 1);
							if (alen > 0)
								sendto(sip_fd, ack, (size_t)alen, 0,
								       (struct sockaddr *)&peer_sip_addr, sizeof(peer_sip_addr));
							call_st = CALL_ACTIVE;
							state_ts = now;
						} else if ((code == 401 || code == 407) && cfg.password[0]) {
							char chal[512] = "", auth[768] = "", uri[192], sdp[512], inv[2048];
							xc_sip_find_header(msg, code == 401 ? "WWW-Authenticate" : "Proxy-Authenticate",
									   chal, sizeof(chal));
							snprintf(uri, sizeof(uri), "sip:%s@%s:%d", cur_peer, cfg.server, cfg.port);
							const char *auser = cfg.auth_user[0] ? cfg.auth_user : cfg.username;
							if (xc_sip_build_digest_auth("INVITE", uri, auser, cfg.password,
										     chal, 1, "xc220inv", auth, sizeof(auth)) == 0) {
								char route_line[224] = "";
								xc_sip_format_route_hdr(&cfg, route_line, sizeof(route_line));
								size_t slen = xc_sip_build_sdp(sdp, sizeof(sdp), cfg.local_ip,
											       cfg.local_rtp_port, cfg.prefer_alaw);
								uint32_t seq = call_cseq++;
								int ilen = snprintf(inv, sizeof(inv),
										    "INVITE %s SIP/2.0\r\n"
										    "Via: SIP/2.0/UDP %s:%d;branch=z9hG4bKinva%u;rport\r\n"
										    "%s"
										    "Max-Forwards: 70\r\nFrom: \"%s\" <sip:%s@%s>;tag=%s\r\n"
										    "To: %s\r\nCall-ID: %s\r\nCSeq: %u INVITE\r\n"
										    "Contact: <sip:%s@%s:%d>\r\n"
										    "%s: %s\r\nContent-Type: application/sdp\r\nContent-Length: %zu\r\n\r\n%s",
										    uri, cfg.local_ip, cfg.local_sip_port, seq, route_line,
										    cfg.username, cfg.username, cfg.server, out_from_tag,
										    out_to_hdr, cur_call_id, seq,
										    cfg.username, cfg.local_ip, cfg.local_sip_port,
										    code == 401 ? "Authorization" : "Proxy-Authorization",
										    auth, slen, sdp);
								if (ilen > 0)
									sendto(sip_fd, inv, (size_t)ilen, 0,
									       (struct sockaddr *)&peer_sip_addr, sizeof(peer_sip_addr));
							}
						} else if (code >= 400) {
							slic_tone(fxs_fd, 480, 620, -16, 500, 500);
							call_st = CALL_BUSY;
						}
						write_runtime_json(&cfg, registered, reg_status, call_st, cur_peer, rtp_rx, rtp_tx);
					}
				} else if (strncmp(msg, "INVITE ", 7) == 0 && call_st == CALL_IDLE) {
					peer_sip_addr = from;
					xc_sip_find_header(msg, "Via", in_via, sizeof(in_via));
					xc_sip_find_header(msg, "From", in_from, sizeof(in_from));
					xc_sip_find_header(msg, "To", in_to, sizeof(in_to));
					xc_sip_find_header(msg, "Call-ID", cur_call_id, sizeof(cur_call_id));
					xc_sip_find_header(msg, "CSeq", in_cseq, sizeof(in_cseq));
					xc_sip_extract_uri_user(in_from, cur_peer, sizeof(cur_peer));
					char cid_name[64] = "";
					xc_sip_extract_display_name(in_from, cid_name, sizeof(cid_name));

					char rip[64];
					uint16_t rport = 0;
					if (xc_sip_extract_sdp(msg, rip, sizeof(rip), &rport, &active_pt) == 0 && ((active_pt = xc_sip_select_sdp_pt(msg, cfg.prefer_alaw)) >= 0))
						resolve_udp(rip, rport, &rtp_peer);

					char ring180[1024];
					int rlen = snprintf(ring180, sizeof(ring180),
							    "SIP/2.0 180 Ringing\r\nVia: %s\r\nFrom: %s\r\n"
							    "To: %s;tag=xc220ans\r\nCall-ID: %s\r\nCSeq: %s\r\n"
							    "Content-Length: 0\r\n\r\n",
							    in_via, in_from, in_to, cur_call_id, in_cseq);
					if (rlen > 0)
						sendto(sip_fd, ring180, (size_t)rlen, 0, (struct sockaddr *)&from, flen);
					slic_ring(fxs_fd, 1);
					call_st = CALL_RINGING_IN;
					cid_len = 0;
					cid_pos = 0;
					cid_state = 0;
					if (cfg.cid_mode == 1)
						cid_len = xc_cid_generate_fsk(cur_peer, cid_name, cid_buf,
								      sizeof(cid_buf) / sizeof(cid_buf[0]));
					else if (cfg.cid_mode == 2)
						cid_len = xc_cid_generate_dtmf(cur_peer, cid_buf,
								       sizeof(cid_buf) / sizeof(cid_buf[0]));
					if (cid_len > 0) {
						clock_gettime(CLOCK_MONOTONIC, &cid_arm_ts);
						cid_state = 1;
					}
					write_runtime_json(&cfg, registered, reg_status, call_st, cur_peer, rtp_rx, rtp_tx);
				} else if (strncmp(msg, "BYE ", 4) == 0 || strncmp(msg, "CANCEL ", 7) == 0) {
					char via[256] = "", fr[256] = "", to[256] = "", cid[96] = "", cs[64] = "";
					xc_sip_find_header(msg, "Via", via, sizeof(via));
					xc_sip_find_header(msg, "From", fr, sizeof(fr));
					xc_sip_find_header(msg, "To", to, sizeof(to));
					xc_sip_find_header(msg, "Call-ID", cid, sizeof(cid));
					xc_sip_find_header(msg, "CSeq", cs, sizeof(cs));
					char ok[1024];
					int olen = snprintf(ok, sizeof(ok),
							    "SIP/2.0 200 OK\r\nVia: %s\r\nFrom: %s\r\n"
							    "To: %s\r\nCall-ID: %s\r\nCSeq: %s\r\nContent-Length: 0\r\n\r\n",
							    via, fr, to, cid, cs);
					if (olen > 0)
						sendto(sip_fd, ok, (size_t)olen, 0, (struct sockaddr *)&from, flen);
					cid_state = 0;
					cid_pos = 0;
					cid_len = 0;
					slic_ring(fxs_fd, 0);
					slic_tone(fxs_fd, 0, 0, 0, 0, 0);
					slic_set_lf(fxs_fd, EN75XX_VOICE_LINEFEED_STANDBY);
					call_st = CALL_IDLE;
					cur_peer[0] = '\0';
					write_runtime_json(&cfg, registered, reg_status, call_st, cur_peer, rtp_rx, rtp_tx);
				}
			}
		}

		/* RTP -> FXS */
		if (pfds[1].revents & POLLIN) {
			uint8_t rtp[512];
			ssize_t rn = recvfrom(rtp_fd, rtp, sizeof(rtp), 0, NULL, NULL);
			if (rn > 12 && call_st == CALL_ACTIVE) {
				int is_alaw = ((rtp[1] & 0x7f) == 8);
				size_t samples = (size_t)(rn - 12);
				if (samples > 240)
					samples = 240;
				int16_t pcm[240];
				xc_g711_to_pcm(rtp + 12, pcm, samples, is_alaw);
				if (write(fxs_fd, pcm, samples * sizeof(int16_t)) < 0) {}
				rtp_rx++;
			}
		}

		/* FXS -> DTMF or RTP */
		if (pfds[2].revents & POLLIN) {
			int16_t pcm[DTMF_FRAME_SAMPLES];
			ssize_t fn = read(fxs_fd, pcm, sizeof(pcm));
			if (fn == (ssize_t)sizeof(pcm)) {
				if (call_st == CALL_DIALING) {
					char d = xc_dtmf_process_frame(&dtmf_det, pcm, DTMF_FRAME_SAMPLES);
					if (d) {
						slic_tone(fxs_fd, 0, 0, 0, 0, 0);
						last_digit_ts = now;
						if (d == '#') {
							last_digit_ts = now - cfg.dial_timeout - 1;
						} else if (dial_len + 1 < sizeof(dial_buf)) {
							dial_buf[dial_len++] = d;
							dial_buf[dial_len] = '\0';
						}
					}
				} else if (call_st == CALL_ACTIVE && rtp_peer.sin_port != 0) {
					uint8_t rtp[12 + DTMF_FRAME_SAMPLES];
					rtp[0] = 0x80;
					rtp[1] = (uint8_t)(active_pt & 0x7f);
					rtp[2] = (uint8_t)(rtp_seq >> 8);
					rtp[3] = (uint8_t)(rtp_seq & 0xff);
					rtp_seq++;
					rtp[4] = (uint8_t)(rtp_ts >> 24);
					rtp[5] = (uint8_t)(rtp_ts >> 16);
					rtp[6] = (uint8_t)(rtp_ts >> 8);
					rtp[7] = (uint8_t)(rtp_ts & 0xff);
					rtp_ts += DTMF_FRAME_SAMPLES;
					rtp[8] = (uint8_t)(rtp_ssrc >> 24);
					rtp[9] = (uint8_t)(rtp_ssrc >> 16);
					rtp[10] = (uint8_t)(rtp_ssrc >> 8);
					rtp[11] = (uint8_t)(rtp_ssrc & 0xff);
					xc_pcm_to_g711(pcm, rtp + 12, DTMF_FRAME_SAMPLES, active_pt == 8);
					sendto(rtp_fd, rtp, sizeof(rtp), 0,
					       (struct sockaddr *)&rtp_peer, sizeof(rtp_peer));
					rtp_tx++;
				}
			}
		}
		/* Non-blocking Type-I Caller ID playback (between 1st and 2nd ring) */
		if (call_st == CALL_RINGING_IN && cid_state != 0) {
			struct timespec mnow;
			clock_gettime(CLOCK_MONOTONIC, &mnow);
			if (cid_state == 1) {
				long ms = (mnow.tv_sec - cid_arm_ts.tv_sec) * 1000L +
					  (mnow.tv_nsec - cid_arm_ts.tv_nsec) / 1000000L;
				/* 1000 ms first ring burst + 500 ms silent guard */
				if (ms >= 1500L) {
					cid_state = 2;
					cid_pos = 0;
					cid_last_chunk = mnow;
					(void)ioctl(fxs_fd, EN75XX_VOICE_FLUSH);
				}
			} else if (cid_state == 2) {
				long ms = (mnow.tv_sec - cid_last_chunk.tv_sec) * 1000L +
					  (mnow.tv_nsec - cid_last_chunk.tv_nsec) / 1000000L;
				if (ms >= 20L) {
					size_t chunk = cid_len - cid_pos;
					if (chunk > DTMF_FRAME_SAMPLES)
						chunk = DTMF_FRAME_SAMPLES;
					if (chunk > 0) {
						if (write(fxs_fd, cid_buf + cid_pos, chunk * sizeof(int16_t)) < 0) {}
						cid_pos += chunk;
					}
					cid_last_chunk = mnow;
					if (cid_pos >= cid_len)
						cid_state = 0;
				}
			}
		}
		(void)state_ts;
	}

	slic_ring(fxs_fd, 0);
	slic_tone(fxs_fd, 0, 0, 0, 0, 0);
	slic_set_lf(fxs_fd, EN75XX_VOICE_LINEFEED_STANDBY);
	set_led(cfg.led_path, 0);
	close(fxs_fd);
	close(sip_fd);
	close(rtp_fd);
	closelog();
	return 0;
}
#endif /* XC220_UNIT_TEST */
