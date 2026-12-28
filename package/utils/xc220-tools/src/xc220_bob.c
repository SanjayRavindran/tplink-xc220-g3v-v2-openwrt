#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <mtd/mtd-user.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define BOB_MIN_SIZE        161u
#define BOB_CANONICAL_LEN   256u
#define BOB_MAX_SIZE        512u
#define BOB_WORDS           (BOB_CANONICAL_LEN / 4u)
#define BOB_MAGIC_OFFSET    0x94u
#define BOB_MAGIC_MASK      0x00ffff00u
#define BOB_MAGIC_BASE      0x00050700u
#define BOB_VARIANT_EN7571  0x01u
#define BOB_ERASED          0xffffffffu

#define BOB_PROF_GPON       0x07u
#define BOB_PROF_XPON       0xa7u
#define BOB_PROF_EPON       0xe7u

#define MISC_TOTAL_SIZE     0x0c0000u
#define MISC_BOB_OFFSET     0x010000u
#define MISC_ERASEBLOCK_SZ  0x010000u

#define BOB_OVERRIDE_PATH   "/etc/xc220-bob-override.bin"
#define BOB_FIRMWARE_PATH   "/lib/firmware/airoha/en7571-xc220-g3v-bob.bin"

typedef struct {
	int big_endian_src;
	uint32_t magic;
	uint8_t variant;
	uint8_t profile;
	size_t orig_len;
	size_t norm_len;
} bob_meta_t;

typedef struct {
	uint32_t offset;
	const char *name;
	const char *desc;
} bob_word_def_t;

static const bob_word_def_t g_word_defs[] = {
	{ 0x000, "IAV_IMOD",       "[27:16]=Iav, [11:0]=Imod" },
	{ 0x004, "APC_ERC",        "[27:16]=APC/Pav, [9:0]=ERC/P1" },
	{ 0x008, "OL_BIAS_MOD",    "[27:16]=Ibias_ol, [11:0]=Imod_ol" },
	{ 0x00c, "DELAY_T0_T1",    "[31:24]=T1C, [23:16]=T0C, [7:0]=delay" },
	{ 0x010, "APD_SLOPE_UP",   "APD slope up (V/degC * 100)" },
	{ 0x014, "APD_SLOPE_DN",   "APD slope down (V/degC * 100)" },
	{ 0x018, "APD_KNEE",       "APD change point @ 25C (V * 100)" },
	{ 0x01c, "T_APD",          "APD update period (s, min 10)" },
	{ 0x020, "RX_SD_LOS",      "[22:16]=Rx_SD, [6:0]=Rx_LOS" },
	{ 0x024, "ENV_BOSA_OFF",   "[31:16]=Env_off*10, [7:0]=BOSA_off(C)" },
	{ 0x028, "TEMP_CAL",       "[31:16]=temp_off(C), [15:0]=slope*256" },
	{ 0x02c, "INTERNAL_DDMI",  "0=off, 1=on, 2=fast" },
	{ 0x030, "VCC_CAL_0",      "[31:16]=V@0x00*10, [15:0]=V@0x40*10" },
	{ 0x034, "VCC_CAL_1",      "[31:16]=V@0x80*10, [15:0]=V@0xC0*10" },
	{ 0x038, "EXTCAL_BIAS",    "[31:16]=offset(2uA), [15:0]=slope*256" },
	{ 0x03c, "EXTCAL_MOD",     "[31:16]=offset(2uA), [15:0]=slope*256" },
	{ 0x040, "DDMI_TX_P1",     "[31:16]=power(mW*100), [15:0]=PWRADC" },
	{ 0x044, "DDMI_TX_P2",     "reserved" },
	{ 0x048, "TIA_SETTING",    "[31:16]=gain, [15:0]=bw" },
	{ 0x050, "DDMI_RX_P1",     "[31:16]=power(uW*100), [15:0]=RSSI" },
	{ 0x054, "DDMI_RX_P2",     "[31:16]=power(uW*100), [15:0]=RSSI" },
	{ 0x058, "DDMI_RX_P3",     "[31:16]=power(uW*100), [15:0]=RSSI" },
	{ 0x05c, "DDMI_RX_ALG",    "RX DDMI interpolation selector" },
	{ 0x060, "MBI_DELAY",      "MBI delay (us)" },
	{ 0x064, "KT_TEMP",        "[31:16]=LT, [15:0]=HT" },
	{ 0x068, "KT_SWITCH",      "KT switch enable/mode" },
	{ 0x06c, "CRS",            "Cross-point adjust" },
	{ 0x070, "IBIAS_LIMIT",    "[27:16]=Ibias_min, [11:0]=Ibias_max" },
	{ 0x074, "IMOD_LIMIT",     "[27:16]=Imod_min, [11:0]=Imod_max" },
	{ 0x08c, "ENV_OFFSET",     "Env temp delta (degC * 10)" },
	{ 0x090, "CL_SWITCH",      "1=SCL, 2=OPEN, 3=LUT" },
	{ 0x094, "MAGIC",          "0xPP050701 (07=GPON,a7=XPON,e7=EPON)" },
};

static inline uint32_t get_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint32_t get_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
	p[2] = (uint8_t)((v >> 16) & 0xffu);
	p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static int bob_magic_valid(uint32_t w)
{
	return ((w & BOB_MAGIC_MASK) == BOB_MAGIC_BASE) &&
	       ((w & 0xffu) == BOB_VARIANT_EN7571);
}

static const char *bob_profile_str(uint8_t prof)
{
	switch (prof) {
	case BOB_PROF_GPON: return "GPON";
	case BOB_PROF_XPON: return "XPON";
	case BOB_PROF_EPON: return "EPON";
	default:            return "unknown";
	}
}

int xc_bob_normalize(const uint8_t *in, size_t in_len,
		     uint8_t *out, size_t out_cap,
		     size_t *out_len, bob_meta_t *meta)
{
	if (!in || !out || out_cap < BOB_CANONICAL_LEN)
		return -EINVAL;
	if (in_len < BOB_MIN_SIZE)
		return -EINVAL;

	uint32_t le = get_le32(in + BOB_MAGIC_OFFSET);
	uint32_t be = get_be32(in + BOB_MAGIC_OFFSET);
	int le_ok = bob_magic_valid(le);
	int be_ok = bob_magic_valid(be);
	if (le_ok == be_ok)
		return -EINVAL;

	size_t copy_len = in_len < BOB_CANONICAL_LEN ? BOB_CANONICAL_LEN :
			  (in_len > BOB_MAX_SIZE ? BOB_MAX_SIZE : in_len);
	if (copy_len > out_cap)
		copy_len = out_cap;
	size_t used = in_len > copy_len ? copy_len : in_len;

	if (le_ok) {
		if (out != in)
			memmove(out, in, used);
	} else {
		size_t i;
		for (i = 0; i + 4u <= used; i += 4u)
			put_le32(out + i, get_be32(in + i));
		if (i < used && out != in)
			memmove(out + i, in + i, used - i);
	}
	if (used < out_cap)
		memset(out + used, 0xff, out_cap - used);

	uint32_t magic = le_ok ? le : be;
	if (meta) {
		meta->big_endian_src = be_ok;
		meta->magic = magic;
		meta->variant = (uint8_t)(magic & 0xffu);
		meta->profile = (uint8_t)((magic >> 24) & 0xffu);
		meta->orig_len = in_len;
		meta->norm_len = copy_len;
	}
	if (out_len)
		*out_len = copy_len;
	return 0;
}

uint16_t xc_bob_tx_dbm_to_mw100(double dbm)
{
	double v = pow(10.0, dbm / 10.0) * 100.0;
	if (!(v >= 1.0)) return 1;
	if (v >= 65535.0) return 65535;
	return (uint16_t)llround(v);
}

uint16_t xc_bob_rx_dbm_to_uw100(double dbm)
{
	/* uW * 100 = mW * 1000 * 100 = 10^(dbm/10) * 1e5 = 10^((dbm + 50)/10) */
	double v = pow(10.0, (dbm + 50.0) / 10.0);
	if (!(v >= 1.0)) return 1;
	if (v >= 65535.0) return 65535;
	return (uint16_t)llround(v);
}

static double mw100_to_dbm(uint16_t mw100)
{
	return mw100 > 0 ? 10.0 * log10((double)mw100 / 100.0) : -99.99;
}

static double uw100_to_dbm(uint16_t uw100)
{
	return uw100 > 0 ? 10.0 * log10((double)uw100 / 100000.0) : -99.99;
}

