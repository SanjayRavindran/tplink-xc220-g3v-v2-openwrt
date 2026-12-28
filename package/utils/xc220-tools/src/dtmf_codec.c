#include "dtmf_codec.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- G.711 u-law / A-law (Sun/ITU reference bit-exact conversion) ---- */

#define BIAS 0x84
#define CLIP 32635

uint8_t xc_linear2ulaw(int16_t pcm_val)
{
	static const uint8_t seg_uend[8] = {
		0x3f, 0x7f, 0xff, 0x1ff >> 4, 0, 0, 0, 0
	};
	int sign, exponent, mantissa;
	int val = pcm_val;

	(void)seg_uend;
	sign = (val >> 8) & 0x80;
	if (sign)
		val = -val;
	if (val > CLIP)
		val = CLIP;
	val += BIAS;

	exponent = 7;
	for (int exp_mask = 0x4000; (val & exp_mask) == 0 && exponent > 0;
	     exponent--, exp_mask >>= 1) {
	}
	mantissa = (val >> (exponent + 3)) & 0x0f;
	return (uint8_t)~(sign | (exponent << 4) | mantissa);
}

int16_t xc_ulaw2linear(uint8_t u_val)
{
	int t;

	u_val = (uint8_t)~u_val;
	t = ((u_val & 0x0f) << 3) + BIAS;
	t <<= ((unsigned)u_val & 0x70) >> 4;
	return (u_val & 0x80) ? (int16_t)(BIAS - t) : (int16_t)(t - BIAS);
}

uint8_t xc_linear2alaw(int16_t pcm_val)
{
	int mask, seg;
	uint8_t aval;
	int val = pcm_val;

	val >>= 3;
	if (val >= 0) {
		mask = 0xD5;
	} else {
		mask = 0x55;
		val = -val - 1;
	}
	if (val > 0xfff)
		val = 0xfff;

	if (val < 32) {
		seg = 0;
		aval = (uint8_t)((val >> 1) & 0x0f);
	} else {
		seg = 1;
		int tmp = val;
		while (tmp >= 64 && seg < 7) {
			tmp >>= 1;
			seg++;
		}
		aval = (uint8_t)((seg << 4) | ((val >> seg) & 0x0f));
	}
	return (uint8_t)(aval ^ mask);
}

int16_t xc_alaw2linear(uint8_t a_val)
{
	int t, seg;

	a_val ^= 0x55;
	t = (a_val & 0x0f) << 4;
	seg = ((unsigned)a_val & 0x70) >> 4;
	switch (seg) {
	case 0:
		t += 8;
		break;
	case 1:
		t += 0x108;
		break;
	default:
		t += 0x108;
		t <<= (seg - 1);
		break;
	}
	return (a_val & 0x80) ? (int16_t)t : (int16_t)(-t);
}

void xc_pcm_to_g711(const int16_t *pcm, uint8_t *out, size_t samples, int is_alaw)
{
	if (is_alaw) {
		for (size_t i = 0; i < samples; i++)
			out[i] = xc_linear2alaw(pcm[i]);
	} else {
		for (size_t i = 0; i < samples; i++)
			out[i] = xc_linear2ulaw(pcm[i]);
	}
}

void xc_g711_to_pcm(const uint8_t *in, int16_t *pcm, size_t samples, int is_alaw)
{
	if (is_alaw) {
		for (size_t i = 0; i < samples; i++)
			pcm[i] = xc_alaw2linear(in[i]);
	} else {
		for (size_t i = 0; i < samples; i++)
			pcm[i] = xc_ulaw2linear(in[i]);
	}
}

/* ---- Goertzel 8-tone DTMF detector ---- */

void xc_dtmf_init(dtmf_detector_t *det)
{
	if (det)
		memset(det, 0, sizeof(*det));
}

