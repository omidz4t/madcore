/**
 * @file dcp_json.c
 * @brief Minimal recursive-descent JSON parser and escaping writer (pure ISO C11).
 */
#include "dcp_json.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct json_cursor {
    const char *p;
    size_t      depth;
} json_cursor_t;

static void skip_ws(json_cursor_t *c) {
    while (*c->p && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) {
        c->p++;
    }
}

static dcp_json_val_t *alloc_val(dcp_json_type_t t) {
    dcp_json_val_t *v = (dcp_json_val_t *)calloc(1U, sizeof(*v));
    if (v) {
        v->type = t;
    }
    return v;
}

static int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static dcp_status_t append_utf8_cp(dcp_buf_t *b, uint32_t cp) {
    uint8_t u[4];
    if (cp <= 0x7fU) {
        u[0] = (uint8_t)cp;
        return dcp_buf_append(b, u, 1U);
    }
    if (cp <= 0x7ffU) {
        u[0] = (uint8_t)(0xc0U | (cp >> 6));
        u[1] = (uint8_t)(0x80U | (cp & 0x3fU));
        return dcp_buf_append(b, u, 2U);
    }
    if (cp <= 0xffffU) {
        u[0] = (uint8_t)(0xe0U | (cp >> 12));
        u[1] = (uint8_t)(0x80U | ((cp >> 6) & 0x3fU));
        u[2] = (uint8_t)(0x80U | (cp & 0x3fU));
        return dcp_buf_append(b, u, 3U);
    }
    if (cp <= 0x10ffffU) {
        u[0] = (uint8_t)(0xf0U | (cp >> 18));
        u[1] = (uint8_t)(0x80U | ((cp >> 12) & 0x3fU));
        u[2] = (uint8_t)(0x80U | ((cp >> 6) & 0x3fU));
        u[3] = (uint8_t)(0x80U | (cp & 0x3fU));
        return dcp_buf_append(b, u, 4U);
    }
    return DCP_ERR_PARSE;
}

static bool parse_hex4(const char *s, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int d = hex_digit(s[i]);
        if (d < 0) return false;
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return true;
}

static dcp_status_t parse_raw_string(json_cursor_t *c, char **out_str) {
    if (*c->p != '"') {
        return DCP_ERR_PARSE;
    }
    c->p++;
    dcp_buf_t b;
    dcp_buf_init(&b);
    while (*c->p && *c->p != '"') {
        if ((unsigned char)*c->p < 0x20U) {
            dcp_buf_free(&b);
            return DCP_ERR_PARSE;
        }
        dcp_status_t st = DCP_OK;
        if (*c->p == '\\') {
            c->p++;
            switch (*c->p) {
                case '"':  st = dcp_buf_append_char(&b, '"');  c->p++; break;
                case '\\': st = dcp_buf_append_char(&b, '\\'); c->p++; break;
                case '/':  st = dcp_buf_append_char(&b, '/');  c->p++; break;
                case 'b':  st = dcp_buf_append_char(&b, '\b'); c->p++; break;
                case 'f':  st = dcp_buf_append_char(&b, '\f'); c->p++; break;
                case 'n':  st = dcp_buf_append_char(&b, '\n'); c->p++; break;
                case 'r':  st = dcp_buf_append_char(&b, '\r'); c->p++; break;
                case 't':  st = dcp_buf_append_char(&b, '\t'); c->p++; break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parse_hex4(c->p + 1, &cp)) {
                        dcp_buf_free(&b);
                        return DCP_ERR_PARSE;
                    }
                    c->p += 5;
                    if (cp >= 0xd800U && cp <= 0xdbffU && c->p[0] == '\\' && c->p[1] == 'u') {
                        uint32_t lo = 0;
                        if (!parse_hex4(c->p + 2, &lo) || lo < 0xdc00U || lo > 0xdfffU) {
                            dcp_buf_free(&b);
                            return DCP_ERR_PARSE;
                        }
                        c->p += 6;
                        cp = 0x10000U + (((cp - 0xd800U) << 10) | (lo - 0xdc00U));
                    }
                    st = append_utf8_cp(&b, cp);
                    break;
                }
                default:
                    dcp_buf_free(&b);
                    return DCP_ERR_PARSE;
            }
        } else {
            st = dcp_buf_append_char(&b, *c->p++);
        }
        if (st != DCP_OK) {
            dcp_buf_free(&b);
            return st;
        }
    }
    if (*c->p != '"') {
        dcp_buf_free(&b);
        return DCP_ERR_PARSE;
    }
    c->p++;
    if (!b.data) {
        *out_str = dcp_strdup("");
        return *out_str ? DCP_OK : DCP_ERR_NOMEM;
    }
    *out_str = (char *)b.data;
    return DCP_OK;
}

