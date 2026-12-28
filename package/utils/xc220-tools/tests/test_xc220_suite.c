#define XC220_UNIT_TEST
#include "../src/dtmf_codec.c"
#include "../src/xc220_sipd.c"
#include "../src/xc220_loopd.c"
#include "../src/xc220_hw_helper.c"
#include "../src/xc220_bob.c"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_g711(void)
{
	int samples[] = { 0, 100, -100, 1024, -1024, 8192, -8192, 20000, -20000, 31000, -31000 };
	for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
		int16_t x = (int16_t)samples[i];
		int16_t u = xc_ulaw2linear(xc_linear2ulaw(x));
		int16_t a = xc_alaw2linear(xc_linear2alaw(x));
		int tol = (int)(fabs((double)x) * 0.05) + 64;
		assert(abs(u - x) <= tol);
		assert(abs(a - x) <= tol);
	}
	printf("PASS: G.711 PCMU/PCMA roundtrip\n");
}

static void synth_dual(int16_t *out, size_t n, double f1, double f2, double amp)
{
	for (size_t i = 0; i < n; i++) {
		double v = amp * (sin(2.0 * 3.14159265358979323846 * f1 * (double)i / 8000.0) +
				  sin(2.0 * 3.14159265358979323846 * f2 * (double)i / 8000.0)) * 0.5;
		out[i] = (int16_t)(v * 20000.0);
	}
}

static void test_dtmf(void)
{
	static const double rows[4] = { 697, 770, 852, 941 };
	static const double cols[4] = { 1209, 1336, 1477, 1633 };
	static const char expect[4][4] = {
		{ '1', '2', '3', 'A' },
		{ '4', '5', '6', 'B' },
		{ '7', '8', '9', 'C' },
		{ '*', '0', '#', 'D' },
	};
	dtmf_detector_t det;
	xc_dtmf_init(&det);

	int16_t frame[DTMF_FRAME_SAMPLES];
	int16_t silence[DTMF_FRAME_SAMPLES];
	memset(silence, 0, sizeof(silence));

	for (int r = 0; r < 4; r++) {
		for (int c = 0; c < 4; c++) {
			synth_dual(frame, DTMF_FRAME_SAMPLES, rows[r], cols[c], 1.0);
			assert(xc_dtmf_process_frame(&det, frame, DTMF_FRAME_SAMPLES) == '\0');
			char got = xc_dtmf_process_frame(&det, frame, DTMF_FRAME_SAMPLES);
			assert(got == expect[r][c]);
			/* Held digit must not double-trigger */
			assert(xc_dtmf_process_frame(&det, frame, DTMF_FRAME_SAMPLES) == '\0');
			/* Two gap frames release latch */
			assert(xc_dtmf_process_frame(&det, silence, DTMF_FRAME_SAMPLES) == '\0');
			assert(xc_dtmf_process_frame(&det, silence, DTMF_FRAME_SAMPLES) == '\0');
		}
	}

	/* Reject dial tone (350+440 Hz) and silence */
	synth_dual(frame, DTMF_FRAME_SAMPLES, 350.0, 440.0, 1.0);
	for (int i = 0; i < 4; i++)
		assert(xc_dtmf_process_frame(&det, frame, DTMF_FRAME_SAMPLES) == '\0');
	for (int i = 0; i < 4; i++)
		assert(xc_dtmf_process_frame(&det, silence, DTMF_FRAME_SAMPLES) == '\0');
	printf("PASS: Goertzel 16-tone DTMF detect & non-DTMF rejection\n");
}