static const char *word_name(uint32_t off)
{
	for (size_t i = 0; i < sizeof(g_word_defs) / sizeof(g_word_defs[0]); i++) {
		if (g_word_defs[i].offset == off)
			return g_word_defs[i].name;
	}
	if (off >= 0x0a0u && off <= 0x0dcu)
		return "LUT_ANCHOR";
	return "RESERVED";
}

static void format_word_meaning(uint32_t off, uint32_t w, char *buf, size_t sz)
{
	if (w == BOB_ERASED) {
		snprintf(buf, sz, "<erased>");
		return;
	}
	switch (off) {
	case 0x000:
		snprintf(buf, sz, "Iav=%u (0x%03x), Imod=%u (0x%03x)",
			 (w >> 16) & 0xfffu, (w >> 16) & 0xfffu, w & 0xfffu, w & 0xfffu);
		break;
	case 0x004:
		snprintf(buf, sz, "Pav/APC=%u (0x%03x), P1/ERC=%u (0x%03x)",
			 (w >> 16) & 0xfffu, (w >> 16) & 0xfffu, w & 0x3ffu, w & 0x3ffu);
		break;
	case 0x008:
		snprintf(buf, sz, "Ibias_ol=%u, Imod_ol=%u", (w >> 16) & 0xfffu, w & 0xfffu);
		break;
	case 0x00c:
		snprintf(buf, sz, "T1C=0x%02x (%u), T0C=0x%02x (%u), delay=0x%02x (%u)",
			 (w >> 24) & 0xffu, (w >> 24) & 0xffu,
			 (w >> 16) & 0xffu, (w >> 16) & 0xffu,
			 w & 0xffu, w & 0xffu);
		break;
	case 0x010:
	case 0x014:
		snprintf(buf, sz, "%.2f V/degC (raw %d)", (double)(int32_t)w / 100.0, (int32_t)w);
		break;
	case 0x018:
		snprintf(buf, sz, "%.2f V @ 25C (raw %u)", (double)w / 100.0, w);
		break;
	case 0x01c:
		snprintf(buf, sz, "T_APD=%u s", w);
		break;
	case 0x020:
		snprintf(buf, sz, "Rx_SD=%u, Rx_LOS=%u", (w >> 16) & 0x7fu, w & 0x7fu);
		break;
	case 0x024:
		snprintf(buf, sz, "Env_off=%.1f C, BOSA_off=%d C",
			 (double)(int16_t)(w >> 16) / 10.0, (int)(int8_t)(w & 0xffu));
		break;
	case 0x028:
		snprintf(buf, sz, "temp_off=%d C, temp_slope=%.3f",
			 (int)(int16_t)(w >> 16), (double)(uint16_t)(w & 0xffffu) / 256.0);
		break;
	case 0x02c:
		snprintf(buf, sz, "DDMI=%s (%u)",
			 w == 0 ? "off" : w == 1 ? "on" : w == 2 ? "fast" : "custom", w);
		break;
	case 0x030:
	case 0x034:
		snprintf(buf, sz, "V_hi=%.1f, V_lo=%.1f",
			 (double)((w >> 16) & 0xffffu) / 10.0,
			 (double)(w & 0xffffu) / 10.0);
		break;
	case 0x038:
	case 0x03c:
		snprintf(buf, sz, "offset=%d (2uA), slope=%.3f",
			 (int)(int16_t)(w >> 16), (double)(uint16_t)(w & 0xffffu) / 256.0);
		break;
	case 0x040: {
		uint16_t mw100 = (uint16_t)((w >> 16) & 0xffffu);
		uint16_t pwradc = (uint16_t)(w & 0xffffu);
		snprintf(buf, sz, "%.2f mW (%.2f dBm), PWRADC=%u (0x%04x)",
			 (double)mw100 / 100.0, mw100_to_dbm(mw100), pwradc, pwradc);
		break;
	}
	case 0x048:
		snprintf(buf, sz, "gain=%u, bw=%u", (w >> 16) & 0xffffu, w & 0xffffu);
		break;
	case 0x050:
	case 0x054:
	case 0x058: {
		uint16_t uw100 = (uint16_t)((w >> 16) & 0xffffu);
		uint16_t rssi = (uint16_t)(w & 0xffffu);
		snprintf(buf, sz, "%.2f uW (%.2f dBm), RSSI=%u (0x%04x)",
			 (double)uw100 / 100.0, uw100_to_dbm(uw100), rssi, rssi);
		break;
	}
	case 0x05c:
		snprintf(buf, sz, "alg=%u", w);
		break;
	case 0x060:
		snprintf(buf, sz, "delay=%u us", w);
		break;
	case 0x064:
		snprintf(buf, sz, "KT_LT=%u, KT_HT=%u", (w >> 16) & 0xffffu, w & 0xffffu);
		break;
	case 0x070:
		snprintf(buf, sz, "Ibias_min=%u, Ibias_max=%u", (w >> 16) & 0xfffu, w & 0xfffu);
		break;
	case 0x074:
		snprintf(buf, sz, "Imod_min=%u, Imod_max=%u", (w >> 16) & 0xfffu, w & 0xfffu);
		break;
	case 0x08c:
		snprintf(buf, sz, "%.1f degC", (double)(int32_t)w / 10.0);
		break;
	case 0x090:
		snprintf(buf, sz, "loop=%s (%u)",
			 w == 1 ? "SCL" : w == 2 ? "OPEN" : w == 3 ? "LUT" : "default", w);
		break;
	case 0x094:
		snprintf(buf, sz, "profile=%s (0x%02x), variant=0x%02x",
			 bob_profile_str((uint8_t)(w >> 24)),
			 (w >> 24) & 0xffu, w & 0xffu);
		break;
	default:
		if (off >= 0x0a0u && off <= 0x0dcu) {
			unsigned idx = (off - 0x0a0u) / 4u;
			snprintf(buf, sz, "LUT[%u]: Ibias=%u (0x%03x), Imod=%u (0x%03x)",
				 idx, (w >> 16) & 0xfffu, (w >> 16) & 0xfffu,
				 w & 0xfffu, w & 0xfffu);
		} else {
			snprintf(buf, sz, "raw=0x%08x", w);
		}
		break;
	}
}

void xc_bob_dump_json(const uint8_t *norm, size_t len, const bob_meta_t *meta, FILE *out)
{
	uint32_t w0 = get_le32(norm + 0x000);
	uint32_t w4 = get_le32(norm + 0x004);
	uint32_t wc = get_le32(norm + 0x00c);
	uint32_t w40 = get_le32(norm + 0x040);
	uint32_t w50 = get_le32(norm + 0x050);
	uint32_t w54 = get_le32(norm + 0x054);
	uint32_t w58 = get_le32(norm + 0x058);
	uint32_t w90 = get_le32(norm + 0x090);

	fprintf(out,
		"{\"magic\":\"0x%08x\",\"profile\":\"%s\",\"profile_hex\":\"0x%02x\","
		"\"variant\":\"0x%02x\",\"source_endian\":\"%s\",\"length\":%zu,",
		meta->magic, bob_profile_str(meta->profile), meta->profile,
		meta->variant, meta->big_endian_src ? "big" : "little", len);

	if (w0 != BOB_ERASED)
		fprintf(out, "\"iav\":%u,\"imod\":%u,", (w0 >> 16) & 0xfffu, w0 & 0xfffu);
	else
		fprintf(out, "\"iav\":null,\"imod\":null,");

	if (w4 != BOB_ERASED)
		fprintf(out, "\"pav\":%u,\"erc\":%u,", (w4 >> 16) & 0xfffu, w4 & 0x3ffu);
	else
		fprintf(out, "\"pav\":null,\"erc\":null,");

	if (wc != BOB_ERASED)
		fprintf(out, "\"delay\":%u,\"t0c\":%u,\"t1c\":%u,",
			wc & 0xffu, (wc >> 16) & 0xffu, (wc >> 24) & 0xffu);
	else
		fprintf(out, "\"delay\":null,\"t0c\":null,\"t1c\":null,");

	fprintf(out, "\"loop_mode\":\"%s\",",
		w90 == 1 ? "SCL" : w90 == 2 ? "OPEN" : w90 == 3 ? "LUT" : "DCL");

	if (w40 != BOB_ERASED) {
		uint16_t mw100 = (uint16_t)(w40 >> 16);
		fprintf(out, "\"tx_p1_dbm\":%.2f,\"tx_pwradc\":%u,",
			mw100_to_dbm(mw100), w40 & 0xffffu);
	} else {
		fprintf(out, "\"tx_p1_dbm\":null,\"tx_pwradc\":null,");
	}

	const uint32_t rxw[3] = { w50, w54, w58 };
	fprintf(out, "\"rx_cal\":[");
	for (int i = 0; i < 3; i++) {
		if (i > 0) fprintf(out, ",");
		if (rxw[i] != BOB_ERASED) {
			uint16_t uw100 = (uint16_t)(rxw[i] >> 16);
			fprintf(out, "{\"dbm\":%.2f,\"rssi\":%u}",
				uw100_to_dbm(uw100), rxw[i] & 0xffffu);
		} else {
			fprintf(out, "null");
		}
	}
	fprintf(out, "],\"words\":[");
	for (size_t off = 0; off < BOB_CANONICAL_LEN && off + 4u <= len; off += 4u) {
		uint32_t w = get_le32(norm + off);
		char desc[160];
		format_word_meaning((uint32_t)off, w, desc, sizeof(desc));
		fprintf(out, "%s{\"offset\":\"0x%03zx\",\"name\":\"%s\",\"hex\":\"0x%08x\",\"erased\":%s,\"decoded\":\"%s\"}",
			off ? "," : "", off, word_name((uint32_t)off), w,
			w == BOB_ERASED ? "true" : "false", desc);
	}
	fprintf(out, "]}\n");
}