static dcp_status_t parse_value(json_cursor_t *c, dcp_json_val_t **out);

static dcp_status_t parse_array(json_cursor_t *c, dcp_json_val_t **out) {
    c->p++; /* '[' */
    dcp_json_val_t *arr = alloc_val(DCP_JSON_ARRAY);
    if (!arr) return DCP_ERR_NOMEM;
    skip_ws(c);
    if (*c->p == ']') {
        c->p++;
        *out = arr;
        return DCP_OK;
    }
    for (;;) {
        skip_ws(c);
        dcp_json_val_t *elem = NULL;
        dcp_status_t st = parse_value(c, &elem);
        if (st != DCP_OK) {
            dcp_json_free(arr);
            return st;
        }
        if (arr->u.arr.len == arr->u.arr.cap) {
            size_t nc = arr->u.arr.cap ? arr->u.arr.cap * 2U : 4U;
            dcp_json_val_t **ni = (dcp_json_val_t **)realloc(arr->u.arr.items, nc * sizeof(*ni));
            if (!ni) {
                dcp_json_free(elem);
                dcp_json_free(arr);
                return DCP_ERR_NOMEM;
            }
            arr->u.arr.items = ni;
            arr->u.arr.cap = nc;
        }
        arr->u.arr.items[arr->u.arr.len++] = elem;
        skip_ws(c);
        if (*c->p == ',') {
            c->p++;
            continue;
        }
        if (*c->p == ']') {
            c->p++;
            *out = arr;
            return DCP_OK;
        }
        dcp_json_free(arr);
        return DCP_ERR_PARSE;
    }
}

static dcp_status_t parse_object(json_cursor_t *c, dcp_json_val_t **out) {
    c->p++; /* '{' */
    dcp_json_val_t *obj = alloc_val(DCP_JSON_OBJECT);
    if (!obj) return DCP_ERR_NOMEM;
    skip_ws(c);
    if (*c->p == '}') {
        c->p++;
        *out = obj;
        return DCP_OK;
    }
    for (;;) {
        skip_ws(c);
        char *key = NULL;
        dcp_status_t st = parse_raw_string(c, &key);
        if (st != DCP_OK) {
            dcp_json_free(obj);
            return st;
        }
        skip_ws(c);
        if (*c->p != ':') {
            free(key);
            dcp_json_free(obj);
            return DCP_ERR_PARSE;
        }
        c->p++;
        skip_ws(c);
        dcp_json_val_t *val = NULL;
        st = parse_value(c, &val);
        if (st != DCP_OK) {
            free(key);
            dcp_json_free(obj);
            return st;
        }
        if (obj->u.obj.len == obj->u.obj.cap) {
            size_t nc = obj->u.obj.cap ? obj->u.obj.cap * 2U : 4U;
            dcp_json_kv_t *ni = (dcp_json_kv_t *)realloc(obj->u.obj.items, nc * sizeof(*ni));
            if (!ni) {
                free(key);
                dcp_json_free(val);
                dcp_json_free(obj);
                return DCP_ERR_NOMEM;
            }
            obj->u.obj.items = ni;
            obj->u.obj.cap = nc;
        }
        obj->u.obj.items[obj->u.obj.len].key = key;
        obj->u.obj.items[obj->u.obj.len].val = val;
        obj->u.obj.len++;
        skip_ws(c);
        if (*c->p == ',') {
            c->p++;
            continue;
        }
        if (*c->p == '}') {
            c->p++;
            *out = obj;
            return DCP_OK;
        }
        dcp_json_free(obj);
        return DCP_ERR_PARSE;
    }
}

