/**
 * @file dcp_extensions.h
 * @brief DCP-0025 WebXDC (stored ZIP + manifest + self_addr + status updates),
 *        DCP-0026 Peer Channels (Base32 topic + 36B trailer),
 *        DCP-0027 WebRTC Call Signaling (120s state machine + TURN), and
 *        DCP-0028 Locations KML 2.2 generator & parser.
 */
#ifndef DCP_EXTENSIONS_H
#define DCP_EXTENSIONS_H

#include "dcp_types.h"
#include "dcp_crypto.h"
#include "dcp_imf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* DCP-0025: WebXDC Mini-Apps                                                 */
/* -------------------------------------------------------------------------- */

typedef struct dcp_webxdc_manifest {
    char     name[128];
    uint32_t min_api;
    char     source_code_url[256];
    char     request_integration[32];
} dcp_webxdc_manifest_t;

/** Compute DCP-0025 self_addr = lowercase hex SHA-256("<UPPER_FPR>-<mid_no_brackets>"). */
dcp_status_t dcp_webxdc_self_addr(const char *self_fpr_upper, const char *instance_mid, char out_hex[65]);

/** Minimal stored (uncompressed) ZIP writer/reader for .xdc bundles in pure C11. */
typedef struct dcp_zip_entry {
    const char    *name;
    const uint8_t *data;
    size_t         len;
} dcp_zip_entry_t;

dcp_status_t dcp_webxdc_build_zip(const dcp_zip_entry_t *entries, size_t count, dcp_buf_t *out_zip);
dcp_status_t dcp_webxdc_zip_get(const uint8_t *zip, size_t zip_len, const char *path, dcp_buf_t *out_data);
dcp_status_t dcp_webxdc_parse_manifest(const char *toml, dcp_webxdc_manifest_t *out);
dcp_status_t dcp_webxdc_get_index_html(const uint8_t *zip, size_t zip_len, dcp_buf_t *out_html);
dcp_status_t dcp_webxdc_build_status_update(dcp_rng_t *rng, int64_t now, const char *from_addr,
                                            const dcp_keypair_t *from_key, const char *to_addr,
                                            const dcp_keypair_t *to_key, const char *instance_mid,
                                            const char *updates_json, dcp_buf_t *out_rfc5322);

/* -------------------------------------------------------------------------- */
/* DCP-0026: Ephemeral Realtime Peer Channels (Iroh Gossip)                   */
/* -------------------------------------------------------------------------- */

void         dcp_gossip_topic_encode(const uint8_t topic[32], char out_b32[53]);
dcp_status_t dcp_gossip_topic_decode(const char *b32, uint8_t out_topic[32]);
dcp_status_t dcp_gossip_sanitize_node_addr(const char *node_addr_json, dcp_buf_t *out_json);
dcp_status_t dcp_gossip_frame_encode(const uint8_t *payload, size_t len, int32_t *seq_state,
                                     const uint8_t sender_pubkey[32], dcp_buf_t *out_frame);
dcp_status_t dcp_gossip_frame_decode(const uint8_t *frame, size_t frame_len,
                                     dcp_buf_t *out_payload, int32_t *out_seq, uint8_t out_pubkey[32]);

/* -------------------------------------------------------------------------- */
/* DCP-0027: WebRTC Call Signaling                                            */
/* -------------------------------------------------------------------------- */

typedef enum dcp_call_state {
    DCP_CALL_ALERTING = 0,
    DCP_CALL_ACTIVE,
    DCP_CALL_COMPLETED,
    DCP_CALL_MISSED,
    DCP_CALL_DECLINED,
    DCP_CALL_CANCELED
} dcp_call_state_t;

typedef struct dcp_call_record {
    bool             is_incoming;
    int64_t          timestamp_sent;
    int64_t          accepted_ts;
    int64_t          canceled_ts;
    int64_t          ended_ts;
} dcp_call_record_t;

dcp_call_state_t dcp_call_eval_state(const dcp_call_record_t *rec, int64_t now, int64_t *out_duration_sec);
dcp_status_t     dcp_call_format_turn_json(const char *metadata_turn, int64_t now, dcp_buf_t *out_json, int64_t *out_exp);
dcp_status_t     dcp_call_build_offer(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                      const char *to_addr, const dcp_keypair_t *to_key,
                                      const char *sdp_offer, bool has_video, dcp_buf_t *out_rfc5322);
dcp_status_t     dcp_call_build_answer(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                       const char *to_addr, const dcp_keypair_t *to_key,
                                       const char *call_mid, const char *sdp_answer, dcp_buf_t *out_rfc5322);
dcp_status_t     dcp_call_build_ended(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                      const char *to_addr, const dcp_keypair_t *to_key,
                                      const char *call_mid, dcp_buf_t *out_rfc5322);

/* -------------------------------------------------------------------------- */
/* DCP-0028: Locations KML 2.2                                                */
/* -------------------------------------------------------------------------- */

typedef struct dcp_location_point {
    int64_t timestamp;
    double  latitude;
    double  longitude;
    double  accuracy;
    bool    has_accuracy;
} dcp_location_point_t;

dcp_status_t dcp_kml_generate(const dcp_location_point_t *points, size_t count, bool is_poi, dcp_buf_t *out_xml);
dcp_status_t dcp_kml_parse(const char *xml, size_t xml_len, int64_t now,
                           dcp_location_point_t *out_points, size_t max_points, size_t *out_count);
bool         dcp_location_should_send_track(int64_t last_sent, int64_t now);

#ifdef __cplusplus
}
#endif

#endif /* DCP_EXTENSIONS_H */