static char decode_dtmf_raw(const int16_t *samples, size_t count)
{
	static const double row_freqs[4] = { 697.0, 770.0, 852.0, 941.0 };
	static const double col_freqs[4] = { 1209.0, 1336.0, 1477.0, 1633.0 };
	static const char map[4][4] = {
		{ '1', '2', '3', 'A' },
		{ '4', '5', '6', 'B' },
		{ '7', '8', '9', 'C' },
		{ '*', '0', '#', 'D' },
	};
	double coeffs[8];
	double s1[8] = { 0 }, s2[8] = { 0 };
	double total_e = 0.0;

	if (!samples || count < 80)
		return '\0';

	for (int i = 0; i < 4; i++) {
		coeffs[i] = 2.0 * cos(2.0 * 3.14159265358979323846 * row_freqs[i] / 8000.0);
		coeffs[i + 4] = 2.0 * cos(2.0 * 3.14159265358979323846 * col_freqs[i] / 8000.0);
	}

	for (size_t n = 0; n < count; n++) {
		double x = (double)samples[n] / 32768.0;
		total_e += x * x;
		for (int k = 0; k < 8; k++) {
			double s0 = x + coeffs[k] * s1[k] - s2[k];
			s2[k] = s1[k];
			s1[k] = s0;
		}
	}

	/* Minimum average RMS energy guard (~ -42 dBFS) */
	if (total_e < 1e-4 * (double)count)
		return '\0';

	double mag[8];
	for (int k = 0; k < 8; k++) {
		double p = s1[k] * s1[k] + s2[k] * s2[k] - coeffs[k] * s1[k] * s2[k];
		if (p < 0.0)
			p = 0.0;
		mag[k] = p;
	}

	int best_r = 0, best_c = 0;
	double max_r = -1.0, sec_r = 0.0;
	double max_c = -1.0, sec_c = 0.0;

	for (int i = 0; i < 4; i++) {
		if (mag[i] > max_r) {
			sec_r = max_r;
			max_r = mag[i];
			best_r = i;
		} else if (mag[i] > sec_r) {
			sec_r = mag[i];
		}
		if (mag[i + 4] > max_c) {
			sec_c = max_c;
			max_c = mag[i + 4];
			best_c = i;
		} else if (mag[i + 4] > sec_c) {
			sec_c = mag[i + 4];
		}
	}

	/* Reject non-DTMF signals: require both peaks dominant & within twist limits */
	double scale = (double)count * 0.5;
	double norm_r = max_r / scale;
	double norm_c = max_c / scale;
	if (norm_r + norm_c < 0.28 * total_e)
		return '\0';
	if (max_r < 2.8 * (sec_r + 1e-9) || max_c < 2.8 * (sec_c + 1e-9))
		return '\0';
	if (max_r > 8.0 * max_c || max_c > 8.0 * max_r)
		return '\0';

	return map[best_r][best_c];
}

char xc_dtmf_process_frame(dtmf_detector_t *det, const int16_t *samples, size_t count)
{
	char raw = decode_dtmf_raw(samples, count);

	if (raw == '\0') {
		det->hit_streak = 0;
		det->last_raw = '\0';
		if (det->latched_digit != '\0') {
			det->gap_streak++;
			if (det->gap_streak >= 2)
				det->latched_digit = '\0';
		}
		return '\0';
	}

	det->gap_streak = 0;
	if (raw == det->last_raw) {
		det->hit_streak++;
	} else {
		det->last_raw = raw;
		det->hit_streak = 1;
	}

	if (det->hit_streak >= 2 && det->latched_digit != raw) {
		det->latched_digit = raw;
		return raw;
	}
	return '\0';
}

/* ---- RFC 1321 MD5 ---- */

static inline uint32_t load_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void store_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
	p[2] = (uint8_t)((v >> 16) & 0xff);
	p[3] = (uint8_t)((v >> 24) & 0xff);
}

static inline uint32_t rotl32(uint32_t x, unsigned n)
{
	return (x << n) | (x >> (32 - n));
}

static void md5_transform(uint32_t state[4], const uint8_t block[64])
{
	static const uint32_t k[64] = {
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
		0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
		0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
		0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
		0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
		0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
		0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
		0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
	};
	static const unsigned r[64] = {
		7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
		5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20,
		4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
		6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
	};
	uint32_t m[16];
	for (int i = 0; i < 16; i++)
		m[i] = load_le32(block + i * 4);

	uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
	for (int i = 0; i < 64; i++) {
		uint32_t f, g;
		if (i < 16) {
			f = (b & c) | ((~b) & d);
			g = (uint32_t)i;
		} else if (i < 32) {
			f = (d & b) | ((~d) & c);
			g = (uint32_t)((5 * i + 1) & 15);
		} else if (i < 48) {
			f = b ^ c ^ d;
			g = (uint32_t)((3 * i + 5) & 15);
		} else {
			f = c ^ (b | (~d));
			g = (uint32_t)((7 * i) & 15);
		}
		uint32_t tmp = d;
		d = c;
		c = b;
		b = b + rotl32(a + f + k[i] + m[g], r[i]);
		a = tmp;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
}

void xc_md5_hex(const void *data, size_t len, char out[33])
{
	uint32_t state[4] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u };
	const uint8_t *bytes = (const uint8_t *)data;
	uint8_t buf[64];
	size_t full = len & ~63u;
	size_t rem = len - full;

	for (size_t off = 0; off < full; off += 64)
		md5_transform(state, bytes + off);

	memset(buf, 0, sizeof(buf));
	if (rem)
		memcpy(buf, bytes + full, rem);
	buf[rem] = 0x80;
	if (rem >= 56) {
		md5_transform(state, buf);
		memset(buf, 0, sizeof(buf));
	}
	uint64_t bitlen = (uint64_t)len * 8ULL;
	store_le32(buf + 56, (uint32_t)(bitlen & 0xffffffffu));
	store_le32(buf + 60, (uint32_t)(bitlen >> 32));
	md5_transform(state, buf);

	uint8_t digest[16];
	for (int i = 0; i < 4; i++)
		store_le32(digest + i * 4, state[i]);
	for (int i = 0; i < 16; i++)
		snprintf(out + i * 2, 3, "%02x", digest[i]);
	out[32] = '\0';
}

