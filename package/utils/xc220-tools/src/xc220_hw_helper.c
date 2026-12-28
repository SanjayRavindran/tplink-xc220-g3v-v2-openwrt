#include <arpa/inet.h>
#include <linux/rtnetlink.h>
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <fcntl.h>
#include <linux/if_alg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef AF_ALG
#define AF_ALG 38
#endif

#define MISC_SIZE       0x0c0000
#define OFF_SN          0x0b000
#define OFF_MAC         0x0f100
#define OFF_OEMID       0x0f110
#define OFF_ZONE        0x0f140
#define OFF_HWID        0x0f500
#define OFF_BOB         0x10000
#define OFF_MT7592      0x60000
#define OFF_MT7663      0x70000

static void extract_printable(const uint8_t *buf, size_t max_len, char *out, size_t out_sz)
{
	size_t j = 0;
	for (size_t i = 0; i < max_len && j + 1 < out_sz; i++) {
		uint8_t c = buf[i];
		if (c == 0x00 || c == 0xff)
			break;
		if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\')
			out[j++] = (char)c;
		else
			break;
	}
	out[j] = '\0';
}

static void hex_bytes(const uint8_t *buf, size_t n, char *out, size_t out_sz)
{
	size_t j = 0;
	for (size_t i = 0; i < n && j + 3 <= out_sz; i++) {
		snprintf(out + j, 3, "%02x", buf[i]);
		j += 2;
	}
	out[j] = '\0';
}

int xc_parse_misc_buffer(const uint8_t *buf, size_t len, const char *bob_file_path, FILE *out)
{
	if (!buf || len < OFF_MT7663 + 1024)
		return -1;

	char sn[64], zone[64], mac[24], oemid[36], hwid[36];
	extract_printable(buf + OFF_SN, 32, sn, sizeof(sn));
	extract_printable(buf + OFF_ZONE, 32, zone, sizeof(zone));
	snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x",
		 buf[OFF_MAC], buf[OFF_MAC + 1], buf[OFF_MAC + 2],
		 buf[OFF_MAC + 3], buf[OFF_MAC + 4], buf[OFF_MAC + 5]);
	hex_bytes(buf + OFF_OEMID, 16, oemid, sizeof(oemid));
	hex_bytes(buf + OFF_HWID, 16, hwid, sizeof(hwid));

	int mac_valid = !(buf[OFF_MAC] == 0xff && buf[OFF_MAC + 1] == 0xff) &&
			((buf[OFF_MAC] & 0x01) == 0);
	uint32_t bob_le = (uint32_t)buf[OFF_BOB + 0x94] |
			  ((uint32_t)buf[OFF_BOB + 0x95] << 8) |
			  ((uint32_t)buf[OFF_BOB + 0x96] << 16) |
			  ((uint32_t)buf[OFF_BOB + 0x97] << 24);
	uint32_t bob_be = ((uint32_t)buf[OFF_BOB + 0x94] << 24) |
			  ((uint32_t)buf[OFF_BOB + 0x95] << 16) |
			  ((uint32_t)buf[OFF_BOB + 0x96] << 8) |
			  (uint32_t)buf[OFF_BOB + 0x97];
	int bob_le_ok = ((bob_le & 0x00ffff00u) == 0x00050700u && (bob_le & 0xffu) == 0x01u);
	int bob_be_ok = ((bob_be & 0x00ffff00u) == 0x00050700u && (bob_be & 0xffu) == 0x01u);
	int bob_magic_ok = (bob_le_ok != bob_be_ok);
	uint32_t bob_norm_magic = bob_le_ok ? bob_le : bob_be;
	int mt7592_ok = (buf[OFF_MT7592] == 0x92 && buf[OFF_MT7592 + 1] == 0x75);
	int mt7663_ok = (buf[OFF_MT7663] == 0x63 && buf[OFF_MT7663 + 1] == 0x76);

	int bob_match_fallback = 0;
	if (bob_file_path && bob_file_path[0]) {
		int fd = open(bob_file_path, O_RDONLY);
		if (fd >= 0) {
			uint8_t fb[256];
			ssize_t rn = read(fd, fb, sizeof(fb));
			close(fd);
			if (rn > 0 && (size_t)rn <= len - OFF_BOB)
				bob_match_fallback = (memcmp(buf + OFF_BOB, fb, (size_t)rn) == 0);
		}
	}

	fprintf(out,
		"{\"sn\":\"%s\",\"mac\":\"%s\",\"mac_valid\":%s,\"zone\":\"%s\","
		"\"oemid\":\"%s\",\"hwid\":\"%s\","
		"\"en7571_bob_magic\":\"0x%08x\",\"en7571_bob_valid\":%s,"
		"\"en7571_bob_matches_fallback\":%s,"
		"\"mt7592_eeprom_magic\":\"%02x%02x\",\"mt7592_eeprom_valid\":%s,"
		"\"mt7663_eeprom_magic\":\"%02x%02x\",\"mt7663_eeprom_valid\":%s}\n",
		sn, mac, mac_valid ? "true" : "false", zone, oemid, hwid,
		bob_norm_magic,
		bob_magic_ok ? "true" : "false",
		bob_match_fallback ? "true" : "false",
		buf[OFF_MT7592], buf[OFF_MT7592 + 1], mt7592_ok ? "true" : "false",
		buf[OFF_MT7663], buf[OFF_MT7663 + 1], mt7663_ok ? "true" : "false");
	return 0;
}

