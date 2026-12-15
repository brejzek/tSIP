#include <stddef.h>
#include <re_types.h>
#include <re_mod.h>

extern const struct mod_export exports_g711;
extern const struct mod_export exports_g722;
extern const struct mod_export exports_nullaudio;
#ifdef _WIN32
extern const struct mod_export exports_wasapi;
#endif
extern const struct mod_export exports_stun;
extern const struct mod_export exports_presence;
extern const struct mod_export exports_dialog_info;
#if defined(TSIP_HAS_TLS_SRTP) && TSIP_HAS_TLS_SRTP
extern const struct mod_export exports_srtp;
#endif

const struct mod_export *mod_table[] = {
	&exports_g711,
	&exports_g722,
	&exports_nullaudio,
#ifdef _WIN32
	&exports_wasapi,
#endif
	&exports_stun,
	&exports_presence,
	&exports_dialog_info,
#if defined(TSIP_HAS_TLS_SRTP) && TSIP_HAS_TLS_SRTP
	&exports_srtp,
#endif
	NULL
};

/* Call recording (recorder/opusenc) is omitted from Milestone 1 minimal core */
struct auenc_state;
struct audec_state;
struct recorder_st;

struct recorder_st *baresip_recorder_st_from_enc(struct auenc_state *enc)
{
	(void)enc;
	return NULL;
}

struct recorder_st *baresip_recorder_st_from_dec(struct audec_state *dec)
{
	(void)dec;
	return NULL;
}