void xc_bob_dump_text(const uint8_t *norm, size_t len, const bob_meta_t *meta, FILE *out)
{
	fprintf(out, "EN7571 BoB: magic=0x%08x profile=%s (0x%02x) variant=0x%02x src_endian=%s len=%zu\n",
		meta->magic, bob_profile_str(meta->profile), meta->profile,
		meta->variant, meta->big_endian_src ? "big" : "little", len);
	fprintf(out, "%-6s %-16s %-10s %s\n", "Offset", "Field", "RawWord", "Decoded");
	for (size_t off = 0; off < BOB_CANONICAL_LEN && off + 4u <= len; off += 4u) {
		uint32_t w = get_le32(norm + off);
		char desc[160];
		format_word_meaning((uint32_t)off, w, desc, sizeof(desc));
		fprintf(out, "0x%03zx  %-16s 0x%08x %s\n",
			off, word_name((uint32_t)off), w, desc);
	}
}

static inline uint32_t load_base_word(const uint8_t *norm, uint32_t off)
{
	uint32_t w = get_le32(norm + off);
	return w == BOB_ERASED ? 0u : w;
}

int xc_bob_set_kv(uint8_t *norm, size_t len, const char *kv, char *err, size_t err_sz)
{
	if (!norm || len < BOB_CANONICAL_LEN || !kv)
		return -EINVAL;

	const char *eq = strchr(kv, '=');
	if (!eq || eq == kv) {
		snprintf(err, err_sz, "invalid key=val '%s'", kv);
		return -EINVAL;
	}

	char key[64];
	size_t klen = (size_t)(eq - kv);
	if (klen >= sizeof(key))
		klen = sizeof(key) - 1u;
	memcpy(key, kv, klen);
	key[klen] = '\0';
	const char *val = eq + 1;

	char *endp = NULL;
	unsigned long uv = strtoul(val, &endp, 0);
	long sv = strtol(val, NULL, 0);
	int num_ok = (*val != '\0' && endp != NULL && *endp == '\0');

	if (!strcmp(key, "iav") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x000);
		put_le32(norm + 0x000, (w & ~(0xfffu << 16)) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "imod") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x000);
		put_le32(norm + 0x000, (w & ~0xfffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "pav") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x004);
		put_le32(norm + 0x004, (w & ~(0xfffu << 16)) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "erc") && num_ok && uv <= 0x3ff) {
		uint32_t w = load_base_word(norm, 0x004);
		put_le32(norm + 0x004, (w & ~0x3ffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "ibias_ol") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x008);
		put_le32(norm + 0x008, (w & ~(0xfffu << 16)) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "imod_ol") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x008);
		put_le32(norm + 0x008, (w & ~0xfffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "delay") && num_ok && uv <= 0xff) {
		uint32_t w = load_base_word(norm, 0x00c);
		put_le32(norm + 0x00c, (w & ~0xffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "t0c") && num_ok && uv <= 0xff) {
		uint32_t w = load_base_word(norm, 0x00c);
		put_le32(norm + 0x00c, (w & ~(0xffu << 16)) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "t1c") && num_ok && uv <= 0xff) {
		uint32_t w = load_base_word(norm, 0x00c);
		put_le32(norm + 0x00c, (w & ~(0xffu << 24)) | ((uint32_t)uv << 24));
		return 0;
	}
	if (!strcmp(key, "apd_slope_up")) { put_le32(norm + 0x010, (uint32_t)(int32_t)sv); return 0; }
	if (!strcmp(key, "apd_slope_dn")) { put_le32(norm + 0x014, (uint32_t)(int32_t)sv); return 0; }
	if (!strcmp(key, "apd_knee_v100") && num_ok) { put_le32(norm + 0x018, (uint32_t)uv); return 0; }
	if (!strcmp(key, "t_apd") && num_ok) { put_le32(norm + 0x01c, (uint32_t)uv); return 0; }
	if (!strcmp(key, "rx_los") && num_ok && uv <= 0x7f) {
		uint32_t w = load_base_word(norm, 0x020);
		put_le32(norm + 0x020, (w & ~0x7fu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "rx_sd") && num_ok && uv <= 0x7f) {
		uint32_t w = load_base_word(norm, 0x020);
		put_le32(norm + 0x020, (w & ~(0x7fu << 16)) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "env_off_x10")) {
		uint32_t w = load_base_word(norm, 0x024);
		put_le32(norm + 0x024, (w & 0xffffu) | (((uint32_t)(uint16_t)(int16_t)sv) << 16));
		return 0;
	}
	if (!strcmp(key, "bosa_off")) {
		uint32_t w = load_base_word(norm, 0x024);
		put_le32(norm + 0x024, (w & ~0xffu) | ((uint32_t)(uint8_t)(int8_t)sv));
		return 0;
	}
	if (!strcmp(key, "temp_off")) {
		uint32_t w = load_base_word(norm, 0x028);
		put_le32(norm + 0x028, (w & 0xffffu) | (((uint32_t)(uint16_t)(int16_t)sv) << 16));
		return 0;
	}
	if (!strcmp(key, "temp_slope_x256") && num_ok && uv <= 0xffff) {
		uint32_t w = load_base_word(norm, 0x028);
		put_le32(norm + 0x028, (w & ~0xffffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "internal_ddmi") && num_ok && uv <= 2) {
		put_le32(norm + 0x02c, (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "tx_p1_mw100") && num_ok && uv <= 0xffff) {
		uint32_t w = load_base_word(norm, 0x040);
		put_le32(norm + 0x040, (w & 0xffffu) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "tx_pwradc") && num_ok && uv <= 0xffff) {
		uint32_t w = load_base_word(norm, 0x040);
		put_le32(norm + 0x040, (w & ~0xffffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "tia_gain") && num_ok && uv <= 0xffff) {
		uint32_t w = load_base_word(norm, 0x048);
		put_le32(norm + 0x048, (w & 0xffffu) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "tia_bw") && num_ok && uv <= 0xffff) {
		uint32_t w = load_base_word(norm, 0x048);
		put_le32(norm + 0x048, (w & ~0xffffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "rx_alg") && num_ok) { put_le32(norm + 0x05c, (uint32_t)uv); return 0; }
	if (!strcmp(key, "mbi_delay") && num_ok) { put_le32(norm + 0x060, (uint32_t)uv); return 0; }
	if (!strcmp(key, "kt_lt") && num_ok && uv <= 0xffff) {
		uint32_t w = load_base_word(norm, 0x064);
		put_le32(norm + 0x064, (w & 0xffffu) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "kt_ht") && num_ok && uv <= 0xffff) {
		uint32_t w = load_base_word(norm, 0x064);
		put_le32(norm + 0x064, (w & ~0xffffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "kt_switch") && num_ok) { put_le32(norm + 0x068, (uint32_t)uv); return 0; }
	if (!strcmp(key, "crs") && num_ok) { put_le32(norm + 0x06c, (uint32_t)uv); return 0; }
	if (!strcmp(key, "ibias_min") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x070);
		put_le32(norm + 0x070, (w & ~(0xfffu << 16)) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "ibias_max") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x070);
		put_le32(norm + 0x070, (w & ~0xfffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "imod_min") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x074);
		put_le32(norm + 0x074, (w & ~(0xfffu << 16)) | ((uint32_t)uv << 16));
		return 0;
	}
	if (!strcmp(key, "imod_max") && num_ok && uv <= 0xfff) {
		uint32_t w = load_base_word(norm, 0x074);
		put_le32(norm + 0x074, (w & ~0xfffu) | (uint32_t)uv);
		return 0;
	}
	if (!strcmp(key, "env_offset")) { put_le32(norm + 0x08c, (uint32_t)(int32_t)sv); return 0; }
	if (!strcmp(key, "loop")) {
		uint32_t lm = 0;
		if (!strcmp(val, "scl") || !strcmp(val, "SCL") || !strcmp(val, "1")) lm = 1;
		else if (!strcmp(val, "open") || !strcmp(val, "OPEN") || !strcmp(val, "2")) lm = 2;
		else if (!strcmp(val, "lut") || !strcmp(val, "LUT") || !strcmp(val, "3")) lm = 3;
		else { snprintf(err, err_sz, "invalid loop mode '%s'", val); return -EINVAL; }
		put_le32(norm + 0x090, lm);
		return 0;
	}
	if (!strcmp(key, "profile")) {
		uint8_t p = 0;
		if (!strcmp(val, "gpon") || !strcmp(val, "GPON")) p = BOB_PROF_GPON;
		else if (!strcmp(val, "xpon") || !strcmp(val, "XPON")) p = BOB_PROF_XPON;
		else if (!strcmp(val, "epon") || !strcmp(val, "EPON")) p = BOB_PROF_EPON;
		else if (num_ok && (uv == BOB_PROF_GPON || uv == BOB_PROF_XPON || uv == BOB_PROF_EPON))
			p = (uint8_t)uv;
		else { snprintf(err, err_sz, "invalid profile '%s'", val); return -EINVAL; }
		uint32_t w = get_le32(norm + 0x094);
		put_le32(norm + 0x094, (w & 0x00ffffffu) | ((uint32_t)p << 24));
		return 0;
	}
	if (!strncmp(key, "lut", 3) && isdigit((unsigned char)key[3])) {
		unsigned long idx = strtoul(key + 3, &endp, 10);
		unsigned long ib = 0, im = 0;
		if (endp && *endp == '\0' && idx < 16 &&
		    sscanf(val, "%lu:%lu", &ib, &im) == 2 && ib <= 0xfff && im <= 0xfff) {
			put_le32(norm + 0x0a0u + idx * 4u, ((uint32_t)ib << 16) | (uint32_t)im);
			return 0;
		}
		snprintf(err, err_sz, "invalid LUT entry %s=%s (expect lut0..15=ibias:imod)", key, val);
		return -EINVAL;
	}
	if (!strncmp(key, "word", 4)) {
		unsigned long off = strtoul(key + 4, &endp, 0);
		if (endp && *endp == '\0' && off < BOB_CANONICAL_LEN && (off % 4u) == 0 && num_ok) {
			put_le32(norm + off, (uint32_t)uv);
			return 0;
		}
		snprintf(err, err_sz, "invalid word write %s=%s", key, val);
		return -EINVAL;
	}
	if (!strcmp(key, "erase")) {
		unsigned long off = strtoul(val, &endp, 0);
		if (endp && *endp == '\0' && off < BOB_CANONICAL_LEN && (off % 4u) == 0 && off != 0x094) {
			put_le32(norm + off, BOB_ERASED);
			return 0;
		}
		snprintf(err, err_sz, "invalid erase offset '%s' (must be 4-aligned <0x100, not 0x094)", val);
		return -EINVAL;
	}

	snprintf(err, err_sz, "unknown key '%s'", key);
	return -EINVAL;
}

int xc_bob_patch_misc_buffer(uint8_t *misc, size_t misc_len,
			     const uint8_t *bob_norm, size_t bob_len)
{
	if (!misc || misc_len != MISC_TOTAL_SIZE || !bob_norm ||
	    bob_len < BOB_MIN_SIZE || bob_len > BOB_MAX_SIZE)
		return -EINVAL;
	bob_meta_t m;
	uint8_t tmp[BOB_MAX_SIZE];
	size_t nlen = 0;
	if (xc_bob_normalize(bob_norm, bob_len, tmp, sizeof(tmp), &nlen, &m) < 0)
		return -EINVAL;

	memset(misc + MISC_BOB_OFFSET, 0xff, BOB_MAX_SIZE);
	memcpy(misc + MISC_BOB_OFFSET, tmp, nlen);
	return 0;
}

#ifndef XC220_UNIT_TEST
static int read_exact_file(const char *path, uint8_t *buf, size_t max_sz, size_t *got)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	size_t total = 0;
	while (total < max_sz) {
		ssize_t n = read(fd, buf + total, max_sz - total);
		if (n < 0) {
			if (errno == EINTR) continue;
			int e = errno;
			close(fd);
			return -e;
		}
		if (n == 0) break;
		total += (size_t)n;
	}
	close(fd);
	*got = total;
	return 0;
}

static int write_atomic_file(const char *path, const uint8_t *buf, size_t len)
{
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -errno;
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, buf + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			int e = errno;
			close(fd);
			unlink(tmp);
			return -e;
		}
		off += (size_t)n;
	}
	fsync(fd);
	close(fd);
	if (rename(tmp, path) < 0) {
		int e = errno;
		unlink(tmp);
		return -e;
	}
	return 0;
}

static int find_debugfs_dir(char *out, size_t sz, const char *override_dir)
{
	if (override_dir && override_dir[0]) {
		char probe[512];
		snprintf(probe, sizeof(probe), "%s/bob_raw", override_dir);
		if (access(probe, F_OK) == 0) {
			snprintf(out, sz, "%s", override_dir);
			return 0;
		}
		return -ENOENT;
	}
	DIR *d = opendir("/sys/kernel/debug");
	if (!d)
		return -errno;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		char p1[512], p2[512];
		snprintf(p1, sizeof(p1), "/sys/kernel/debug/%s/bob_raw", de->d_name);
		snprintf(p2, sizeof(p2), "/sys/kernel/debug/%s/diag", de->d_name);
		if (access(p1, F_OK) == 0 && access(p2, F_OK) == 0) {
			snprintf(out, sz, "/sys/kernel/debug/%s", de->d_name);
			closedir(d);
			return 0;
		}
	}
	closedir(d);
	return -ENOENT;
}