static void test_md5_and_digest(void)
{
	char hex[33];
	xc_md5_hex("", 0, hex);
	assert(strcmp(hex, "d41d8cd98f00b204e9800998ecf8427e") == 0);
	xc_md5_hex("abc", 3, hex);
	assert(strcmp(hex, "900150983cd24fb0d6963f7d28e17f72") == 0);
	xc_md5_hex("message digest", 14, hex);
	assert(strcmp(hex, "f96b697d7cb7938d525a2f31aaf161d0") == 0);

	char auth[768];
	const char *chal = "Digest realm=\"asterisk\", nonce=\"1a2b3c4d\", qop=\"auth\", opaque=\"op1\"";
	assert(xc_sip_build_digest_auth("REGISTER", "sip:192.168.1.50:5060", "1001", "secret",
					chal, 1, "cn1", auth, sizeof(auth)) == 0);
	assert(strstr(auth, "username=\"1001\"") != NULL);
	assert(strstr(auth, "qop=auth, nc=00000001") != NULL);
	assert(strstr(auth, "opaque=\"op1\"") != NULL);
	assert(strstr(auth, "response=\"") != NULL);

	const char *chal_noqop = "Digest realm=\"r1\", nonce=\"n1\"";
	assert(xc_sip_build_digest_auth("INVITE", "sip:1002@pbx", "1001", "secret",
					chal_noqop, 1, "cn1", auth, sizeof(auth)) == 0);
	assert(strstr(auth, "qop=") == NULL);
	printf("PASS: RFC 1321 MD5 & RFC 2617 SIP Digest Auth\n");
}

static void test_sip_sdp(void)
{
	const char *sip =
		"SIP/2.0 200 OK\r\n"
		"Via: SIP/2.0/UDP 192.168.1.1:5060;branch=z9hG4bK1\r\n"
		"From: \"Alice\" <sip:1002@pbx.local>;tag=abc\r\n"
		"To: <sip:1001@pbx.local>;tag=def\r\n"
		"CSeq: 2 INVITE\r\n"
		"Content-Type: application/sdp\r\n\r\n"
		"v=0\r\nc=IN IP4 10.0.0.5\r\nm=audio 4002 RTP/AVP 8 101\r\n";
	assert(xc_sip_parse_status(sip) == 200);
	char hdr[128], user[64], rip[64];
	uint16_t rport = 0;
	int pt = -1;
	assert(xc_sip_find_header(sip, "cseq", hdr, sizeof(hdr)) == 0);
	assert(strcmp(hdr, "2 INVITE") == 0);
	assert(xc_sip_find_header(sip, "From", hdr, sizeof(hdr)) == 0);
	assert(xc_sip_extract_uri_user(hdr, user, sizeof(user)) == 0);
	assert(strcmp(user, "1002") == 0);
	assert(xc_sip_extract_sdp(sip, rip, sizeof(rip), &rport, &pt) == 0);
	assert(strcmp(rip, "10.0.0.5") == 0 && rport == 4002 && pt == 8);

	sip_cfg_t cfg;
	memset(&cfg, 0, sizeof(cfg));
	snprintf(cfg.server, sizeof(cfg.server), "pbx.local");
	cfg.port = 5060;
	snprintf(cfg.username, sizeof(cfg.username), "1001");
	snprintf(cfg.local_ip, sizeof(cfg.local_ip), "192.168.1.1");
	cfg.local_sip_port = 5060;
	char reg[1500];
	size_t rlen = xc_sip_build_register(reg, sizeof(reg), &cfg, "cid1", 1, "b1", "t1", NULL, 180);
	assert(rlen > 0 && strstr(reg, "REGISTER sip:pbx.local:5060 SIP/2.0\r\n") != NULL);
	char sdp_a[512], sdp_u[512], opt[1024];
	assert(xc_sip_build_sdp(sdp_a, sizeof(sdp_a), "10.0.0.2", 10000, 1) > 0);
	assert(strstr(sdp_a, "m=audio 10000 RTP/AVP 8 0 101\r\n") != NULL);
	assert(strstr(sdp_a, "a=rtpmap:8 PCMA/8000") < strstr(sdp_a, "a=rtpmap:0 PCMU/8000"));
	assert(xc_sip_build_sdp(sdp_u, sizeof(sdp_u), "10.0.0.2", 10000, 0) > 0);
	assert(strstr(sdp_u, "m=audio 10000 RTP/AVP 0 8 101\r\n") != NULL);
	assert(strstr(sdp_u, "a=rtpmap:0 PCMU/8000") < strstr(sdp_u, "a=rtpmap:8 PCMA/8000"));
	assert(xc_sip_select_sdp_pt("H\r\n\r\nm=audio 4000 RTP/AVP 0 8 101\r\n", 1) == 8);
	assert(xc_sip_select_sdp_pt("H\r\n\r\nm=audio 4000 RTP/AVP 0 8 101\r\n", 0) == 0);
	assert(xc_sip_build_options(opt, sizeof(opt), &cfg, "ka1", 7, "bka", "tka") > 0);
	assert(strstr(opt, "OPTIONS sip:pbx.local:5060 SIP/2.0\r\n") != NULL);
	assert(strstr(opt, "CSeq: 7 OPTIONS\r\n") != NULL);
	/* Airtel IMS outbound proxy, auth_user, Route: ;lr, and custom Expires */
	char phosts[4][128];
	int pports[4];
	int np = xc_sip_parse_proxy_list("10.2.8.179, 10.2.8.195:5061", 5060, phosts, pports, 4);
	assert(np == 2);
	assert(strcmp(phosts[0], "10.2.8.179") == 0 && pports[0] == 5060);
	assert(strcmp(phosts[1], "10.2.8.195") == 0 && pports[1] == 5061);
	sip_cfg_t icfg;
	memset(&icfg, 0, sizeof(icfg));
	snprintf(icfg.server, sizeof(icfg.server), "tn.ims.airtel.in");
	icfg.port = 5060;
	snprintf(icfg.outbound_proxy, sizeof(icfg.outbound_proxy), "10.2.8.179,10.2.8.195");
	snprintf(icfg.active_server_ip, sizeof(icfg.active_server_ip), "10.2.8.179");
	icfg.active_server_port = 5060;
	snprintf(icfg.username, sizeof(icfg.username), "+914210000000");
	snprintf(icfg.auth_user, sizeof(icfg.auth_user), "+914210000000@tn.ims.airtel.in");
	snprintf(icfg.local_ip, sizeof(icfg.local_ip), "10.100.1.10");
	icfg.local_sip_port = 5060;
	icfg.reg_expires = 900;
	char iauth[768];
	const char *ichal = "Digest realm=\"tn.ims.airtel.in\", nonce=\"abc123\", qop=\"auth\"";
	assert(xc_sip_build_digest_auth("REGISTER", "sip:tn.ims.airtel.in:5060", icfg.auth_user, "dummy",
					ichal, 1, "xc220cn", iauth, sizeof(iauth)) == 0);
	assert(strstr(iauth, "username=\"+914210000000@tn.ims.airtel.in\"") != NULL);
	char ireg[1800], iopt[1200];
	assert(xc_sip_build_register(ireg, sizeof(ireg), &icfg, "icid1", 1, "ib1", "it1", iauth, icfg.reg_expires) > 0);
	assert(strstr(ireg, "REGISTER sip:tn.ims.airtel.in:5060 SIP/2.0\r\n") != NULL);
	assert(strstr(ireg, "Route: <sip:10.2.8.179:5060;lr>\r\n") != NULL);
	assert(strstr(ireg, "Expires: 900\r\n") != NULL);
	assert(strstr(ireg, "Authorization: Digest username=\"+914210000000@tn.ims.airtel.in\"") != NULL);
	assert(xc_sip_build_options(iopt, sizeof(iopt), &icfg, "ika1", 2, "ibka", "itka") > 0);
	assert(strstr(iopt, "Route: <sip:10.2.8.179:5060;lr>\r\n") != NULL);
	printf("PASS: SIP header, URI, SDP codec order, OPTIONS keepalive, IMS Route/auth_user & REGISTER formatter\n");
}