#ifndef XC220_UNIT_TEST
static int find_misc_mtd(char *dev_out, size_t sz)
{
	FILE *fp = fopen("/proc/mtd", "r");
	if (!fp)
		return -1;
	char line[256];
	while (fgets(line, sizeof(line), fp)) {
		if (strstr(line, "\"misc\"")) {
			char mtd[32];
			if (sscanf(line, "%31[^:]:", mtd) == 1) {
				snprintf(dev_out, sz, "/dev/%s", mtd);
				fclose(fp);
				return 0;
			}
		}
	}
	fclose(fp);
	return -1;
}

static double elapsed_sec(const struct timespec *a, const struct timespec *b)
{
	return (double)(b->tv_sec - a->tv_sec) + (double)(b->tv_nsec - a->tv_nsec) / 1e9;
}

#ifndef ALG_SET_AEAD_ASSOCLEN
#define ALG_SET_AEAD_ASSOCLEN 4
#endif
#ifndef ALG_SET_AEAD_AUTHSIZE
#define ALG_SET_AEAD_AUTHSIZE 5
#endif
#ifndef CRYPTO_AUTHENC_KEYA_PARAM
#define CRYPTO_AUTHENC_KEYA_PARAM 1
#endif

struct xc_authenc_param {
	uint32_t enckeylen; /* big-endian */
};