static int find_misc_mtd(char *dev_out, size_t sz)
{
	FILE *fp = fopen("/proc/mtd", "r");
	if (!fp)
		return -errno;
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
	return -ENOENT;
}

static int load_bob_source(const char *spec, const char *dbg_override,
			   uint8_t *norm_out, size_t *norm_len, bob_meta_t *meta)
{
	uint8_t raw[BOB_MAX_SIZE];
	size_t raw_len = 0;
	int rc = -ENOENT;

	if (!spec || !strcmp(spec, "auto")) {
		char ddir[512];
		if (find_debugfs_dir(ddir, sizeof(ddir), dbg_override) == 0) {
			char p[544];
			snprintf(p, sizeof(p), "%s/bob_raw", ddir);
			rc = read_exact_file(p, raw, sizeof(raw), &raw_len);
		}
		if (rc < 0 && access(BOB_OVERRIDE_PATH, R_OK) == 0)
			rc = read_exact_file(BOB_OVERRIDE_PATH, raw, sizeof(raw), &raw_len);
		if (rc < 0 && access(BOB_FIRMWARE_PATH, R_OK) == 0)
			rc = read_exact_file(BOB_FIRMWARE_PATH, raw, sizeof(raw), &raw_len);
	} else if (!strcmp(spec, "live")) {
		char ddir[512], p[544];
		if (find_debugfs_dir(ddir, sizeof(ddir), dbg_override) < 0)
			return -ENOENT;
		snprintf(p, sizeof(p), "%s/bob_raw", ddir);
		rc = read_exact_file(p, raw, sizeof(raw), &raw_len);
	} else if (!strcmp(spec, "override")) {
		rc = read_exact_file(BOB_OVERRIDE_PATH, raw, sizeof(raw), &raw_len);
	} else if (!strcmp(spec, "firmware")) {
		rc = read_exact_file(BOB_FIRMWARE_PATH, raw, sizeof(raw), &raw_len);
	} else if (!strncmp(spec, "misc:", 5) || !strcmp(spec, "misc")) {
		char mtd[64];
		const char *path = !strncmp(spec, "misc:", 5) ? spec + 5 : NULL;
		if (!path) {
			if (find_misc_mtd(mtd, sizeof(mtd)) < 0)
				return -ENOENT;
			path = mtd;
		}
		int fd = open(path, O_RDONLY);
		if (fd < 0) return -errno;
		if (lseek(fd, (off_t)MISC_BOB_OFFSET, SEEK_SET) == (off_t)-1) {
			int e = errno; close(fd); return -e;
		}
		ssize_t n = read(fd, raw, BOB_CANONICAL_LEN);
		close(fd);
		if (n <= 0) return n < 0 ? -errno : -EIO;
		raw_len = (size_t)n;
		rc = 0;
	} else {
		rc = read_exact_file(spec, raw, sizeof(raw), &raw_len);
	}

	if (rc < 0)
		return rc;
	return xc_bob_normalize(raw, raw_len, norm_out, BOB_MAX_SIZE, norm_len, meta);
}

