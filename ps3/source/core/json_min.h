/* lightweight embedded json dom parser for catalog, health, metadata, and discovery */
#ifndef SPELUNKR_JSON_MIN_H
#define SPELUNKR_JSON_MIN_H

#include <stddef.h>

typedef enum {
    json_null = 0,
    json_bool,
    json_number,
    json_string,
    json_array,
    json_object
} json_type_e;

typedef struct json_val_s json_val_t;

struct json_val_s {
    json_type_e type;
    double num_val;
    int bool_val;
    char *str_val;
    struct {
        json_val_t **items;
        int count;
    } arr;
    struct {
        char **keys;
        json_val_t **vals;
        int count;
    } obj;
};

json_val_t *json_parse_text(const char *src, size_t len);
void json_free_val(json_val_t *val);

const json_val_t *json_obj_get(const json_val_t *obj, const char *key);
int json_arr_count(const json_val_t *arr);
const json_val_t *json_arr_at(const json_val_t *arr, int index);

const char *json_as_str(const json_val_t *val, const char *fallback);
long long json_as_i64(const json_val_t *val, long long fallback);
double json_as_f64(const json_val_t *val, double fallback);
int json_as_bool(const json_val_t *val, int fallback);

#endif
