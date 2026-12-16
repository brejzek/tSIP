#ifndef TSIP_CORE_H
#define TSIP_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TSIP_CORE_API_VERSION 4

typedef struct tsip_core tsip_core_t;

typedef enum tsip_transport {
	TSIP_TRANSPORT_UDP = 0,
	TSIP_TRANSPORT_TCP = 1,
	TSIP_TRANSPORT_TLS = 2
} tsip_transport_t;

typedef enum tsip_media_enc {
	TSIP_MEDIA_ENC_NONE = 0,
	TSIP_MEDIA_ENC_SRTP_OPTIONAL = 1,
	TSIP_MEDIA_ENC_SRTP_MANDATORY = 2
} tsip_media_enc_t;

typedef enum tsip_app_state {
	TSIP_APP_UNKNOWN = 0,
	TSIP_APP_STARTED,
	TSIP_APP_INIT_FAILED,
	TSIP_APP_START_FAILED,
	TSIP_APP_STOPPED
} tsip_app_state_t;

typedef enum tsip_reg_state {
	TSIP_REG_UNREGISTER_OK = 0,
	TSIP_REG_REGISTERING,
	TSIP_REG_REGISTER_OK,
	TSIP_REG_REGISTER_FAIL,
	TSIP_REG_UNREGISTERING,
	TSIP_REG_UNREGISTER_FAIL
} tsip_reg_state_t;

typedef enum tsip_blf_state {
	TSIP_BLF_UNKNOWN = 0,     /* not subscribed / unavailable */
	TSIP_BLF_TERMINATED = 1,  /* idle / available */
	TSIP_BLF_EARLY = 2,       /* ringing */
	TSIP_BLF_CONFIRMED = 3,   /* busy / in-call */
	TSIP_BLF_OFFLINE = 4      /* offline / closed via presence or disconnected */
} tsip_blf_state_t;

typedef enum tsip_blf_direction {
	TSIP_BLF_DIR_UNKNOWN = 0,
	TSIP_BLF_DIR_INITIATOR = 1,
	TSIP_BLF_DIR_RECIPIENT = 2
} tsip_blf_direction_t;

typedef enum tsip_call_state {
	TSIP_CALL_CLOSED = 0,
	TSIP_CALL_INCOMING,
	TSIP_CALL_OUTGOING,
	TSIP_CALL_TRYING,
	TSIP_CALL_RINGING,
	TSIP_CALL_PROGRESS,
	TSIP_CALL_ESTABLISHED,
	TSIP_CALL_TRANSFER,
	TSIP_CALL_TRANSFER_OOD
} tsip_call_state_t;

typedef enum tsip_call_direction {
	TSIP_CALL_DIR_UNKNOWN = 0,
	TSIP_CALL_DIR_INBOUND = 1,
	TSIP_CALL_DIR_OUTBOUND = 2
} tsip_call_direction_t;

typedef enum tsip_call_disposition {
	TSIP_CALL_DISP_UNKNOWN = 0,
	TSIP_CALL_DISP_ANSWERED = 1,
	TSIP_CALL_DISP_MISSED = 2,
	TSIP_CALL_DISP_DECLINED = 3,
	TSIP_CALL_DISP_CALLER_CANCELED = 4,
	TSIP_CALL_DISP_OUTBOUND_CANCELED = 5,
	TSIP_CALL_DISP_FAILED = 6,
	TSIP_CALL_DISP_ANSWERED_ELSEWHERE = 7
} tsip_call_disposition_t;

typedef enum tsip_transfer_state {
	TSIP_TRANSFER_IN_PROGRESS = 0,
	TSIP_TRANSFER_SUCCEEDED = 1,
	TSIP_TRANSFER_FAILED = 2
} tsip_transfer_state_t;

typedef enum tsip_event_type {
	TSIP_EVENT_APP_STATE = 0,
	TSIP_EVENT_REG_STATE,
	TSIP_EVENT_BLF_STATE,
	TSIP_EVENT_CALL_STATE,
	TSIP_EVENT_LOG,
	TSIP_EVENT_AUDIO_ERROR,
	TSIP_EVENT_TRANSFER_STATE,
	TSIP_EVENT_CALL_DIAGNOSTICS,
	TSIP_EVENT_MWI_STATE
} tsip_event_type_t;

