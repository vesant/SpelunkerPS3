/* compact recursive-descent json parser in c99 with safe memory bounds */
#include "json_min.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *src;
    size_t len;
    size_t pos;
    int depth;
} json_cursor_t;

static json_val_t *parse_any(json_cursor_t *c);

static void skip_ws(json_cursor_t *c)
{
    while (c->pos < c->len) {
        unsigned char ch = (unsigned char)c->src[c->pos];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            c->pos++;
        } else {
            break;
        }
    }
}

static json_val_t *alloc_node(json_type_e t)
{
    json_val_t *v = (json_val_t *)calloc(1, sizeof(json_val_t));
    if (v) {
        v->type = t;
    }
    return v;
}

static int hex_nibble(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

static void append_utf8_cp(char **buf, size_t *len, size_t *cap, unsigned int cp)
{
    unsigned char tmp[4];
    size_t n = 0;
    if (cp < 0x80u) {
        tmp[0] = (unsigned char)cp;
        n = 1;
    } else if (cp < 0x800u) {
        tmp[0] = (unsigned char)(0xC0u | (cp >> 6));
        tmp[1] = (unsigned char)(0x80u | (cp & 0x3Fu));
        n = 2;
    } else {
        tmp[0] = (unsigned char)(0xE0u | (cp >> 12));
        tmp[1] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[2] = (unsigned char)(0x80u | (cp & 0x3Fu));
        n = 3;
    }
    if (*len + n + 1 >= *cap) {
        size_t ncap = (*cap) * 2 + 16;
        char *nbuf = (char *)realloc(*buf, ncap);
        if (!nbuf) return;
        *buf = nbuf;
        *cap = ncap;
    }
    memcpy(*buf + *len, tmp, n);
    *len += n;
    (*buf)[*len] = '\0';
}

static char *parse_raw_string(json_cursor_t *c)
{
    size_t cap = 64;
    size_t out_len = 0;
    char *buf;
    if (c->pos >= c->len || c->src[c->pos] != '"') {
        return NULL;
    }
    c->pos++;
    buf = (char *)malloc(cap);
    if (!buf) return NULL;
    buf[0] = '\0';

    while (c->pos < c->len) {
        char ch = c->src[c->pos++];
        if (ch == '"') {
            return buf;
        }
        if (ch == '\\') {
            if (c->pos >= c->len) break;
            char esc = c->src[c->pos++];
            switch (esc) {
                case '"':  ch = '"'; break;
                case '\\': ch = '\\'; break;
                case '/':  ch = '/'; break;
                case 'b':  ch = '\b'; break;
                case 'f':  ch = '\f'; break;
                case 'n':  ch = '\n'; break;
                case 'r':  ch = '\r'; break;
                case 't':  ch = '\t'; break;
                case 'u': {
                    if (c->pos + 4 <= c->len) {
                        int h0 = hex_nibble(c->src[c->pos]);
                        int h1 = hex_nibble(c->src[c->pos + 1]);
                        int h2 = hex_nibble(c->src[c->pos + 2]);
                        int h3 = hex_nibble(c->src[c->pos + 3]);
                        if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                            unsigned int cp = (unsigned int)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                            c->pos += 4;
                            append_utf8_cp(&buf, &out_len, &cap, cp);
                            continue;
                        }
                    }
                    ch = '?';
                    break;
                }
                default: ch = esc; break;
            }
        }
        if (out_len + 2 >= cap) {
            size_t ncap = cap * 2;
            char *nbuf = (char *)realloc(buf, ncap);
            if (!nbuf) {
                free(buf);
                return NULL;
            }
            buf = nbuf;
            cap = ncap;
        }
        buf[out_len++] = ch;
        buf[out_len] = '\0';
    }
    free(buf);
    return NULL;
}

static json_val_t *parse_array(json_cursor_t *c)
{
    json_val_t *node = alloc_node(json_array);
    int cap = 0;
    if (!node) return NULL;
    c->pos++;
    skip_ws(c);
    if (c->pos < c->len && c->src[c->pos] == ']') {
        c->pos++;
        return node;
    }
    while (c->pos < c->len) {
        json_val_t *elem = parse_any(c);
        if (!elem) {
            json_free_val(node);
            return NULL;
        }
        if (node->arr.count >= cap) {
            int ncap = cap ? cap * 2 : 8;
            json_val_t **nitems = (json_val_t **)realloc(node->arr.items, (size_t)ncap * sizeof(json_val_t *));
            if (!nitems) {
                json_free_val(elem);
                json_free_val(node);
                return NULL;
            }
            node->arr.items = nitems;
            cap = ncap;
        }
        node->arr.items[node->arr.count++] = elem;
        skip_ws(c);
        if (c->pos < c->len && c->src[c->pos] == ',') {
            c->pos++;
            skip_ws(c);
            continue;
        }
        if (c->pos < c->len && c->src[c->pos] == ']') {
            c->pos++;
            return node;
        }
        break;
    }
    json_free_val(node);
    return NULL;
}