/* ---- RFC 2617 SIP Digest Auth ---- */

static int extract_param(const char *hdr, const char *key, char *out, size_t out_sz)
{
	size_t klen = strlen(key);
	const char *p = hdr;

	out[0] = '\0';
	while (*p) {
		while (*p && (*p == ' ' || *p == '\t' || *p == ','))
			p++;
		if (!*p)
			break;
		/* Skip leading auth scheme name like "Digest " */
		if (strncasecmp(p, "Digest", 6) == 0 && isspace((unsigned char)p[6])) {
			p += 6;
			continue;
		}
		if (strncasecmp(p, key, klen) == 0 && (p[klen] == '=' || p[klen] == ' ')) {
			const char *eq = strchr(p + klen, '=');
			if (!eq)
				break;
			const char *v = eq + 1;
			while (*v == ' ' || *v == '\t')
				v++;
			if (*v == '"') {
				v++;
				const char *end = strchr(v, '"');
				if (!end)
					return -1;
				size_t n = (size_t)(end - v);
				if (n >= out_sz)
					n = out_sz - 1;
				memcpy(out, v, n);
				out[n] = '\0';
				return 0;
			} else {
				size_t n = 0;
				while (v[n] && v[n] != ',' && !isspace((unsigned char)v[n]))
					n++;
				if (n >= out_sz)
					n = out_sz - 1;
				memcpy(out, v, n);
				out[n] = '\0';
				return 0;
			}
		}
		while (*p && *p != ',') {
			if (*p == '"') {
				p++;
				while (*p && *p != '"')
					p++;
			}
			if (*p)
				p++;
		}
	}
	return -1;
}

int xc_sip_build_digest_auth(const char *method,
			     const char *uri,
			     const char *username,
			     const char *password,
			     const char *challenge,
			     uint32_t nc,
			     const char *cnonce,
			     char *out,
			     size_t out_sz)
{
	char realm[128], nonce[192], qop[64], opaque[128];
	char buf[640], ha1[33], ha2[33], resp[33];

	if (!method || !uri || !username || !password || !challenge || !out || out_sz < 64)
		return -1;
	if (extract_param(challenge, "realm", realm, sizeof(realm)) < 0 ||
	    extract_param(challenge, "nonce", nonce, sizeof(nonce)) < 0)
		return -1;

	extract_param(challenge, "qop", qop, sizeof(qop));
	extract_param(challenge, "opaque", opaque, sizeof(opaque));

	snprintf(buf, sizeof(buf), "%s:%s:%s", username, realm, password);
	xc_md5_hex(buf, strlen(buf), ha1);

	snprintf(buf, sizeof(buf), "%s:%s", method, uri);
	xc_md5_hex(buf, strlen(buf), ha2);

	int has_auth_qop = (strstr(qop, "auth") != NULL);
	if (has_auth_qop && cnonce && cnonce[0]) {
		char nc_str[16];
		snprintf(nc_str, sizeof(nc_str), "%08x", nc ? nc : 1u);
		snprintf(buf, sizeof(buf), "%s:%s:%s:%s:auth:%s", ha1, nonce, nc_str, cnonce, ha2);
		xc_md5_hex(buf, strlen(buf), resp);
		snprintf(out, out_sz,
			 "Digest username=\"%s\", realm=\"%s\", nonce=\"%s\", uri=\"%s\", "
			 "algorithm=MD5, qop=auth, nc=%s, cnonce=\"%s\", response=\"%s\"%s%s%s",
			 username, realm, nonce, uri, nc_str, cnonce, resp,
			 opaque[0] ? ", opaque=\"" : "",
			 opaque[0] ? opaque : "",
			 opaque[0] ? "\"" : "");
	} else {
		snprintf(buf, sizeof(buf), "%s:%s:%s", ha1, nonce, ha2);
		xc_md5_hex(buf, strlen(buf), resp);
		snprintf(out, out_sz,
			 "Digest username=\"%s\", realm=\"%s\", nonce=\"%s\", uri=\"%s\", "
			 "algorithm=MD5, response=\"%s\"%s%s%s",
			 username, realm, nonce, uri, resp,
			 opaque[0] ? ", opaque=\"" : "",
			 opaque[0] ? opaque : "",
			 opaque[0] ? "\"" : "");
	}
	return 0;
}