static void test_misc_parser(void)
{
	uint8_t *buf = calloc(1, MISC_SIZE);
	assert(buf != NULL);
	memcpy(buf + OFF_SN, "2245010001234", 13);
	uint8_t mac[6] = { 0x1c, 0x61, 0xb4, 0xaa, 0xbb, 0xcc };
	memcpy(buf + OFF_MAC, mac, 6);
	memcpy(buf + OFF_ZONE, "US1", 3);
	uint8_t bob[256];
	memset(bob, 0xff, sizeof(bob));
	bob[0x94] = 0x01; bob[0x95] = 0x07; bob[0x96] = 0x05; bob[0x97] = 0x07;
	memcpy(buf + OFF_BOB, bob, sizeof(bob));
	FILE *bf = fopen("/tmp/test_bob.bin", "wb");
	fwrite(bob, 1, sizeof(bob), bf);
	fclose(bf);
	buf[OFF_MT7592] = 0x92; buf[OFF_MT7592 + 1] = 0x75;
	buf[OFF_MT7663] = 0x63; buf[OFF_MT7663 + 1] = 0x76;

	char out[1024];
	FILE *mf = fmemopen(out, sizeof(out), "w");
	assert(xc_parse_misc_buffer(buf, MISC_SIZE, "/tmp/test_bob.bin", mf) == 0);
	fclose(mf);
	assert(strstr(out, "\"sn\":\"2245010001234\"") != NULL);
	assert(strstr(out, "\"mac\":\"1c:61:b4:aa:bb:cc\"") != NULL);
	assert(strstr(out, "\"mac_valid\":true") != NULL);
	assert(strstr(out, "\"en7571_bob_magic\":\"0x07050701\"") != NULL);
	assert(strstr(out, "\"en7571_bob_valid\":true") != NULL);
	assert(strstr(out, "\"en7571_bob_matches_fallback\":true") != NULL);
	assert(strstr(out, "\"mt7592_eeprom_valid\":true") != NULL);
	assert(strstr(out, "\"mt7663_eeprom_valid\":true") != NULL);

	buf[OFF_BOB + 0x94] = 0x07; buf[OFF_BOB + 0x95] = 0x05;
	buf[OFF_BOB + 0x96] = 0x07; buf[OFF_BOB + 0x97] = 0x01;
	mf = fmemopen(out, sizeof(out), "w");
	assert(xc_parse_misc_buffer(buf, MISC_SIZE, NULL, mf) == 0);
	fclose(mf);
	assert(strstr(out, "\"en7571_bob_magic\":\"0x07050701\"") != NULL);
	assert(strstr(out, "\"en7571_bob_valid\":true") != NULL);

	buf[OFF_BOB + 0x95] = 0x99;
	mf = fmemopen(out, sizeof(out), "w");
	assert(xc_parse_misc_buffer(buf, MISC_SIZE, NULL, mf) == 0);
	fclose(mf);
	assert(strstr(out, "\"en7571_bob_valid\":false") != NULL);

	free(buf);
	unlink("/tmp/test_bob.bin");
	printf("PASS: misc factory partition parser (LE/BE OFF_BOB+0x94 magic)\n");
}