static int apply_live_bob(const uint8_t *norm, size_t len, const char *dbg_override)
{
	char ddir[512], p[544];
	if (find_debugfs_dir(ddir, sizeof(ddir), dbg_override) < 0) {
		fprintf(stderr, "xc220-bob: EN7571 debugfs bob_raw not found\n");
		return -ENOENT;
	}
	snprintf(p, sizeof(p), "%s/bob_raw", ddir);
	int fd = open(p, O_WRONLY);
	if (fd < 0) {
		int e = errno;
		fprintf(stderr, "xc220-bob: open(%s): %s\n", p, strerror(e));
		return -e;
	}
	ssize_t n = write(fd, norm, len);
	int e = errno;
	close(fd);
	if (n != (ssize_t)len) {
		fprintf(stderr, "xc220-bob: write(%s) failed: %s\n", p, strerror(e));
		return n < 0 ? -e : -EIO;
	}
	return 0;
}

static int trigger_debugfs_bool(const char *dbg_override, const char *leaf)
{
	char ddir[512], p[544];
	if (find_debugfs_dir(ddir, sizeof(ddir), dbg_override) < 0) {
		fprintf(stderr, "xc220-bob: debugfs dir not found for %s\n", leaf);
		return -ENOENT;
	}
	snprintf(p, sizeof(p), "%s/%s", ddir, leaf);
	int fd = open(p, O_WRONLY);
	if (fd < 0) {
		int e = errno;
		fprintf(stderr, "xc220-bob: open(%s): %s\n", p, strerror(e));
		return -e;
	}
	ssize_t n = write(fd, "1\n", 2);
	int e = errno;
	close(fd);
	return n == 2 ? 0 : (n < 0 ? -e : -EIO);
}

static int read_live_pwradc(const char *dbg_override, uint16_t *pwradc_out)
{
	char ddir[512], p[544];
	if (find_debugfs_dir(ddir, sizeof(ddir), dbg_override) < 0)
		return -ENOENT;
	snprintf(p, sizeof(p), "%s/diag", ddir);
	FILE *fp = fopen(p, "r");
	if (!fp)
		return -errno;
	char line[256];
	int found = 0;
	while (fgets(line, sizeof(line), fp)) {
		unsigned val = 0;
		if (sscanf(line, "pwradc: 0x%x", &val) == 1) {
			*pwradc_out = (uint16_t)(val & 0xffffu);
			found = 1;
			break;
		}
	}
	fclose(fp);
	return found ? 0 : -ENODATA;
}

static int read_first_line(const char *path, char *buf, size_t sz)
{
	FILE *fp = fopen(path, "r");
	if (!fp) return -1;
	if (!fgets(buf, (int)sz, fp)) { fclose(fp); return -1; }
	fclose(fp);
	size_t l = strlen(buf);
	while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r'))
		buf[--l] = '\0';
	return 0;
}

static int cmd_diag(int as_json, const char *dbg_override)
{
	char ddir[512] = "", diag_buf[4096] = "";
	int has_dbg = (find_debugfs_dir(ddir, sizeof(ddir), dbg_override) == 0);
	if (has_dbg) {
		char p[544];
		size_t got = 0;
		snprintf(p, sizeof(p), "%s/diag", ddir);
		if (read_exact_file(p, (uint8_t *)diag_buf, sizeof(diag_buf) - 1, &got) == 0)
			diag_buf[got] = '\0';
	}

	uint8_t bob[BOB_MAX_SIZE];
	size_t blen = 0;
	bob_meta_t meta;
	memset(&meta, 0, sizeof(meta));
	int has_bob = (load_bob_source("auto", dbg_override, bob, &blen, &meta) == 0);

	char fe_valid[32] = "-", fe_src[32] = "-", fe_proto[32] = "-", fe_magic[32] = "-";
	const char *fe_roots[2] = { "/sys/class/bob", "/sys/class/optical_frontend" };
	for (int ri = 0; ri < 2; ri++) {
		DIR *fed = opendir(fe_roots[ri]);
		if (!fed) continue;
		int found = 0;
		struct dirent *de;
		while ((de = readdir(fed)) != NULL) {
			if (de->d_name[0] == '.') continue;
			char base[300], p[360];
			snprintf(base, sizeof(base), "%s/%s", fe_roots[ri], de->d_name);
			snprintf(p, sizeof(p), "%s/bob/valid", base); if (read_first_line(p, fe_valid, sizeof(fe_valid)) != 0) { snprintf(p, sizeof(p), "%s/valid", base); read_first_line(p, fe_valid, sizeof(fe_valid)); }
			snprintf(p, sizeof(p), "%s/bob/source", base); if (read_first_line(p, fe_src, sizeof(fe_src)) != 0) { snprintf(p, sizeof(p), "%s/source", base); read_first_line(p, fe_src, sizeof(fe_src)); }
			snprintf(p, sizeof(p), "%s/mode", base); if (read_first_line(p, fe_proto, sizeof(fe_proto)) != 0) { snprintf(p, sizeof(p), "%s/protocol", base); read_first_line(p, fe_proto, sizeof(fe_proto)); }
			snprintf(p, sizeof(p), "%s/bob/magic", base); if (read_first_line(p, fe_magic, sizeof(fe_magic)) != 0) { snprintf(p, sizeof(p), "%s/magic", base); read_first_line(p, fe_magic, sizeof(fe_magic)); }
			found = 1;
			break;
		}
		closedir(fed);
		if (found) break;
	}

	char temp_s[32] = "", vcc_s[32] = "", bias_s[32] = "", tx_s[32] = "", rx_s[32] = "";
	DIR *hmd = opendir("/sys/class/hwmon");
	if (hmd) {
		struct dirent *de;
		while ((de = readdir(hmd)) != NULL) {
			if (de->d_name[0] == '.') continue;
			char name[64] = "", p[360];
			snprintf(p, sizeof(p), "/sys/class/hwmon/%s/name", de->d_name);
			if (read_first_line(p, name, sizeof(name)) == 0 && strstr(name, "en7571")) {
				snprintf(p, sizeof(p), "/sys/class/hwmon/%s/temp1_input", de->d_name); read_first_line(p, temp_s, sizeof(temp_s));
				snprintf(p, sizeof(p), "/sys/class/hwmon/%s/in0_input", de->d_name); read_first_line(p, vcc_s, sizeof(vcc_s));
				snprintf(p, sizeof(p), "/sys/class/hwmon/%s/curr1_input", de->d_name); read_first_line(p, bias_s, sizeof(bias_s));
				snprintf(p, sizeof(p), "/sys/class/hwmon/%s/power1_input", de->d_name); read_first_line(p, tx_s, sizeof(tx_s));
				snprintf(p, sizeof(p), "/sys/class/hwmon/%s/power2_input", de->d_name); read_first_line(p, rx_s, sizeof(rx_s));
				break;
			}
		}
		closedir(hmd);
	}

	int has_override = (access(BOB_OVERRIDE_PATH, R_OK) == 0);
	if (as_json) {
		printf("{\"debugfs_dir\":\"%s\",\"debugfs_found\":%s,\"override_present\":%s,"
		       "\"frontend\":{\"valid\":\"%s\",\"source\":\"%s\",\"protocol\":\"%s\",\"magic\":\"%s\"},"
		       "\"hwmon\":{\"temp_mc\":\"%s\",\"vcc_mv\":\"%s\",\"bias_ma\":\"%s\",\"tx_uw\":\"%s\",\"rx_uw\":\"%s\"},"
		       "\"bob_loaded\":%s,\"bob_magic\":\"0x%08x\",\"bob_profile\":\"%s\"}\n",
		       ddir, has_dbg ? "true" : "false", has_override ? "true" : "false",
		       fe_valid, fe_src, fe_proto, fe_magic,
		       temp_s, vcc_s, bias_s, tx_s, rx_s,
		       has_bob ? "true" : "false", meta.magic, bob_profile_str(meta.profile));
		return 0;
	}

	printf("EN7571 BoB Diagnostics\n");
	printf("  debugfs:     %s\n", has_dbg ? ddir : "not present");
	printf("  override:    %s (%s)\n", has_override ? "present" : "none", BOB_OVERRIDE_PATH);
	printf("  frontend:    valid=%s source=%s protocol=%s magic=%s\n",
	       fe_valid, fe_src, fe_proto, fe_magic);
	printf("  hwmon:       temp=%s mC  vcc=%s mV  bias=%s mA  tx=%s uW  rx=%s uW\n",
	       temp_s[0] ? temp_s : "-", vcc_s[0] ? vcc_s : "-", bias_s[0] ? bias_s : "-",
	       tx_s[0] ? tx_s : "-", rx_s[0] ? rx_s : "-");
	if (has_bob) {
		uint32_t w0 = get_le32(bob + 0x000);
		uint32_t w4 = get_le32(bob + 0x004);
		printf("  active BoB:  magic=0x%08x (%s) Iav=0x%03x Imod=0x%03x Pav=0x%03x P1=0x%03x\n",
		       meta.magic, bob_profile_str(meta.profile),
		       (w0 >> 16) & 0xfffu, w0 & 0xfffu, (w4 >> 16) & 0xfffu, w4 & 0x3ffu);
	}
	if (diag_buf[0])
		printf("--- debugfs diag ---\n%s", diag_buf);
	return 0;
}