typedef struct tsip_event {
	tsip_event_type_t type;
	union {
		struct {
			tsip_app_state_t state;
			int err_code;
		} app;
		struct {
			int account_id;
			tsip_reg_state_t state;
			int sip_code;
			char reason[128];
		} reg;
		struct {
			int contact_id;
			tsip_blf_state_t state;
			tsip_blf_direction_t direction;
			char remote_identity[128];
			char remote_display[128];
			char extension[64];
		} blf;
		struct {
			uint32_t call_uid;
			int account_id;
			tsip_call_state_t state;
			int sip_code;
			char peer[128];
			char peer_display[128];
			char reason[128];
			tsip_call_direction_t direction;
			tsip_call_disposition_t disposition;
			uint64_t started_utc_ms;
			uint64_t connected_utc_ms;
			uint64_t ended_utc_ms;
		} call;
		struct {
			int level;
			char message[512];
		} log;
		struct {
			uint32_t call_uid;
			int err_code;
			int is_capture;
			char message[256];
		} audio_err;
		struct {
			uint32_t call_uid;
			tsip_transfer_state_t state;
			int sip_code;
			char reason[128];
		} transfer;
		struct {
			uint32_t call_uid;
			char tx_codec[32];
			char rx_codec[32];
			char local_rtp[64];
			char remote_rtp[64];
			uint32_t tx_packets;
			uint32_t rx_packets;
			uint64_t tx_bytes;
			uint64_t rx_bytes;
			int rtcp_valid;
			int rx_lost;
			int tx_lost;
			uint32_t rx_jitter_us;
			uint32_t tx_jitter_us;
			uint32_t jbuf_lost;
			int tx_audio_active;
			int rx_audio_active;
		} diag;
		struct {
			int account_id;
			int supported;         /* 1 = valid MWI data received, 0 = unsupported/failed */
			int messages_waiting;  /* 1 = yes, 0 = no */
			int voice_new;
			int voice_old;
			int voice_urgent_new;
			int voice_urgent_old;
			char account_uri[128];
			char status_text[128];
		} mwi;
	} data;
} tsip_event_t;

typedef void (*tsip_event_callback_t)(const tsip_event_t *ev, void *user_data);

typedef struct tsip_account_config {
	const char *server;         /* e.g. "192.168.1.10" or "pbx.example.com:5060" */
	const char *outbound_proxy; /* optional outbound proxy URI/host; NULL/empty = none */
	const char *user;           /* extension / SIP username */
	const char *auth_user;      /* optional auth username; NULL/empty = same as user */
	const char *password;       /* SIP secret */
	const char *display_name;   /* optional display name */
	tsip_transport_t transport;
	int reg_expires;            /* 0 = no auto-reg, >0 = seconds */
	tsip_media_enc_t media_enc; /* media encryption policy (RTP / SDES-SRTP) */
	const char *tls_ca_file;    /* optional PEM CA file path for private CAs */
} tsip_account_config_t;

typedef struct tsip_blf_config {
	int account_id;
	const char *extension;    /* extension or SIP URI to subscribe */
	int expires;              /* 0 = default (3600) */
} tsip_blf_config_t;

typedef struct tsip_core_config {
	uint32_t api_version;     /* must be TSIP_CORE_API_VERSION */
	const char *user_agent;     /* optional User-Agent string */
	const char *bind_addr;      /* optional local IP:port, NULL = auto default-route IP */
	const char *audio_src_mod;  /* optional audio capture module ("wasapi", "nullaudio"), NULL = platform default */
	const char *audio_play_mod; /* optional audio playback module ("wasapi", "nullaudio"), NULL = platform default */
	const char *audio_src_dev;  /* optional capture device specifier (e.g. "id:..." or friendly name, NULL = default) */
	const char *audio_play_dev; /* optional playback device specifier (e.g. "id:..." or friendly name, NULL = default) */
	const tsip_account_config_t *accounts;
	uint32_t account_count;
	const tsip_blf_config_t *blf_contacts;
	uint32_t blf_count;
	int log_sip;              /* non-zero = log SIP messages (auth headers redacted) */
	tsip_event_callback_t on_event;
	void *user_data;
} tsip_core_config_t;

/** Create core instance. Returns NULL on invalid config/version. */
tsip_core_t *tsip_core_create(const tsip_core_config_t *cfg);

/** Destroy core instance (stops engine if still running). */
void tsip_core_destroy(tsip_core_t *core);

/** Start UA thread and SIP stack asynchronously. */
int tsip_core_start(tsip_core_t *core);