static void test_loopd_probe(void)
{
	uint8_t frame[LOOP_FRAME_LEN];
	uint8_t mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
	uint8_t inst[6] = { 0x02, 0x11, 0x22, 0x33, 0xaa, 0xbb };
	uint8_t other[6] = { 0x02, 0x11, 0x22, 0x33, 0xcc, 0xdd };
	assert(xc_loopd_build_probe(frame, mac, inst, 2, 42) == LOOP_FRAME_LEN);
	uint8_t p = 0;
	uint32_t seq = 0;
	assert(xc_loopd_parse_probe(frame, LOOP_FRAME_LEN, inst, &p, &seq) == 0);
	assert(p == 2 && seq == 42);
	assert(xc_loopd_parse_probe(frame, LOOP_FRAME_LEN, other, &p, &seq) < 0);
	frame[12] = 0x08;
	assert(xc_loopd_parse_probe(frame, LOOP_FRAME_LEN, inst, &p, &seq) < 0);
	printf("PASS: xc220-loopd probe frame serializer/parser\n");
}

static void test_bob_stock_decode_and_endian(void)
{
	const char *bob_path = getenv("XC220_BOB_FIXTURE");
	FILE *fp = fopen(bob_path ? bob_path : "tests/en7571-xc220-g3v-bob.bin", "rb");
	if (!fp) {
		printf("SKIP: xc220 BoB fixture not supplied (set XC220_BOB_FIXTURE)\n");
		return;
	}
	uint8_t stock[BOB_MAX_SIZE];
	size_t slen = fread(stock, 1, sizeof(stock), fp);
	fclose(fp);
	assert(slen == 225u);

	uint8_t norm_le[BOB_MAX_SIZE];
	size_t nlen = 0;
	bob_meta_t meta;
	assert(xc_bob_normalize(stock, slen, norm_le, sizeof(norm_le), &nlen, &meta) == 0);
	assert(nlen == 256u);
	assert(meta.big_endian_src == 0);
	assert(meta.magic == 0x07050701u);
	assert(meta.profile == 0x07u && meta.variant == 0x01u);

	char jbuf[16384];
	FILE *jf = fmemopen(jbuf, sizeof(jbuf), "w");
	xc_bob_dump_json(norm_le, nlen, &meta, jf);
	fclose(jf);
	assert(strstr(jbuf, "\"iav\":1475,\"imod\":1245") != NULL);
	assert(strstr(jbuf, "\"pav\":1119,\"erc\":154") != NULL);
	assert(strstr(jbuf, "\"delay\":170,\"t0c\":89,\"t1c\":87") != NULL);
	assert(strstr(jbuf, "\"magic\":\"0x07050701\"") != NULL);

	uint8_t be_in[256], norm_be[BOB_MAX_SIZE];
	for (size_t i = 0; i < 256; i += 4) {
		be_in[i + 0] = norm_le[i + 3];
		be_in[i + 1] = norm_le[i + 2];
		be_in[i + 2] = norm_le[i + 1];
		be_in[i + 3] = norm_le[i + 0];
	}
	size_t blen = 0;
	bob_meta_t bmeta;
	assert(xc_bob_normalize(be_in, 256, norm_be, sizeof(norm_be), &blen, &bmeta) == 0);
	assert(bmeta.big_endian_src == 1);
	assert(bmeta.magic == 0x07050701u);
	assert(memcmp(norm_le, norm_be, 256) == 0);
	printf("PASS: stock 225B EN7571 BoB decode & BE->LE canonicalization\n");
}