static dcp_status_t parse_value(json_cursor_t *c, dcp_json_val_t **out) {
    if (c->depth > 64U) {
        return DCP_ERR_LIMIT;
    }
    skip_ws(c);
    c->depth++;
    dcp_status_t st = DCP_OK;
    if (*c->p == '{') {
        st = parse_object(c, out);
    } else if (*c->p == '[') {
        st = parse_array(c, out);
    } else if (*c->p == '"') {
        char *s = NULL;
        st = parse_raw_string(c, &s);
        if (st == DCP_OK) {
            dcp_json_val_t *v = alloc_val(DCP_JSON_STRING);
            if (!v) {
                free(s);
                st = DCP_ERR_NOMEM;
            } else {
                v->u.str = s;
                *out = v;
            }
        }
    } else if (strncmp(c->p, "true", 4U) == 0) {
        c->p += 4U;
        dcp_json_val_t *v = alloc_val(DCP_JSON_BOOL);
        if (!v) st = DCP_ERR_NOMEM;
        else { v->u.boolean = true; *out = v; }
    } else if (strncmp(c->p, "false", 5U) == 0) {
        c->p += 5U;
        dcp_json_val_t *v = alloc_val(DCP_JSON_BOOL);
        if (!v) st = DCP_ERR_NOMEM;
        else { v->u.boolean = false; *out = v; }
    } else if (strncmp(c->p, "null", 4U) == 0) {
        c->p += 4U;
        dcp_json_val_t *v = alloc_val(DCP_JSON_NULL);
        if (!v) st = DCP_ERR_NOMEM;
        else { *out = v; }
    } else if (*c->p == '-' || isdigit((unsigned char)*c->p)) {
        char *end = NULL;
        double num = strtod(c->p, &end);
        if (end == c->p || !isfinite(num)) {
            st = DCP_ERR_PARSE;
        } else {
            c->p = end;
            dcp_json_val_t *v = alloc_val(DCP_JSON_NUMBER);
            if (!v) st = DCP_ERR_NOMEM;
            else { v->u.number = num; *out = v; }
        }
    } else {
        st = DCP_ERR_PARSE;
    }
    c->depth--;
    return st;
}

dcp_status_t dcp_json_parse(const char *input, dcp_json_val_t **out_root) {
    if (!input || !out_root) {
        return DCP_ERR_INVALID_ARG;
    }
    *out_root = NULL;
    json_cursor_t c = { input, 0 };
    dcp_json_val_t *root = NULL;
    dcp_status_t st = parse_value(&c, &root);
    if (st != DCP_OK) {
        return st;
    }
    skip_ws(&c);
    if (*c.p != '\0') {
        dcp_json_free(root);
        return DCP_ERR_PARSE;
    }
    *out_root = root;
    return DCP_OK;
}

void dcp_json_free(dcp_json_val_t *val) {
    if (!val) {
        return;
    }
    if (val->type == DCP_JSON_STRING) {
        free(val->u.str);
    } else if (val->type == DCP_JSON_ARRAY) {
        for (size_t i = 0; i < val->u.arr.len; i++) {
            dcp_json_free(val->u.arr.items[i]);
        }
        free(val->u.arr.items);
    } else if (val->type == DCP_JSON_OBJECT) {
        for (size_t i = 0; i < val->u.obj.len; i++) {
            free(val->u.obj.items[i].key);
            dcp_json_free(val->u.obj.items[i].val);
        }
        free(val->u.obj.items);
    }
    free(val);
}

const dcp_json_val_t *dcp_json_get(const dcp_json_val_t *obj, const char *key) {
    if (!obj || obj->type != DCP_JSON_OBJECT || !key) {
        return NULL;
    }
    for (size_t i = 0; i < obj->u.obj.len; i++) {
        if (strcmp(obj->u.obj.items[i].key, key) == 0) {
            return obj->u.obj.items[i].val;
        }
    }
    return NULL;
}