/** Signal UA thread to stop and wait for clean shutdown. */
void tsip_core_stop(tsip_core_t *core);

/** Trigger SIP registration for account_id. */
int tsip_core_register(tsip_core_t *core, int account_id);

/** Trigger SIP unregistration for account_id. */
int tsip_core_unregister(tsip_core_t *core, int account_id);

/** Reset SIP transports and re-register (e.g. after network change). */
int tsip_core_reset_transport(tsip_core_t *core);

/** Place an outgoing call. Returns 0 on queue success; out_call_uid receives assigned UID. */
int tsip_core_dial(tsip_core_t *core, int account_id, const char *target, uint32_t *out_call_uid);

/** Answer an incoming call. */
int tsip_core_answer(tsip_core_t *core, uint32_t call_uid);

/** Hang up or reject a call. */
int tsip_core_hangup(tsip_core_t *core, uint32_t call_uid, int sip_code, const char *reason);

/** Hold (hold != 0) or resume (hold == 0) an active call. */
int tsip_core_hold(tsip_core_t *core, uint32_t call_uid, int hold);

/** Mute (muted != 0) or unmute (muted == 0) the TX audio stream of an active call. */
int tsip_core_mute(tsip_core_t *core, uint32_t call_uid, int muted);

/** Blind transfer (SIP REFER) an active call to target. */
int tsip_core_transfer_blind(tsip_core_t *core, uint32_t call_uid, const char *target);

/** Attended transfer (SIP REFER with Replaces) between two active calls. */
int tsip_core_transfer_attended(tsip_core_t *core, uint32_t call_uid, uint32_t replace_call_uid);

/** Send a single DTMF digit ('0'-'9', '*', '#', 'A'-'D') on an active call. */
int tsip_core_send_dtmf(tsip_core_t *core, uint32_t call_uid, char digit);

/** Update audio capture/playback modules and device specifiers; reopens devices on active calls. */
int tsip_core_set_audio_devices(tsip_core_t *core,
                                const char *src_mod, const char *src_dev,
                                const char *play_mod, const char *play_dev);

/** Enable (enabled != 0) or disable (enabled == 0) verbose SIP message trace logging at runtime. */
int tsip_core_set_sip_trace(tsip_core_t *core, int enabled);

/** Request an asynchronous TSIP_EVENT_CALL_DIAGNOSTICS snapshot for call_uid. */
int tsip_core_request_call_diagnostics(tsip_core_t *core, uint32_t call_uid);

/** Returns 1 if tsip_core was built with OpenSSL 3.x+ TLS and SDES-SRTP support, 0 otherwise. */
int tsip_core_has_tls_srtp(void);

/** Classify call outcome deterministically from direction, answer state, hangup origin, SIP code, and reason. */
tsip_call_disposition_t tsip_core_classify_call_outcome(tsip_call_direction_t dir,
                                                         int ever_established,
                                                         int local_hangup,
                                                         int sip_code,
                                                         const char *reason);

/** Classify call outcome with explicit offered/ringing state so unoffered inbound calls are not marked Missed. */
tsip_call_disposition_t tsip_core_classify_call_outcome_v2(tsip_call_direction_t dir,
                                                            int was_offered,
                                                            int ever_established,
                                                            int local_hangup,
                                                            int sip_code,
                                                            const char *reason);

typedef struct tsip_mwi_info {
	int account_id;
	int supported;
	int messages_waiting;
	int voice_new;
	int voice_old;
	int voice_urgent_new;
	int voice_urgent_old;
	char account_uri[128];
	char status_text[128];
} tsip_mwi_info_t;

/** Parse an RFC 3842 application/simple-message-summary body. Returns 0 on valid parse. */
int tsip_core_parse_mwi_body(const char *body, size_t len, tsip_mwi_info_t *out);

/** Configure MWI message-summary subscription for account_id (mailbox_uri NULL/empty = account AOR). */
int tsip_core_set_mwi_config(tsip_core_t *core, int account_id, int enabled, const char *mailbox_uri);

/** Set call speaker playback volume (0-100%) without reconnecting SIP or changing Windows master volume. */
int tsip_core_set_speaker_volume(tsip_core_t *core, int percent);

/** Scale 16-bit signed PCM samples by percent (0-100%) with clipping protection. */
void tsip_core_scale_pcm16(int16_t *samples, size_t count, int percent);

#ifdef __cplusplus
}
#endif

#endif /* TSIP_CORE_H */