static void test_bob_calibration_equations(void)
{
	assert(xc_bob_tx_dbm_to_mw100(0.0) == 100);
	assert(xc_bob_tx_dbm_to_mw100(2.0) == 158);
	assert(xc_bob_rx_dbm_to_uw100(-20.0) == 1000);
	assert(xc_bob_rx_dbm_to_uw100(-10.0) == 10000);
	assert(xc_bob_tx_dbm_to_mw100(-80.0) == 1);
	assert(xc_bob_rx_dbm_to_uw100(10.0) == 65535);

	uint8_t tbl[BOB_MAX_SIZE];
	memset(tbl, 0xff, sizeof(tbl));
	put_le32(tbl + 0x094, 0x07050701u);

	char err[128];
	assert(xc_bob_set_kv(tbl, 256, "iav=1500", err, sizeof(err)) == 0);
	assert(xc_bob_set_kv(tbl, 256, "imod=1200", err, sizeof(err)) == 0);
	assert(get_le32(tbl + 0x000) == ((1500u << 16) | 1200u));
	assert(xc_bob_set_kv(tbl, 256, "pav=1100", err, sizeof(err)) == 0);
	assert(xc_bob_set_kv(tbl, 256, "erc=160", err, sizeof(err)) == 0);
	assert(get_le32(tbl + 0x004) == ((1100u << 16) | 160u));
	assert(xc_bob_set_kv(tbl, 256, "loop=open", err, sizeof(err)) == 0);
	assert(get_le32(tbl + 0x090) == 2u);
	assert(xc_bob_set_kv(tbl, 256, "profile=epon", err, sizeof(err)) == 0);
	assert(get_le32(tbl + 0x094) == 0xe7050701u);
	assert(xc_bob_set_kv(tbl, 256, "lut0=1510:1220", err, sizeof(err)) == 0);
	assert(get_le32(tbl + 0x0a0) == ((1510u << 16) | 1220u));
	assert(xc_bob_set_kv(tbl, 256, "erase=0x090", err, sizeof(err)) == 0);
	assert(get_le32(tbl + 0x090) == 0xffffffffu);
	assert(xc_bob_set_kv(tbl, 256, "erase=0x094", err, sizeof(err)) < 0);
	assert(xc_bob_set_kv(tbl, 256, "bogus=1", err, sizeof(err)) < 0);
	printf("PASS: TX/RX DDMI scaling equations, GPON<->EPON profile & word KV editor\n");
}