static json_val_t *parse_object(json_cursor_t *c)
{
    json_val_t *node = alloc_node(json_object);
    int cap = 0;
    if (!node) return NULL;
    c->pos++;
    skip_ws(c);
    if (c->pos < c->len && c->src[c->pos] == '}') {
        c->pos++;
        return node;
    }
    while (c->pos < c->len) {
        char *k;
        json_val_t *v;
        skip_ws(c);
        k = parse_raw_string(c);
        if (!k) break;
        skip_ws(c);
        if (c->pos >= c->len || c->src[c->pos] != ':') {
            free(k);
            break;
        }
        c->pos++;
        v = parse_any(c);
        if (!v) {
            free(k);
            break;
        }
        if (node->obj.count >= cap) {
            int ncap = cap ? cap * 2 : 8;
            char **nkeys = (char **)realloc(node->obj.keys, (size_t)ncap * sizeof(char *));
            json_val_t **nvals = (json_val_t **)realloc(node->obj.vals, (size_t)ncap * sizeof(json_val_t *));
            if (!nkeys || !nvals) {
                free(k);
                json_free_val(v);
                if (nkeys) node->obj.keys = nkeys;
                if (nvals) node->obj.vals = nvals;
                json_free_val(node);
                return NULL;
            }
            node->obj.keys = nkeys;
            node->obj.vals = nvals;
            cap = ncap;
        }
        node->obj.keys[node->obj.count] = k;
        node->obj.vals[node->obj.count] = v;
        node->obj.count++;
        skip_ws(c);
        if (c->pos < c->len && c->src[c->pos] == ',') {
            c->pos++;
            continue;
        }
        if (c->pos < c->len && c->src[c->pos] == '}') {
            c->pos++;
            return node;
        }
        break;
    }
    json_free_val(node);
    return NULL;
}

static json_val_t *parse_any(json_cursor_t *c)
{
    char ch;
    if (c->depth > 24) return NULL;
    skip_ws(c);
    if (c->pos >= c->len) return NULL;
    ch = c->src[c->pos];

    if (ch == '{') {
        json_val_t *res;
        c->depth++;
        res = parse_object(c);
        c->depth--;
        return res;
    }
    if (ch == '[') {
        json_val_t *res;
        c->depth++;
        res = parse_array(c);
        c->depth--;
        return res;
    }
    if (ch == '"') {
        char *s = parse_raw_string(c);
        json_val_t *node;
        if (!s) return NULL;
        node = alloc_node(json_string);
        if (!node) {
            free(s);
            return NULL;
        }
        node->str_val = s;
        return node;
    }
    if (c->pos + 4 <= c->len && strncmp(c->src + c->pos, "true", 4) == 0) {
        json_val_t *node = alloc_node(json_bool);
        if (node) node->bool_val = 1;
        c->pos += 4;
        return node;
    }
    if (c->pos + 5 <= c->len && strncmp(c->src + c->pos, "false", 5) == 0) {
        json_val_t *node = alloc_node(json_bool);
        if (node) node->bool_val = 0;
        c->pos += 5;
        return node;
    }
    if (c->pos + 4 <= c->len && strncmp(c->src + c->pos, "null", 4) == 0) {
        c->pos += 4;
        return alloc_node(json_null);
    }
    if (ch == '-' || (ch >= '0' && ch <= '9')) {
        char num_buf[64];
        size_t start = c->pos;
        size_t nlen;
        char *endp = NULL;
        json_val_t *node;
        while (c->pos < c->len) {
            char nc = c->src[c->pos];
            if ((nc >= '0' && nc <= '9') || nc == '-' || nc == '+' || nc == '.' || nc == 'e' || nc == 'E') {
                c->pos++;
            } else {
                break;
            }
        }
        nlen = c->pos - start;
        if (nlen == 0 || nlen >= sizeof(num_buf)) return NULL;
        memcpy(num_buf, c->src + start, nlen);
        num_buf[nlen] = '\0';
        node = alloc_node(json_number);
        if (!node) return NULL;
        node->num_val = strtod(num_buf, &endp);
        return node;
    }
    return NULL;
}

json_val_t *json_parse_text(const char *src, size_t len)
{
    json_cursor_t cur;
    if (!src || len == 0) return NULL;
    cur.src = src;
    cur.len = len;
    cur.pos = 0;
    cur.depth = 0;
    return parse_any(&cur);
}

void json_free_val(json_val_t *val)
{
    int i;
    if (!val) return;
    if (val->type == json_string) {
        free(val->str_val);
    } else if (val->type == json_array) {
        for (i = 0; i < val->arr.count; i++) {
            json_free_val(val->arr.items[i]);
        }
        free(val->arr.items);
    } else if (val->type == json_object) {
        for (i = 0; i < val->obj.count; i++) {
            free(val->obj.keys[i]);
            json_free_val(val->obj.vals[i]);
        }
        free(val->obj.keys);
        free(val->obj.vals);
    }
    free(val);
}

const json_val_t *json_obj_get(const json_val_t *obj, const char *key)
{
    int i;
    if (!obj || obj->type != json_object || !key) return NULL;
    for (i = 0; i < obj->obj.count; i++) {
        if (strcmp(obj->obj.keys[i], key) == 0) {
            return obj->obj.vals[i];
        }
    }
    return NULL;
}

int json_arr_count(const json_val_t *arr)
{
    return (arr && arr->type == json_array) ? arr->arr.count : 0;
}

const json_val_t *json_arr_at(const json_val_t *arr, int index)
{
    if (!arr || arr->type != json_array || index < 0 || index >= arr->arr.count) {
        return NULL;
    }
    return arr->arr.items[index];
}

const char *json_as_str(const json_val_t *val, const char *fallback)
{
    if (val && val->type == json_string && val->str_val) {
        return val->str_val;
    }
    return fallback;
}

long long json_as_i64(const json_val_t *val, long long fallback)
{
    if (val && val->type == json_number) {
        return (long long)val->num_val;
    }
    return fallback;
}

double json_as_f64(const json_val_t *val, double fallback)
{
    if (val && val->type == json_number) {
        return val->num_val;
    }
    return fallback;
}

int json_as_bool(const json_val_t *val, int fallback)
{
    if (val && val->type == json_bool) {
        return val->bool_val;
    }
    return fallback;
}
