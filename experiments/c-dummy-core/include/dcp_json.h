/**
 * @file dcp_json.h
 * @brief Minimal pure ISO C11 JSON parser (DOM) and escaping writer.
 */
#ifndef DCP_JSON_H
#define DCP_JSON_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum dcp_json_type {
    DCP_JSON_NULL = 0,
    DCP_JSON_BOOL,
    DCP_JSON_NUMBER,
    DCP_JSON_STRING,
    DCP_JSON_ARRAY,
    DCP_JSON_OBJECT
} dcp_json_type_t;

typedef struct dcp_json_val dcp_json_val_t;

typedef struct dcp_json_kv {
    char           *key;
    dcp_json_val_t *val;
} dcp_json_kv_t;

struct dcp_json_val {
    dcp_json_type_t type;
    union {
        bool   boolean;
        double number;
        char  *str;
        struct {
            dcp_json_val_t **items;
            size_t           len;
            size_t           cap;
        } arr;
        struct {
            dcp_json_kv_t *items;
            size_t         len;
            size_t         cap;
        } obj;
    } u;
};

dcp_status_t          dcp_json_parse(const char *input, dcp_json_val_t **out_root);
void                  dcp_json_free(dcp_json_val_t *val);
const dcp_json_val_t *dcp_json_get(const dcp_json_val_t *obj, const char *key);
const char           *dcp_json_get_str(const dcp_json_val_t *obj, const char *key);
bool                  dcp_json_get_i64(const dcp_json_val_t *obj, const char *key, int64_t *out);
bool                  dcp_json_get_bool(const dcp_json_val_t *obj, const char *key, bool *out);
bool                  dcp_json_get_f64(const dcp_json_val_t *obj, const char *key, double *out);

dcp_status_t dcp_json_write_str(dcp_buf_t *out, const char *s);
dcp_status_t dcp_json_serialize(const dcp_json_val_t *val, dcp_buf_t *out);

#ifdef __cplusplus
}
#endif

#endif /* DCP_JSON_H */