const char *dcp_json_get_str(const dcp_json_val_t *obj, const char *key) {
    const dcp_json_val_t *v = dcp_json_get(obj, key);
    return (v && v->type == DCP_JSON_STRING) ? v->u.str : NULL;
}

bool dcp_json_get_i64(const dcp_json_val_t *obj, const char *key, int64_t *out) {
    const dcp_json_val_t *v = dcp_json_get(obj, key);
    if (!v || v->type != DCP_JSON_NUMBER) return false;
    *out = (int64_t)v->u.number;
    return true;
}

bool dcp_json_get_bool(const dcp_json_val_t *obj, const char *key, bool *out) {
    const dcp_json_val_t *v = dcp_json_get(obj, key);
    if (!v || v->type != DCP_JSON_BOOL) return false;
    *out = v->u.boolean;
    return true;
}

bool dcp_json_get_f64(const dcp_json_val_t *obj, const char *key, double *out) {
    const dcp_json_val_t *v = dcp_json_get(obj, key);
    if (!v || v->type != DCP_JSON_NUMBER) return false;
    *out = v->u.number;
    return true;
}

dcp_status_t dcp_json_write_str(dcp_buf_t *out, const char *s) {
    dcp_status_t st = dcp_buf_append_char(out, '"');
    if (st != DCP_OK) return st;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            switch (*p) {
                case '"':  st = dcp_buf_append_str(out, "\\\""); break;
                case '\\': st = dcp_buf_append_str(out, "\\\\"); break;
                case '\b': st = dcp_buf_append_str(out, "\\b"); break;
                case '\f': st = dcp_buf_append_str(out, "\\f"); break;
                case '\n': st = dcp_buf_append_str(out, "\\n"); break;
                case '\r': st = dcp_buf_append_str(out, "\\r"); break;
                case '\t': st = dcp_buf_append_str(out, "\\t"); break;
                default:
                    if (*p < 0x20U) {
                        st = dcp_buf_append_printf(out, "\\u%04x", (unsigned int)*p);
                    } else {
                        st = dcp_buf_append_char(out, (char)*p);
                    }
                    break;
            }
            if (st != DCP_OK) return st;
        }
    }
    return dcp_buf_append_char(out, '"');
}

dcp_status_t dcp_json_serialize(const dcp_json_val_t *val, dcp_buf_t *out) {
    if (!val) {
        return dcp_buf_append_str(out, "null");
    }
    switch (val->type) {
        case DCP_JSON_NULL:
            return dcp_buf_append_str(out, "null");
        case DCP_JSON_BOOL:
            return dcp_buf_append_str(out, val->u.boolean ? "true" : "false");
        case DCP_JSON_NUMBER: {
            double n = val->u.number;
            if (floor(n) == n && fabs(n) < 9.0e15) {
                return dcp_buf_append_printf(out, "%.0f", n);
            }
            return dcp_buf_append_printf(out, "%.15g", n);
        }
        case DCP_JSON_STRING:
            return dcp_json_write_str(out, val->u.str);
        case DCP_JSON_ARRAY: {
            dcp_status_t st = dcp_buf_append_char(out, '[');
            for (size_t i = 0; st == DCP_OK && i < val->u.arr.len; i++) {
                if (i > 0) st = dcp_buf_append_char(out, ',');
                if (st == DCP_OK) st = dcp_json_serialize(val->u.arr.items[i], out);
            }
            return st == DCP_OK ? dcp_buf_append_char(out, ']') : st;
        }
        case DCP_JSON_OBJECT: {
            dcp_status_t st = dcp_buf_append_char(out, '{');
            for (size_t i = 0; st == DCP_OK && i < val->u.obj.len; i++) {
                if (i > 0) st = dcp_buf_append_char(out, ',');
                if (st == DCP_OK) st = dcp_json_write_str(out, val->u.obj.items[i].key);
                if (st == DCP_OK) st = dcp_buf_append_char(out, ':');
                if (st == DCP_OK) st = dcp_json_serialize(val->u.obj.items[i].val, out);
            }
            return st == DCP_OK ? dcp_buf_append_char(out, '}') : st;
        }
    }
    return DCP_ERR_INVALID_ARG;
}