static int alg_bench_aead_authenc(size_t total_bytes, int *verified_out, double *mbps_out,
				  char *alg_out, size_t asz)
{
	const size_t assoclen = 16;
	const size_t authsize = 32;
	const size_t ptlen = 4096;
	const size_t hmac_klen = 32;
	const size_t aes_klen = 16;

	int tfm = socket(AF_ALG, SOCK_SEQPACKET, 0);
	if (tfm < 0)
		return -1;

	struct sockaddr_alg sa;
	memset(&sa, 0, sizeof(sa));
	sa.salg_family = AF_ALG;
	snprintf((char *)sa.salg_type, sizeof(sa.salg_type), "aead");
	snprintf((char *)sa.salg_name, sizeof(sa.salg_name), "authenc(hmac(sha256),cbc(aes))");
	if (bind(tfm, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(tfm);
		return -1;
	}

	/* Build rtattr-encoded authenc key: param(enckeylen BE32) + hmac_key + aes_key */
	uint8_t keybuf[RTA_SPACE(sizeof(struct xc_authenc_param)) + 32 + 16];
	memset(keybuf, 0, sizeof(keybuf));
	struct rtattr *rta = (struct rtattr *)keybuf;
	rta->rta_type = CRYPTO_AUTHENC_KEYA_PARAM;
	rta->rta_len = RTA_LENGTH(sizeof(struct xc_authenc_param));
	struct xc_authenc_param *param = (struct xc_authenc_param *)RTA_DATA(rta);
	param->enckeylen = htonl((uint32_t)aes_klen);
	uint8_t *kp = keybuf + RTA_SPACE(sizeof(struct xc_authenc_param));
	for (size_t i = 0; i < hmac_klen; i++) kp[i] = (uint8_t)(0xa0u + i);
	for (size_t i = 0; i < aes_klen; i++) kp[hmac_klen + i] = (uint8_t)(0x2bu + i);

	if (setsockopt(tfm, SOL_ALG, ALG_SET_KEY, keybuf, (socklen_t)sizeof(keybuf)) < 0 ||
	    setsockopt(tfm, SOL_ALG, ALG_SET_AEAD_AUTHSIZE, NULL, (socklen_t)authsize) < 0) {
		close(tfm);
		return -1;
	}

	int op_enc = accept(tfm, NULL, 0);
	int op_dec = accept(tfm, NULL, 0);
	if (op_enc < 0 || op_dec < 0) {
		if (op_enc >= 0) close(op_enc);
		if (op_dec >= 0) close(op_dec);
		close(tfm);
		return -1;
	}

	size_t enc_in_len = assoclen + ptlen;
	size_t enc_out_len = assoclen + ptlen + authsize;
	uint8_t *in_buf = malloc(enc_in_len);
	uint8_t *ct_buf = malloc(enc_out_len);
	uint8_t *rt_buf = malloc(enc_in_len);
	if (!in_buf || !ct_buf || !rt_buf) {
		free(in_buf); free(ct_buf); free(rt_buf);
		close(op_enc); close(op_dec); close(tfm);
		return -1;
	}
	for (size_t i = 0; i < assoclen; i++) in_buf[i] = (uint8_t)(0x41u + i);
	for (size_t i = 0; i < ptlen; i++) in_buf[assoclen + i] = (uint8_t)(i * 7u + 3u);

	struct iovec iov;
	uint8_t cbuf[CMSG_SPACE(4) + CMSG_SPACE(20) + CMSG_SPACE(4)];
	struct msghdr msg;
	struct cmsghdr *cmsg;
	struct af_alg_iv *iv;

	for (int mode = 0; mode < 2; mode++) {
		int fd = (mode == 0) ? op_enc : op_dec;
		memset(&msg, 0, sizeof(msg));
		memset(cbuf, 0, sizeof(cbuf));
		iov.iov_base = (mode == 0) ? in_buf : ct_buf;
		iov.iov_len = (mode == 0) ? enc_in_len : enc_out_len;
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = cbuf;
		msg.msg_controllen = sizeof(cbuf);

		cmsg = CMSG_FIRSTHDR(&msg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_OP;
		cmsg->cmsg_len = CMSG_LEN(4);
		uint32_t opval = (mode == 0) ? ALG_OP_ENCRYPT : ALG_OP_DECRYPT;
		memcpy(CMSG_DATA(cmsg), &opval, 4);

		cmsg = CMSG_NXTHDR(&msg, cmsg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_IV;
		cmsg->cmsg_len = CMSG_LEN(20);
		iv = (struct af_alg_iv *)CMSG_DATA(cmsg);
		iv->ivlen = 16;
		memset(iv->iv, 0x5a, 16);

		cmsg = CMSG_NXTHDR(&msg, cmsg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_AEAD_ASSOCLEN;
		cmsg->cmsg_len = CMSG_LEN(4);
		uint32_t al = (uint32_t)assoclen;
		memcpy(CMSG_DATA(cmsg), &al, 4);

		ssize_t exp_in = (ssize_t)iov.iov_len;
		ssize_t exp_out = (mode == 0) ? (ssize_t)enc_out_len : (ssize_t)enc_in_len;
		uint8_t *dst = (mode == 0) ? ct_buf : rt_buf;
		if (sendmsg(fd, &msg, 0) != exp_in || read(fd, dst, (size_t)exp_out) != exp_out) {
			free(in_buf); free(ct_buf); free(rt_buf);
			close(op_enc); close(op_dec); close(tfm);
			return -1;
		}
	}
	*verified_out = (memcmp(in_buf + assoclen, rt_buf + assoclen, ptlen) == 0 &&
			 memcmp(in_buf + assoclen, ct_buf + assoclen, ptlen) != 0);

	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	size_t done = 0;
	while (done < total_bytes) {
		memset(&msg, 0, sizeof(msg));
		memset(cbuf, 0, sizeof(cbuf));
		iov.iov_base = in_buf;
		iov.iov_len = enc_in_len;
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = cbuf;
		msg.msg_controllen = sizeof(cbuf);

		cmsg = CMSG_FIRSTHDR(&msg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_OP;
		cmsg->cmsg_len = CMSG_LEN(4);
		uint32_t opval = ALG_OP_ENCRYPT;
		memcpy(CMSG_DATA(cmsg), &opval, 4);

		cmsg = CMSG_NXTHDR(&msg, cmsg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_IV;
		cmsg->cmsg_len = CMSG_LEN(20);
		iv = (struct af_alg_iv *)CMSG_DATA(cmsg);
		iv->ivlen = 16;
		memset(iv->iv, 0x11, 16);

		cmsg = CMSG_NXTHDR(&msg, cmsg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_AEAD_ASSOCLEN;
		cmsg->cmsg_len = CMSG_LEN(4);
		uint32_t al = (uint32_t)assoclen;
		memcpy(CMSG_DATA(cmsg), &al, 4);

		if (sendmsg(op_enc, &msg, 0) != (ssize_t)enc_in_len ||
		    read(op_enc, ct_buf, enc_out_len) != (ssize_t)enc_out_len)
			break;
		done += ptlen;
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double dt = elapsed_sec(&t0, &t1);
	if (dt > 0.0 && done > 0)
		*mbps_out = ((double)done / (1024.0 * 1024.0)) / dt;

	snprintf(alg_out, asz, "authenc(hmac(sha256),cbc(aes))");
	free(in_buf); free(ct_buf); free(rt_buf);
	close(op_enc); close(op_dec); close(tfm);
	return 0;
}

static int alg_bench_skcipher(size_t total_bytes, int *verified_out, double *mbps_out, char *driver_out, size_t dsz)
{
	*verified_out = 0;
	*mbps_out = 0.0;
	snprintf(driver_out, dsz, "unavailable");

	FILE *fp = fopen("/proc/crypto", "r");
	if (fp) {
		char line[256];
		while (fgets(line, sizeof(line), fp)) {
			if (strstr(line, "eip93")) {
				snprintf(driver_out, dsz, "safexcel-eip93");
				break;
			}
		}
		fclose(fp);
	}

	int tfm = socket(AF_ALG, SOCK_SEQPACKET, 0);
	if (tfm < 0)
		return -1;

	struct sockaddr_alg sa;
	memset(&sa, 0, sizeof(sa));
	sa.salg_family = AF_ALG;
	snprintf((char *)sa.salg_type, sizeof(sa.salg_type), "skcipher");
	snprintf((char *)sa.salg_name, sizeof(sa.salg_name), "cbc(aes)");
	if (bind(tfm, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(tfm);
		return -1;
	}

	static const uint8_t key[16] = {
		0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
		0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c
	};
	if (setsockopt(tfm, SOL_ALG, ALG_SET_KEY, key, sizeof(key)) < 0) {
		close(tfm);
		return -1;
	}

	int op_enc = accept(tfm, NULL, 0);
	int op_dec = accept(tfm, NULL, 0);
	if (op_enc < 0 || op_dec < 0) {
		if (op_enc >= 0) close(op_enc);
		if (op_dec >= 0) close(op_dec);
		close(tfm);
		return -1;
	}

	const size_t chunk = 4096;
	uint8_t *pt = malloc(chunk);
	uint8_t *ct = malloc(chunk);
	uint8_t *rt = malloc(chunk);
	if (!pt || !ct || !rt) {
		free(pt); free(ct); free(rt);
		close(op_enc); close(op_dec); close(tfm);
		return -1;
	}
	for (size_t i = 0; i < chunk; i++)
		pt[i] = (uint8_t)(i * 7u + 3u);

	struct iovec iov;
	uint8_t cbuf[CMSG_SPACE(4) + CMSG_SPACE(20)];
	struct msghdr msg;
	struct cmsghdr *cmsg;
	struct af_alg_iv *iv;

	/* Single-chunk encrypt + decrypt verification */
	for (int mode = 0; mode < 2; mode++) {
		int fd = (mode == 0) ? op_enc : op_dec;
		memset(&msg, 0, sizeof(msg));
		memset(cbuf, 0, sizeof(cbuf));
		iov.iov_base = (mode == 0) ? pt : ct;
		iov.iov_len = chunk;
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = cbuf;
		msg.msg_controllen = sizeof(cbuf);

		cmsg = CMSG_FIRSTHDR(&msg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_OP;
		cmsg->cmsg_len = CMSG_LEN(4);
		uint32_t opval = (mode == 0) ? ALG_OP_ENCRYPT : ALG_OP_DECRYPT;
		memcpy(CMSG_DATA(cmsg), &opval, 4);

		cmsg = CMSG_NXTHDR(&msg, cmsg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_IV;
		cmsg->cmsg_len = CMSG_LEN(20);
		iv = (struct af_alg_iv *)CMSG_DATA(cmsg);
		iv->ivlen = 16;
		memset(iv->iv, 0x5a, 16);

		if (sendmsg(fd, &msg, 0) != (ssize_t)chunk ||
		    read(fd, (mode == 0) ? ct : rt, chunk) != (ssize_t)chunk) {
			free(pt); free(ct); free(rt);
			close(op_enc); close(op_dec); close(tfm);
			return -1;
		}
	}
	*verified_out = (memcmp(pt, rt, chunk) == 0 && memcmp(pt, ct, chunk) != 0);

	/* Throughput loop */
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	size_t done = 0;
	while (done < total_bytes) {
		memset(&msg, 0, sizeof(msg));
		memset(cbuf, 0, sizeof(cbuf));
		iov.iov_base = pt;
		iov.iov_len = chunk;
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = cbuf;
		msg.msg_controllen = sizeof(cbuf);
		cmsg = CMSG_FIRSTHDR(&msg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_OP;
		cmsg->cmsg_len = CMSG_LEN(4);
		uint32_t opval = ALG_OP_ENCRYPT;
		memcpy(CMSG_DATA(cmsg), &opval, 4);
		cmsg = CMSG_NXTHDR(&msg, cmsg);
		cmsg->cmsg_level = SOL_ALG;
		cmsg->cmsg_type = ALG_SET_IV;
		cmsg->cmsg_len = CMSG_LEN(20);
		iv = (struct af_alg_iv *)CMSG_DATA(cmsg);
		iv->ivlen = 16;
		memset(iv->iv, 0x11, 16);
		if (sendmsg(op_enc, &msg, 0) != (ssize_t)chunk ||
		    read(op_enc, ct, chunk) != (ssize_t)chunk)
			break;
		done += chunk;
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double dt = elapsed_sec(&t0, &t1);
	if (dt > 0.0 && done > 0)
		*mbps_out = ((double)done / (1024.0 * 1024.0)) / dt;

	free(pt); free(ct); free(rt);
	close(op_enc);
	close(op_dec);
	close(tfm);
	return 0;
}


static int alg_bench_ahash_sha256(size_t total_bytes, int *verified_out, double *mbps_out)
{
	const size_t chunk = 4096;
	int tfm = socket(AF_ALG, SOCK_SEQPACKET, 0);
	if (tfm < 0)
		return -1;
	struct sockaddr_alg sa;
	memset(&sa, 0, sizeof(sa));
	sa.salg_family = AF_ALG;
	snprintf((char *)sa.salg_type, sizeof(sa.salg_type), "hash");
	snprintf((char *)sa.salg_name, sizeof(sa.salg_name), "sha256");
	if (bind(tfm, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(tfm);
		return -1;
	}
	int op = accept(tfm, NULL, 0);
	if (op < 0) {
		close(tfm);
		return -1;
	}
	/* NIST SHA-256("abc") known-answer self-test */
	static const uint8_t abc_exp[32] = {
		0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
		0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
	};
	uint8_t digest[32] = {0};
	if (send(op, "abc", 3, 0) != 3 || read(op, digest, 32) != 32) {
		close(op); close(tfm);
		return -1;
	}
	*verified_out = (memcmp(digest, abc_exp, 32) == 0);
	close(op);

	uint8_t *buf = malloc(chunk);
	if (!buf) { close(tfm); return -1; }
	memset(buf, 0x3c, chunk);
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	size_t done = 0;
	while (done < total_bytes) {
		op = accept(tfm, NULL, 0);
		if (op < 0) break;
		if (send(op, buf, chunk, 0) != (ssize_t)chunk || read(op, digest, 32) != 32) {
			close(op);
			break;
		}
		close(op);
		done += chunk;
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double dt = elapsed_sec(&t0, &t1);
	if (dt > 0.0 && done > 0)
		*mbps_out = ((double)done / (1024.0 * 1024.0)) / dt;
	free(buf);
	close(tfm);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "Usage: xc220-hw-helper <misc-info|crypto-bench> [args]\n");
		return 1;
	}

	if (!strcmp(argv[1], "misc-info")) {
		char mtd_dev[64] = "";
		const char *bob_file = "/lib/firmware/airoha/en7571-xc220-g3v-bob.bin";
		for (int i = 2; i < argc; i++) {
			if (!strcmp(argv[i], "--mtd") && i + 1 < argc)
				snprintf(mtd_dev, sizeof(mtd_dev), "%s", argv[++i]);
			else if (!strcmp(argv[i], "--bob-file") && i + 1 < argc)
				bob_file = argv[++i];
		}
		if (!mtd_dev[0] && find_misc_mtd(mtd_dev, sizeof(mtd_dev)) < 0) {
			fprintf(stderr, "xc220-hw-helper: could not locate misc mtd partition\n");
			return 1;
		}
		int fd = open(mtd_dev, O_RDONLY);
		if (fd < 0) {
			perror(mtd_dev);
			return 1;
		}
		uint8_t *buf = malloc(MISC_SIZE);
		if (!buf) {
			close(fd);
			return 1;
		}
		size_t got = 0;
		while (got < MISC_SIZE) {
			ssize_t n = read(fd, buf + got, MISC_SIZE - got);
			if (n <= 0)
				break;
			got += (size_t)n;
		}
		close(fd);
		int rc = xc_parse_misc_buffer(buf, got, bob_file, stdout);
		free(buf);
		return rc < 0 ? 1 : 0;
	}

	if (!strcmp(argv[1], "crypto-bench")) {
		size_t bytes = 1024 * 1024;
		for (int i = 2; i < argc; i++) {
			if (!strcmp(argv[i], "--bytes") && i + 1 < argc)
				bytes = (size_t)strtoull(argv[++i], NULL, 10);
		}
		int sk_ver = 0, hash_ver = 0, aead_ver = 0;
		double sk_mbps = 0.0, hash_mbps = 0.0, aead_mbps = 0.0;
		char drv[64] = "unknown", aead_alg[64] = "authenc(hmac(sha256),cbc(aes))";
		int rc_sk = alg_bench_skcipher(bytes, &sk_ver, &sk_mbps, drv, sizeof(drv));
		int rc_hash = alg_bench_ahash_sha256(bytes, &hash_ver, &hash_mbps);
		int rc_aead = alg_bench_aead_authenc(bytes, &aead_ver, &aead_mbps, aead_alg, sizeof(aead_alg));
		int ok = (rc_sk == 0 || rc_hash == 0 || rc_aead == 0);
		int prim_ver = (rc_sk == 0) ? sk_ver : aead_ver;
		double prim_mbps = (rc_sk == 0) ? sk_mbps : aead_mbps;
		const char *prim_alg = (rc_sk == 0) ? "cbc(aes)" : aead_alg;
		printf("{\"af_alg\":%s,\"driver\":\"%s\",\"alg\":\"%s\","
		       "\"aes_cbc_verified\":%s,\"aes_cbc_mbps\":%.2f,"
		       "\"skcipher_ok\":%s,\"skcipher_verified\":%s,\"skcipher_mbps\":%.2f,"
		       "\"sha256_ok\":%s,\"sha256_verified\":%s,\"sha256_mbps\":%.2f,"
		       "\"aead_ok\":%s,\"aead_verified\":%s,\"aead_mbps\":%.2f,"
		       "\"bytes\":%zu}\n",
		       ok ? "true" : "false", drv, prim_alg,
		       prim_ver ? "true" : "false", prim_mbps,
		       rc_sk == 0 ? "true" : "false", sk_ver ? "true" : "false", sk_mbps,
		       rc_hash == 0 ? "true" : "false", hash_ver ? "true" : "false", hash_mbps,
		       rc_aead == 0 ? "true" : "false", aead_ver ? "true" : "false", aead_mbps,
		       bytes);
		return ok ? 0 : 1;
	}

	return 1;
}
#endif /* XC220_UNIT_TEST */
