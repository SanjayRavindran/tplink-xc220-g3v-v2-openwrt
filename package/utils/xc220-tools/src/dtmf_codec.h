#ifndef XC220_DTMF_CODEC_H
#define XC220_DTMF_CODEC_H

#include <stddef.h>
#include <stdint.h>

#define DTMF_FRAME_SAMPLES 160

typedef struct {
	char last_raw;
	char latched_digit;
	int hit_streak;
	int gap_streak;
} dtmf_detector_t;

/* ITU-T G.711 u-law / A-law */
uint8_t xc_linear2ulaw(int16_t pcm);
int16_t xc_ulaw2linear(uint8_t uval);
uint8_t xc_linear2alaw(int16_t pcm);
int16_t xc_alaw2linear(uint8_t aval);

void xc_pcm_to_g711(const int16_t *pcm, uint8_t *out, size_t samples, int is_alaw);
void xc_g711_to_pcm(const uint8_t *in, int16_t *pcm, size_t samples, int is_alaw);

/* Goertzel DTMF detector (8 kHz, 160-sample / 20 ms chunks) */
void xc_dtmf_init(dtmf_detector_t *det);
/* Returns detected ASCII digit ('0'-'9','*','#','A'-'D') on debounced key-down edge, or '\0'. */
char xc_dtmf_process_frame(dtmf_detector_t *det, const int16_t *samples, size_t count);

/* RFC 1321 MD5 lowercase 32-char hex digest (out must be >= 33 bytes) */
void xc_md5_hex(const void *data, size_t len, char out[33]);

/* RFC 2617 SIP Digest Authorization header value builder */
int xc_sip_build_digest_auth(const char *method,
			     const char *uri,
			     const char *username,
			     const char *password,
			     const char *challenge,
			     uint32_t nc,
			     const char *cnonce,
			     char *out,
			     size_t out_sz);

/* Type-I Caller ID generators (8 kHz signed 16-bit PCM) */
/* Bellcore GR-30-CORE MDMF 1200-baud FSK (1200 Hz mark / 2200 Hz space) */
size_t xc_cid_generate_fsk(const char *number, const char *name, int16_t *out, size_t max_samples);
/* ETSI / India DTMF Caller ID (D<digits>C, 70 ms tone + 70 ms gap) */
size_t xc_cid_generate_dtmf(const char *number, int16_t *out, size_t max_samples);

#endif /* XC220_DTMF_CODEC_H */