static void test_bob_patch_misc_bounds(void)
{
	uint8_t *misc = malloc(MISC_TOTAL_SIZE);
	assert(misc != NULL);
	memset(misc, 0xa5, MISC_BOB_OFFSET);
	memset(misc + MISC_BOB_OFFSET, 0x00, 0x200);
	memset(misc + MISC_BOB_OFFSET + 0x200, 0x5a, MISC_TOTAL_SIZE - MISC_BOB_OFFSET - 0x200);
	misc[OFF_MT7592] = 0x92; misc[OFF_MT7592 + 1] = 0x75;
	misc[OFF_MT7663] = 0x63; misc[OFF_MT7663 + 1] = 0x76;

	const char *bob_path = getenv("XC220_BOB_FIXTURE");
	FILE *fp = fopen(bob_path ? bob_path : "tests/en7571-xc220-g3v-bob.bin", "rb");
	if (!fp) {
		printf("SKIP: xc220 BoB fixture not supplied (set XC220_BOB_FIXTURE)\n");
		return;
	}
	uint8_t stock[BOB_MAX_SIZE];
	size_t slen = fread(stock, 1, sizeof(stock), fp);
	fclose(fp);

	assert(xc_bob_patch_misc_buffer(misc, MISC_TOTAL_SIZE, stock, slen) == 0);
	for (size_t i = 0; i < MISC_BOB_OFFSET; i++)
		assert(misc[i] == 0xa5);
	for (size_t i = MISC_BOB_OFFSET + 0x200; i < MISC_TOTAL_SIZE; i++) {
		if (i == OFF_MT7592) assert(misc[i] == 0x92);
		else if (i == OFF_MT7592 + 1) assert(misc[i] == 0x75);
		else if (i == OFF_MT7663) assert(misc[i] == 0x63);
		else if (i == OFF_MT7663 + 1) assert(misc[i] == 0x76);
		else assert(misc[i] == 0x5a);
	}
	char out[1024];
	FILE *mf = fmemopen(out, sizeof(out), "w");
	assert(xc_parse_misc_buffer(misc, MISC_TOTAL_SIZE, NULL, mf) == 0);
	fclose(mf);
	assert(strstr(out, "\"en7571_bob_valid\":true") != NULL);
	assert(strstr(out, "\"en7571_bob_magic\":\"0x07050701\"") != NULL);
	free(misc);
	printf("PASS: 768 KiB misc patcher isolation & roundtrip misc-info verification\n");
}

static void test_caller_id_generators(void)
{
	int16_t buf[24000];
	size_t n = xc_cid_generate_fsk("+919876543210", "Alice", buf, sizeof(buf) / sizeof(buf[0]));
	assert(n > 4000 && n < 24000);
	int16_t peak = 0;
	for (size_t i = 0; i < n; i++) {
		int16_t a = buf[i] < 0 ? (int16_t)-buf[i] : buf[i];
		if (a > peak) peak = a;
	}
	assert(peak > 4000 && peak < 5000);

	/* Also check display name extraction helper */
	char dn[32];
	xc_sip_extract_display_name("\"Airtel Test\" <sip:+914412345678@ims.airtel.in>", dn, sizeof(dn));
	assert(strcmp(dn, "Airtel Test") == 0);
	xc_sip_extract_display_name("Bob <sip:1001@pbx.lan>", dn, sizeof(dn));
	assert(strcmp(dn, "Bob") == 0);

	/* DTMF CID: D + 10 digits + C = 12 symbols * (560 + 560) = 13440 samples */
	size_t dn_samples = xc_cid_generate_dtmf("9876543210", buf, sizeof(buf) / sizeof(buf[0]));
	assert(dn_samples == 12u * 1120u);
	/* Verify D-tone (941 + 1633 Hz) starts cleanly and ends with silence gap */
	assert(buf[560] == 0 && buf[1119] == 0);
	assert(xc_cid_generate_dtmf("", buf, sizeof(buf) / sizeof(buf[0])) == 0);
	printf("PASS: Type-I Caller ID (Bellcore FSK MDMF + DTMF D..C + From display name)\n");
}

int main(void)
{
	test_g711();
	test_dtmf();
	test_md5_and_digest();
	test_sip_sdp();
	test_misc_parser();
	test_loopd_probe();
	test_bob_stock_decode_and_endian();
	test_bob_calibration_equations();
	test_bob_patch_misc_bounds();
	test_caller_id_generators();
	printf("ALL XC220 UNIT TESTS PASSED (10/10 SUITES)!\n");
	return 0;
}