static int cmd_flash_misc(const char *bob_path, const char *backup_path,
			  int confirm, const char *mtd_override)
{
	if (!bob_path || !backup_path || !confirm) {
		fprintf(stderr,
			"xc220-bob flash-misc REFUSED: requires --bob <file> --backup <file> --confirm\n");
		return 1;
	}

	uint8_t raw_bob[BOB_MAX_SIZE], norm_bob[BOB_MAX_SIZE];
	size_t raw_len = 0, norm_len = 0;
	bob_meta_t meta;
	if (read_exact_file(bob_path, raw_bob, sizeof(raw_bob), &raw_len) < 0 ||
	    xc_bob_normalize(raw_bob, raw_len, norm_bob, sizeof(norm_bob), &norm_len, &meta) < 0) {
		fprintf(stderr, "xc220-bob: invalid BoB image '%s'\n", bob_path);
		return 1;
	}

	char mtd[64];
	if (mtd_override && mtd_override[0]) {
		snprintf(mtd, sizeof(mtd), "%s", mtd_override);
	} else if (find_misc_mtd(mtd, sizeof(mtd)) < 0) {
		fprintf(stderr, "xc220-bob: misc MTD partition not found in /proc/mtd\n");
		return 1;
	}

	uint8_t *misc = malloc(MISC_TOTAL_SIZE);
	uint8_t *verify = malloc(MISC_ERASEBLOCK_SZ);
	if (!misc || !verify) {
		free(misc); free(verify);
		return 1;
	}

	size_t got = 0;
	if (read_exact_file(mtd, misc, MISC_TOTAL_SIZE, &got) < 0 || got != MISC_TOTAL_SIZE) {
		fprintf(stderr, "xc220-bob: failed reading full 768 KiB misc from %s (got %zu)\n",
			mtd, got);
		free(misc); free(verify);
		return 1;
	}

	if (write_atomic_file(backup_path, misc, MISC_TOTAL_SIZE) < 0) {
		fprintf(stderr, "xc220-bob: failed writing mandatory backup '%s'\n", backup_path);
		free(misc); free(verify);
		return 1;
	}
	struct stat st;
	if (stat(backup_path, &st) < 0 || (size_t)st.st_size != MISC_TOTAL_SIZE) {
		fprintf(stderr, "xc220-bob: backup verification failed for '%s'\n", backup_path);
		free(misc); free(verify);
		return 1;
	}
	printf("Saved and verified 768 KiB misc backup at %s\n", backup_path);

	int fd = open(mtd, O_RDWR);
	if (fd < 0) {
		int e = errno;
		fprintf(stderr,
			"xc220-bob: cannot open %s for writing (%s).\n"
			"  misc is read-only; in DTS by default for SPI NOR safety.\n"
			"  Recommended safe persistent flow:\n"
			"    xc220-bob apply-live %s --save-override\n",
			mtd, strerror(e), bob_path);
		free(misc); free(verify);
		return 1;
	}

	if (xc_bob_patch_misc_buffer(misc, MISC_TOTAL_SIZE, norm_bob, norm_len) < 0) {
		close(fd); free(misc); free(verify);
		return 1;
	}

	struct erase_info_user ei;
	ei.start = MISC_BOB_OFFSET;
	ei.length = MISC_ERASEBLOCK_SZ;
	if (ioctl(fd, MEMERASE, &ei) < 0) {
		perror("MEMERASE misc BoB eraseblock");
		close(fd); free(misc); free(verify);
		return 1;
	}

	if (lseek(fd, (off_t)MISC_BOB_OFFSET, SEEK_SET) == (off_t)-1) {
		perror("lseek misc write");
		close(fd); free(misc); free(verify);
		return 1;
	}
	size_t woff = 0;
	while (woff < MISC_ERASEBLOCK_SZ) {
		ssize_t n = write(fd, misc + MISC_BOB_OFFSET + woff, MISC_ERASEBLOCK_SZ - woff);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) {
			perror("write misc eraseblock");
			close(fd); free(misc); free(verify);
			return 1;
		}
		woff += (size_t)n;
	}
	fsync(fd);

	if (lseek(fd, (off_t)MISC_BOB_OFFSET, SEEK_SET) == (off_t)-1) {
		perror("lseek misc verify");
		close(fd); free(misc); free(verify);
		return 1;
	}
	size_t roff = 0;
	while (roff < MISC_ERASEBLOCK_SZ) {
		ssize_t n = read(fd, verify + roff, MISC_ERASEBLOCK_SZ - roff);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		roff += (size_t)n;
	}
	close(fd);

	if (roff != MISC_ERASEBLOCK_SZ ||
	    memcmp(verify, misc + MISC_BOB_OFFSET, MISC_ERASEBLOCK_SZ) != 0) {
		fprintf(stderr, "xc220-bob: FLASH VERIFY FAILED! Restore backup: %s\n", backup_path);
		free(misc); free(verify);
		return 1;
	}

	free(misc);
	free(verify);
	printf("Flashed and verified 64 KiB BoB eraseblock (0x10000..0x20000) on %s (magic=0x%08x)\n",
	       mtd, meta.magic);
	return 0;
}

static void usage(void)
{
	fprintf(stderr,
		"Usage: xc220-bob [--json] [--debugfs-dir <dir>] <cmd> [args]\n"
		"  dump [--live|--file <p>|--misc [<mtd>]]\n"
		"  diff <srcA> <srcB>\n"
		"  diag\n"
		"  set [--in <src>] [--out <dst>] [--apply-live] [--save-override] <k=v ...>\n"
		"  cal-tx [--in <src>] --dbm <val> [--pwradc <u16>] [--out <dst>] [--apply-live] [--save-override]\n"
		"  cal-rx [--in <src>] [--p1 <dbm[:rssi]>] [--p2 <dbm[:rssi]>] [--p3 <dbm[:rssi]>] [--alg <n>] [--out <dst>] [--apply-live] [--save-override]\n"
		"  apply-live <file> [--save-override]\n"
		"  clear-override\n"
		"  tx-cal | tx-rearm\n"
		"  patch-misc --in-misc <file> --bob <file> --out-misc <file>\n"
		"  flash-misc --bob <file> --backup <file> --confirm [--mtd <dev>]\n");
}