/* ---- Type-I Caller ID Generators (8 kHz PCM) ---- */

static size_t cid_fsk_emit_bit(int bit, double *phase, int *bit_pos,
			       int16_t *out, size_t pos, size_t max_samples)
{
	/* 1200 baud at 8000 Hz => exact rational 20/3 samples per bit */
	const double two_pi = 6.28318530717958647692;
	const double freq = bit ? 1200.0 : 2200.0;
	const double step = two_pi * freq / 8000.0;
	const double amp = 4500.0; /* ~-14 dBm0 */
	/* Accumulate 1200 * n_samples modulo 8000 to maintain exact baud rate */
	int next_num = *bit_pos + 8000;
	int n_samples = next_num / 1200;
	*bit_pos = next_num % 1200;

	for (int i = 0; i < n_samples && pos < max_samples; i++) {
		out[pos++] = (int16_t)lround(sin(*phase) * amp);
		*phase += step;
		if (*phase >= two_pi)
			*phase -= two_pi;
	}
	return pos;
}

static size_t cid_fsk_emit_byte(uint8_t byte, double *phase, int *bit_pos,
				int16_t *out, size_t pos, size_t max_samples)
{
	/* 8N1: start(0), 8 LSB-first data bits, stop(1) */
	pos = cid_fsk_emit_bit(0, phase, bit_pos, out, pos, max_samples);
	for (int b = 0; b < 8; b++)
		pos = cid_fsk_emit_bit((byte >> b) & 1, phase, bit_pos, out, pos, max_samples);
	pos = cid_fsk_emit_bit(1, phase, bit_pos, out, pos, max_samples);
	return pos;
}

size_t xc_cid_generate_fsk(const char *number, const char *name,
			   int16_t *out, size_t max_samples)
{
	if (!out || max_samples == 0)
		return 0;

	uint8_t msg[80];
	size_t mlen = 0;
	uint8_t body[72];
	size_t blen = 0;

	/* Param 0x01: Date & Time (MMDDHHMM) */
	time_t now = time(NULL);
	struct tm tm_buf;
	struct tm *tm = localtime_r(&now, &tm_buf);
	char dt[9] = "01010000";
	if (tm)
		snprintf(dt, sizeof(dt), "%02u%02u%02u%02u",
			 (unsigned)((tm->tm_mon + 1) % 100),
			 (unsigned)(tm->tm_mday % 100),
			 (unsigned)(tm->tm_hour % 100),
			 (unsigned)(tm->tm_min % 100));
	body[blen++] = 0x01;
	body[blen++] = 8;
	memcpy(body + blen, dt, 8);
	blen += 8;

	/* Param 0x02: Calling Line Number (digits/+/up to 15 chars) or 0x04 'O' */
	char clean_num[16];
	size_t nlen = 0;
	if (number) {
		for (size_t i = 0; number[i] && nlen < 15; i++) {
			unsigned char ch = (unsigned char)number[i];
			if (isdigit(ch) || ch == '+' || ch == '*' || ch == '#')
				clean_num[nlen++] = (char)ch;
		}
	}
	if (nlen > 0) {
		body[blen++] = 0x02;
		body[blen++] = (uint8_t)nlen;
		memcpy(body + blen, clean_num, nlen);
		blen += nlen;
	} else {
		body[blen++] = 0x04;
		body[blen++] = 1;
		body[blen++] = 'O';
	}

	/* Param 0x07: Calling Name (optional, printable ASCII, up to 15 chars) */
	char clean_name[16];
	size_t namelen = 0;
	if (name) {
		for (size_t i = 0; name[i] && namelen < 15; i++) {
			unsigned char ch = (unsigned char)name[i];
			if (ch >= 0x20 && ch <= 0x7e && ch != '"')
				clean_name[namelen++] = (char)ch;
		}
	}
	if (namelen > 0 && blen + 2 + namelen <= sizeof(body)) {
		body[blen++] = 0x07;
		body[blen++] = (uint8_t)namelen;
		memcpy(body + blen, clean_name, namelen);
		blen += namelen;
	}

	/* MDMF frame: 0x80 (SDMF/MDMF Call Setup), length, body, 2's complement checksum */
	msg[mlen++] = 0x80;
	msg[mlen++] = (uint8_t)blen;
	memcpy(msg + mlen, body, blen);
	mlen += blen;

	uint32_t sum = 0;
	for (size_t i = 0; i < mlen; i++)
		sum += msg[i];
	msg[mlen++] = (uint8_t)((0u - sum) & 0xffu);

	double phase = 0.0;
	int bit_pos = 0;
	size_t pos = 0;

	/* Channel seizure: 300 alternating 0/1 bits */
	for (int i = 0; i < 300; i++)
		pos = cid_fsk_emit_bit(i & 1, &phase, &bit_pos, out, pos, max_samples);
	/* Mark signal: 180 bits of '1' (150 ms) */
	for (int i = 0; i < 180; i++)
		pos = cid_fsk_emit_bit(1, &phase, &bit_pos, out, pos, max_samples);
	/* Payload bytes framed 8N1 */
	for (size_t i = 0; i < mlen; i++)
		pos = cid_fsk_emit_byte(msg[i], &phase, &bit_pos, out, pos, max_samples);
	/* Trailing mark bits */
	for (int i = 0; i < 10; i++)
		pos = cid_fsk_emit_bit(1, &phase, &bit_pos, out, pos, max_samples);

	return pos;
}

static int dtmf_freqs_for_char(char ch, double *f_low, double *f_high)
{
	switch (toupper((unsigned char)ch)) {
	case '1': *f_low = 697; *f_high = 1209; return 0;
	case '2': *f_low = 697; *f_high = 1336; return 0;
	case '3': *f_low = 697; *f_high = 1477; return 0;
	case 'A': *f_low = 697; *f_high = 1633; return 0;
	case '4': *f_low = 770; *f_high = 1209; return 0;
	case '5': *f_low = 770; *f_high = 1336; return 0;
	case '6': *f_low = 770; *f_high = 1477; return 0;
	case 'B': *f_low = 770; *f_high = 1633; return 0;
	case '7': *f_low = 852; *f_high = 1209; return 0;
	case '8': *f_low = 852; *f_high = 1336; return 0;
	case '9': *f_low = 852; *f_high = 1477; return 0;
	case 'C': *f_low = 852; *f_high = 1633; return 0;
	case '*': *f_low = 941; *f_high = 1209; return 0;
	case '0': *f_low = 941; *f_high = 1336; return 0;
	case '#': *f_low = 941; *f_high = 1477; return 0;
	case 'D': *f_low = 941; *f_high = 1633; return 0;
	default: return -1;
	}
}

size_t xc_cid_generate_dtmf(const char *number, int16_t *out, size_t max_samples)
{
	if (!out || max_samples == 0)
		return 0;

	char seq[20];
	size_t slen = 0;
	seq[slen++] = 'D';
	if (number) {
		for (size_t i = 0; number[i] && slen < 16; i++) {
			unsigned char ch = (unsigned char)number[i];
			if (isdigit(ch) || ch == '*' || ch == '#')
				seq[slen++] = (char)ch;
		}
	}
	if (slen == 1)
		return 0;
	seq[slen++] = 'C';

	const double two_pi = 6.28318530717958647692;
	const size_t tone_samples = 560; /* 70 ms @ 8 kHz */
	const size_t gap_samples = 560;  /* 70 ms @ 8 kHz */
	const double amp = 4000.0;       /* ~-12 dBm0 combined */
	size_t pos = 0;

	for (size_t s = 0; s < slen && pos < max_samples; s++) {
		double fl = 0, fh = 0;
		if (dtmf_freqs_for_char(seq[s], &fl, &fh) != 0)
			continue;
		for (size_t i = 0; i < tone_samples && pos < max_samples; i++) {
			double t = (double)i / 8000.0;
			double v = (sin(two_pi * fl * t) + sin(two_pi * fh * t)) * amp;
			out[pos++] = (int16_t)lround(v);
		}
		for (size_t i = 0; i < gap_samples && pos < max_samples; i++)
			out[pos++] = 0;
	}
	return pos;
}