int main(int argc, char **argv)
{
	int as_json = 0;
	const char *dbg_override = NULL;
	int argi = 1;

	while (argi < argc && argv[argi][0] == '-') {
		if (!strcmp(argv[argi], "--json")) {
			as_json = 1;
			argi++;
		} else if (!strcmp(argv[argi], "--debugfs-dir") && argi + 1 < argc) {
			dbg_override = argv[argi + 1];
			argi += 2;
		} else {
			break;
		}
	}

	if (argi >= argc) {
		usage();
		return 1;
	}

	const char *cmd = argv[argi++];

	if (!strcmp(cmd, "dump")) {
		const char *src = "auto";
		static char mspec[300];
		for (int i = argi; i < argc; i++) {
			if (!strcmp(argv[i], "--live")) src = "live";
			else if (!strcmp(argv[i], "--file") && i + 1 < argc) src = argv[++i];
			else if (!strcmp(argv[i], "--misc")) {
				if (i + 1 < argc && argv[i + 1][0] != '-') {
					snprintf(mspec, sizeof(mspec), "misc:%s", argv[++i]);
					src = mspec;
				} else {
					src = "misc";
				}
			}
		}
		uint8_t norm[BOB_MAX_SIZE];
		size_t nlen = 0;
		bob_meta_t meta;
		if (load_bob_source(src, dbg_override, norm, &nlen, &meta) < 0) {
			fprintf(stderr, "xc220-bob: failed loading BoB source '%s'\n", src);
			return 1;
		}
		if (as_json) xc_bob_dump_json(norm, nlen, &meta, stdout);
		else xc_bob_dump_text(norm, nlen, &meta, stdout);
		return 0;
	}

	if (!strcmp(cmd, "diff")) {
		if (argi + 1 >= argc) { usage(); return 1; }
		uint8_t a[BOB_MAX_SIZE], b[BOB_MAX_SIZE];
		size_t alen = 0, blen = 0;
		bob_meta_t ma, mb;
		if (load_bob_source(argv[argi], dbg_override, a, &alen, &ma) < 0 ||
		    load_bob_source(argv[argi + 1], dbg_override, b, &blen, &mb) < 0) {
			fprintf(stderr, "xc220-bob: failed loading diff inputs\n");
			return 1;
		}
		int diffs = 0;
		if (as_json) printf("{\"diffs\":[");
		for (size_t off = 0; off < BOB_CANONICAL_LEN; off += 4u) {
			uint32_t wa = get_le32(a + off);
			uint32_t wb = get_le32(b + off);
			if (wa == wb) continue;
			char da[160], db[160];
			format_word_meaning((uint32_t)off, wa, da, sizeof(da));
			format_word_meaning((uint32_t)off, wb, db, sizeof(db));
			if (as_json) {
				printf("%s{\"offset\":\"0x%03zx\",\"name\":\"%s\","
				       "\"a\":\"0x%08x\",\"a_decoded\":\"%s\","
				       "\"b\":\"0x%08x\",\"b_decoded\":\"%s\"}",
				       diffs ? "," : "", off, word_name((uint32_t)off),
				       wa, da, wb, db);
			} else {
				printf("0x%03zx %-14s A=0x%08x (%s)  ->  B=0x%08x (%s)\n",
				       off, word_name((uint32_t)off), wa, da, wb, db);
			}
			diffs++;
		}
		if (as_json) printf("],\"count\":%d}\n", diffs);
		else if (diffs == 0) printf("No differences (%u bytes identical).\n", BOB_CANONICAL_LEN);
		return 0;
	}

	if (!strcmp(cmd, "diag"))
		return cmd_diag(as_json, dbg_override);

	if (!strcmp(cmd, "set")) {
		const char *in_src = "auto", *out_path = NULL;
		int do_live = 0, do_save = 0;
		const char *kvs[128];
		int nkv = 0;
		for (int i = argi; i < argc; i++) {
			if (!strcmp(argv[i], "--in") && i + 1 < argc) in_src = argv[++i];
			else if (!strcmp(argv[i], "--out") && i + 1 < argc) out_path = argv[++i];
			else if (!strcmp(argv[i], "--apply-live")) do_live = 1;
			else if (!strcmp(argv[i], "--save-override")) do_save = 1;
			else if (nkv < 128) kvs[nkv++] = argv[i];
		}
		if (nkv == 0) { usage(); return 1; }
		uint8_t norm[BOB_MAX_SIZE];
		size_t nlen = 0;
		bob_meta_t meta;
		if (load_bob_source(in_src, dbg_override, norm, &nlen, &meta) < 0) {
			fprintf(stderr, "xc220-bob: failed loading '%s'\n", in_src);
			return 1;
		}
		char err[160];
		for (int i = 0; i < nkv; i++) {
			if (xc_bob_set_kv(norm, nlen, kvs[i], err, sizeof(err)) < 0) {
				fprintf(stderr, "xc220-bob: %s\n", err);
				return 1;
			}
		}
		if (xc_bob_normalize(norm, nlen, norm, sizeof(norm), &nlen, &meta) < 0) {
			fprintf(stderr, "xc220-bob: post-edit validation failed\n");
			return 1;
		}
		if (out_path && write_atomic_file(out_path, norm, nlen) < 0) {
			fprintf(stderr, "xc220-bob: failed writing '%s'\n", out_path);
			return 1;
		}
		if (do_save && write_atomic_file(BOB_OVERRIDE_PATH, norm, nlen) < 0) {
			fprintf(stderr, "xc220-bob: failed saving %s\n", BOB_OVERRIDE_PATH);
			return 1;
		}
		if (do_live && apply_live_bob(norm, nlen, dbg_override) < 0)
			return 1;
		if (as_json) printf("{\"ok\":true,\"magic\":\"0x%08x\",\"applied_live\":%s,\"saved_override\":%s}\n",
				    meta.magic, do_live ? "true" : "false", do_save ? "true" : "false");
		else printf("Updated %d field(s); magic=0x%08x\n", nkv, meta.magic);
		return 0;
	}

	if (!strcmp(cmd, "cal-tx")) {
		const char *in_src = "auto", *out_path = NULL;
		int has_dbm = 0, has_adc = 0, do_live = 0, do_save = 0;
		double dbm = 0.0;
		uint16_t pwradc = 0;
		for (int i = argi; i < argc; i++) {
			if (!strcmp(argv[i], "--in") && i + 1 < argc) in_src = argv[++i];
			else if (!strcmp(argv[i], "--out") && i + 1 < argc) out_path = argv[++i];
			else if (!strcmp(argv[i], "--dbm") && i + 1 < argc) { dbm = strtod(argv[++i], NULL); has_dbm = 1; }
			else if (!strcmp(argv[i], "--pwradc") && i + 1 < argc) { pwradc = (uint16_t)strtoul(argv[++i], NULL, 0); has_adc = 1; }
			else if (!strcmp(argv[i], "--apply-live")) do_live = 1;
			else if (!strcmp(argv[i], "--save-override")) do_save = 1;
		}
		if (!has_dbm) { usage(); return 1; }
		if (!has_adc && read_live_pwradc(dbg_override, &pwradc) < 0) {
			fprintf(stderr, "xc220-bob: --pwradc required when live debugfs diag is unavailable\n");
			return 1;
		}
		uint8_t norm[BOB_MAX_SIZE];
		size_t nlen = 0;
		bob_meta_t meta;
		if (load_bob_source(in_src, dbg_override, norm, &nlen, &meta) < 0) {
			fprintf(stderr, "xc220-bob: failed loading '%s'\n", in_src);
			return 1;
		}
		uint16_t mw100 = xc_bob_tx_dbm_to_mw100(dbm);
		put_le32(norm + 0x040, ((uint32_t)mw100 << 16) | (uint32_t)pwradc);
		if (out_path && write_atomic_file(out_path, norm, nlen) < 0) {
			fprintf(stderr, "xc220-bob: failed writing '%s'\n", out_path);
			return 1;
		}
		if (do_save && write_atomic_file(BOB_OVERRIDE_PATH, norm, nlen) < 0) {
			fprintf(stderr, "xc220-bob: failed saving %s\n", BOB_OVERRIDE_PATH);
			return 1;
		}
		if (do_live && apply_live_bob(norm, nlen, dbg_override) < 0) return 1;
		if (as_json) printf("{\"ok\":true,\"tx_dbm\":%.2f,\"mw100\":%u,\"pwradc\":%u}\n",
				    dbm, mw100, pwradc);
		else printf("Calibrated TX P1: %.2f dBm -> mw100=%u, PWRADC=%u (0x%08x)\n",
			    dbm, mw100, pwradc, get_le32(norm + 0x040));
		return 0;
	}

	if (!strcmp(cmd, "cal-rx")) {
		const char *in_src = "auto", *out_path = NULL;
		const char *pstr[3] = { NULL, NULL, NULL };
		int do_live = 0, do_save = 0, has_alg = 0;
		uint32_t alg = 0;
		for (int i = argi; i < argc; i++) {
			if (!strcmp(argv[i], "--in") && i + 1 < argc) in_src = argv[++i];
			else if (!strcmp(argv[i], "--out") && i + 1 < argc) out_path = argv[++i];
			else if (!strcmp(argv[i], "--p1") && i + 1 < argc) pstr[0] = argv[++i];
			else if (!strcmp(argv[i], "--p2") && i + 1 < argc) pstr[1] = argv[++i];
			else if (!strcmp(argv[i], "--p3") && i + 1 < argc) pstr[2] = argv[++i];
			else if (!strcmp(argv[i], "--alg") && i + 1 < argc) { alg = (uint32_t)strtoul(argv[++i], NULL, 0); has_alg = 1; }
			else if (!strcmp(argv[i], "--apply-live")) do_live = 1;
			else if (!strcmp(argv[i], "--save-override")) do_save = 1;
		}
		if (!pstr[0] && !pstr[1] && !pstr[2] && !has_alg) { usage(); return 1; }
		uint8_t norm[BOB_MAX_SIZE];
		size_t nlen = 0;
		bob_meta_t meta;
		if (load_bob_source(in_src, dbg_override, norm, &nlen, &meta) < 0) {
			fprintf(stderr, "xc220-bob: failed loading '%s'\n", in_src);
			return 1;
		}
		for (int k = 0; k < 3; k++) {
			if (!pstr[k]) continue;
			double dbm = 0.0;
			unsigned rssi = 0;
			if (sscanf(pstr[k], "%lf:%u", &dbm, &rssi) != 2 &&
			    sscanf(pstr[k], "%lf:0x%x", &dbm, &rssi) != 2) {
				fprintf(stderr, "xc220-bob: expect --p%d <dbm>:<rssi>\n", k + 1);
				return 1;
			}
			uint16_t uw100 = xc_bob_rx_dbm_to_uw100(dbm);
			put_le32(norm + 0x050 + (size_t)k * 4u, ((uint32_t)uw100 << 16) | (rssi & 0xffffu));
		}
		if (has_alg)
			put_le32(norm + 0x05c, alg);
		if (out_path && write_atomic_file(out_path, norm, nlen) < 0) {
			fprintf(stderr, "xc220-bob: failed writing '%s'\n", out_path);
			return 1;
		}
		if (do_save && write_atomic_file(BOB_OVERRIDE_PATH, norm, nlen) < 0) {
			fprintf(stderr, "xc220-bob: failed saving %s\n", BOB_OVERRIDE_PATH);
			return 1;
		}
		if (do_live && apply_live_bob(norm, nlen, dbg_override) < 0) return 1;
		if (as_json) printf("{\"ok\":true,\"rx_words\":[\"0x%08x\",\"0x%08x\",\"0x%08x\"]}\n",
				    get_le32(norm + 0x050), get_le32(norm + 0x054), get_le32(norm + 0x058));
		else printf("Calibrated RX P1=0x%08x P2=0x%08x P3=0x%08x\n",
			    get_le32(norm + 0x050), get_le32(norm + 0x054), get_le32(norm + 0x058));
		return 0;
	}

	if (!strcmp(cmd, "apply-live")) {
		if (argi >= argc) { usage(); return 1; }
		const char *file = argv[argi++];
		int do_save = (argi < argc && !strcmp(argv[argi], "--save-override"));
		uint8_t norm[BOB_MAX_SIZE];
		size_t nlen = 0;
		bob_meta_t meta;
		if (load_bob_source(file, dbg_override, norm, &nlen, &meta) < 0) {
			fprintf(stderr, "xc220-bob: invalid BoB file '%s'\n", file);
			return 1;
		}
		if (do_save && write_atomic_file(BOB_OVERRIDE_PATH, norm, nlen) < 0) {
			fprintf(stderr, "xc220-bob: failed saving %s\n", BOB_OVERRIDE_PATH);
			return 1;
		}
		if (apply_live_bob(norm, nlen, dbg_override) < 0)
			return 1;
		if (as_json) printf("{\"ok\":true,\"magic\":\"0x%08x\",\"saved_override\":%s}\n",
				    meta.magic, do_save ? "true" : "false");
		else printf("Applied live BoB (%zu bytes, magic=0x%08x)%s\n",
			    nlen, meta.magic, do_save ? " + saved override" : "");
		return 0;
	}

	if (!strcmp(cmd, "clear-override")) {
		unlink(BOB_OVERRIDE_PATH);
		if (as_json) printf("{\"ok\":true,\"removed\":\"%s\"}\n", BOB_OVERRIDE_PATH);
		else printf("Removed %s (reboot or apply-live firmware to revert)\n", BOB_OVERRIDE_PATH);
		return 0;
	}

	if (!strcmp(cmd, "tx-cal")) {
		int rc = trigger_debugfs_bool(dbg_override, "tx_timing_cal");
		if (as_json) printf("{\"ok\":%s}\n", rc == 0 ? "true" : "false");
		return rc == 0 ? 0 : 1;
	}

	if (!strcmp(cmd, "tx-rearm")) {
		int rc = trigger_debugfs_bool(dbg_override, "tx_rearm");
		if (as_json) printf("{\"ok\":%s}\n", rc == 0 ? "true" : "false");
		return rc == 0 ? 0 : 1;
	}

	if (!strcmp(cmd, "patch-misc")) {
		const char *in_misc = NULL, *bob_path = NULL, *out_misc = NULL;
		for (int i = argi; i < argc; i++) {
			if (!strcmp(argv[i], "--in-misc") && i + 1 < argc) in_misc = argv[++i];
			else if (!strcmp(argv[i], "--bob") && i + 1 < argc) bob_path = argv[++i];
			else if (!strcmp(argv[i], "--out-misc") && i + 1 < argc) out_misc = argv[++i];
		}
		if (!in_misc || !bob_path || !out_misc) { usage(); return 1; }
		uint8_t *misc = malloc(MISC_TOTAL_SIZE);
		uint8_t raw_bob[BOB_MAX_SIZE], norm_bob[BOB_MAX_SIZE];
		size_t mlen = 0, blen = 0, nlen = 0;
		bob_meta_t meta;
		if (!misc) return 1;
		if (read_exact_file(in_misc, misc, MISC_TOTAL_SIZE, &mlen) < 0 || mlen != MISC_TOTAL_SIZE) {
			fprintf(stderr, "xc220-bob: --in-misc must be exact 768 KiB (%u bytes)\n", MISC_TOTAL_SIZE);
			free(misc); return 1;
		}
		if (read_exact_file(bob_path, raw_bob, sizeof(raw_bob), &blen) < 0 ||
		    xc_bob_normalize(raw_bob, blen, norm_bob, sizeof(norm_bob), &nlen, &meta) < 0) {
			fprintf(stderr, "xc220-bob: invalid --bob '%s'\n", bob_path);
			free(misc); return 1;
		}
		if (xc_bob_patch_misc_buffer(misc, mlen, norm_bob, nlen) < 0 ||
		    write_atomic_file(out_misc, misc, MISC_TOTAL_SIZE) < 0) {
			free(misc); return 1;
		}
		free(misc);
		printf("Patched %s -> %s (BoB 0x10000..0x10200, magic=0x%08x)\n",
		       in_misc, out_misc, meta.magic);
		return 0;
	}

	if (!strcmp(cmd, "flash-misc")) {
		const char *bob_path = NULL, *bkp = NULL, *mtd = NULL;
		int confirm = 0;
		for (int i = argi; i < argc; i++) {
			if (!strcmp(argv[i], "--bob") && i + 1 < argc) bob_path = argv[++i];
			else if (!strcmp(argv[i], "--backup") && i + 1 < argc) bkp = argv[++i];
			else if (!strcmp(argv[i], "--mtd") && i + 1 < argc) mtd = argv[++i];
			else if (!strcmp(argv[i], "--confirm")) confirm = 1;
		}
		return cmd_flash_misc(bob_path, bkp, confirm, mtd);
	}

	usage();
	return 1;
}
#endif /* XC220_UNIT_TEST */
