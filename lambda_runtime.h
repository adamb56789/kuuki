#ifndef LAMBDA_RUNTIME_H
#define LAMBDA_RUNTIME_H

#include "ds.h"
#include "json.h"

// The type-checking on curl_easy_setopt and similar expands to huge macros
// which times out the analyzer, messes up the syntax highlighting, and somehow
// started randomly deleting and moving lines of code?
#ifdef __CLION_IDE__
#define CURL_DISABLE_TYPECHECK
#endif
#include <curl/curl.h>
#include <unistd.h>

// #define CURL_DEBUG

#define LOG_DEBUG(fmt, ...) fprintf(stderr, "[DEBUG] %s:%d: " fmt "\n", __FILE_NAME__, __LINE__, ##__VA_ARGS__)
#define LOG_INFO(fmt, ...) fprintf(stderr, "[INFO] %s:%d: " fmt "\n", __FILE_NAME__, __LINE__, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...) fprintf(stderr, "[WARN] %s:%d: " fmt "\n", __FILE_NAME__, __LINE__, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) fprintf(stderr, "[ERROR] %s:%d: " fmt "\n", __FILE_NAME__, __LINE__, ##__VA_ARGS__)

#define FATAL_ERROR(fmt, ...)          \
    do {                               \
        LOG_ERROR(fmt, ##__VA_ARGS__); \
        exit(1);                       \
    } while (0)

#define CHECK(condition, statement, fmt, ...)                                                    \
    do {                                                                                         \
        if (condition) {                                                                         \
            fprintf(stderr, "[ERROR] %s:%d: " fmt "\n", __FILE_NAME__, __LINE__, ##__VA_ARGS__); \
            statement;                                                                           \
        }                                                                                        \
    } while (0)

// https://stackoverflow.com/questions/807244/c-compiler-asserts-how-to-implement
#define COMPILE_TIME_ASSERT(predicate, file) _impl_CASSERT_LINE(predicate, __LINE__, file)
#define _impl_PASTE(a, b) a##b
#define _impl_CASSERT_LINE(predicate, line, file) \
    typedef char _impl_PASTE(assertion_failed_##file##_, line)[2 * !!(predicate) - 1];

typedef struct {
    CURL *handle;
    Arena *response_data;
    char *userpwd;               // AWS_ACCESS_KEY_ID:AWS_SECRET_ACCESS_KEY
    char *session_token_header;  // x-amz-security-token: AWS_SESSION_TOKEN
} HttpClient;

typedef struct {
    bool ok;
    JsonValue value;
    String error_type;
    String error_message;
} LambdaResponse;

const char *get_env_or_fatal(const char *name);

LambdaResponse handler(Arena *global_arena, Arena *invocation_arena, const HttpClient *http_client,
                       const JsonValue *event);
LambdaResponse lambda_ok(JsonValue value);
LambdaResponse lambda_failed(const char *error_type, String error_message);

// ==================== AWS shared data types ====================

typedef struct {
    bool present;
    bool value;
} OptionalBool;

typedef struct {
    bool present;
    int value;
} OptionalInt;

typedef struct {
    bool present;
    String value;
} OptionalString;

typedef struct {
    bool present;
    StringMap value;
} OptionalStringMap;

// ==================== DynamoDB client ====================

enum DDBType { DDB_STRING, DDB_NUMBER, DDB_BOOLEAN, DDB_NULL };

typedef struct {
    enum DDBType type;
    union {
        String string;
        double number;
        bool boolean;
    };
} DDBValue;

DDBValue ddb_string(String string);
DDBValue ddb_cstr(const char *cstr);
DDBValue ddb_number(double n);
DDBValue ddb_boolean(bool b);
DDBValue ddb_null();

typedef struct {
    String name;
    DDBValue value;
} DDBAttribute;

typedef struct {
    DDBAttribute *items;
    size_t count;
    size_t capacity;
} DDBAttributes;

typedef DDBAttributes DDBItem;

String *ddb_get_string(DDBItem item, const char *cstr);
double *ddb_get_number(DDBItem item, const char *cstr);
bool *ddb_get_boolean(DDBItem item, const char *cstr);

typedef struct {
    DDBItem *items;
    size_t count;
    size_t capacity;
} DDBItems;

typedef struct {
    bool present;
    DDBAttributes value;
} OptionalDDBItem;

typedef struct {
    DDBAttributes key;
    String table_name;

    OptionalBool consistent_read;
    OptionalStringMap expression_attribute_names;
    OptionalString projection_expression;
    OptionalString return_consumed_capacity;
} DDBGetItemRequest;

typedef struct {
    String table_name;
    String key_condition_expression;
    DDBAttributes expression_attribute_values;

    OptionalString index_name;
    OptionalBool consistent_read;
    OptionalDDBItem exclusive_start_key;
    OptionalStringMap expression_attribute_names;
    OptionalString filter_expression;
    OptionalInt limit;
    OptionalString projection_expression;
    OptionalString return_consumed_capacity;
    OptionalBool scan_index_forward;
    OptionalString select;
} DDBQueryRequest;

typedef struct {
    DDBItems items;
    size_t count;
    DDBAttributes last_evaluated_key;
    size_t scanned_count;
} DDBQueryResponse;

int ddb_perform_get_item(Arena *arena, const HttpClient *client, DDBGetItemRequest request, DDBItem *item);
int ddb_perform_query(Arena *arena, const HttpClient *client, DDBQueryRequest request, DDBQueryResponse *response);

// TODO Scan, PutItem, UpdateItem, DeleteItem

// ==================== S3 client ====================

typedef struct {
    String bucket;
    String key;
    u8 *data;
    size_t data_size;
    OptionalString storage_class;
} S3PutObjectRequest;

int s3_put_object(Arena *arena, const HttpClient *client, S3PutObjectRequest request);

#ifdef LAMBDA_RUNTIME_IMPLEMENTATION

static const char *REQUEST_ID_HEADER_NAME = "Lambda-Runtime-Aws-Request-Id";
static const char *INVOCATION_ID_HEADER_NAME = "Lambda-Runtime-Invocation-Id";

static const char *CONTENT_TYPE_JSON_HEADER = "Content-Type: application/x-amz-json-1.0";

#define X_AMZ_TARGET_PREFIX "X-Amz-Target: "

const char *get_env_or_fatal(const char *name) {
    const char *value = getenv(name);
    if (!value) FATAL_ERROR("Missing env var: %s", name);
    return value;
}

LambdaResponse lambda_ok(const JsonValue value) { return (LambdaResponse){.ok = true, .value = value}; }

LambdaResponse lambda_failed(const char *error_type, const String error_message) {
    return (LambdaResponse){.ok = false, .error_type = nts_on_cstr(error_type), .error_message = error_message};
}

typedef struct {
    const char *access_key_id;
    const char *secret_access_key;
    const char *session_token;
} Creds;

static Creds load_creds() {
    return (Creds){
        get_env_or_fatal("AWS_ACCESS_KEY_ID"),
        get_env_or_fatal("AWS_SECRET_ACCESS_KEY"),
        get_env_or_fatal("AWS_SESSION_TOKEN"),
    };
}

static size_t curl_write_fixed_buffer_callback(const char *ptr, const size_t size, const size_t nmemb, void *userdata) {
    Arena *resp = userdata;

    const size_t bytes = size * nmemb;

    const size_t new_length = resp->count + bytes;
    if (new_length > resp->capacity) {
        LOG_ERROR("Response size %zu exceeded buffer capacity of %zu", new_length, resp->capacity);
        // Fill the buffer with what we can to aid with debugging
        memcpy(resp->items + resp->count, ptr, resp->capacity - resp->count);
        resp->count = resp->capacity;
        return CURL_WRITEFUNC_ERROR;
    }

    memcpy(resp->items + resp->count, ptr, bytes);
    resp->count += bytes;
    return bytes;
}

#ifdef CURL_DEBUG
static int curl_print_debug_callback(CURL *handle, curl_infotype type, char *data, const size_t size, void *userdata) {
    int print_size = (int)size;
    if (size > 0 && data[size - 1] == '\n') print_size--;
    LOG_DEBUG("CURL: %.*s", (int)print_size, data);
    return 0;
}
#endif

static void curl_set_default_options(const HttpClient *client) {
    curl_easy_reset(client->handle);

    curl_easy_setopt(client->handle, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(client->handle, CURLOPT_CONNECTTIMEOUT, 1L);

    curl_easy_setopt(client->handle, CURLOPT_WRITEDATA, client->response_data);
    curl_easy_setopt(client->handle, CURLOPT_WRITEFUNCTION, curl_write_fixed_buffer_callback);

    client->response_data->count = 0;  // Reset response buffer

#ifdef CURL_DEBUG
    curl_easy_setopt(client->handle, CURLOPT_VERBOSE, 1L);
    curl_easy_setopt(client->handle, CURLOPT_DEBUGFUNCTION, curl_print_debug_callback);
#endif
}

static struct curl_slist *curl_set_aws_options(const HttpClient *client, struct curl_slist *headers) {
    curl_set_default_options(client);

    curl_easy_setopt(client->handle, CURLOPT_AWS_SIGV4, "aws:amz");
    curl_easy_setopt(client->handle, CURLOPT_USERPWD, client->userpwd);

    return curl_slist_append(headers, client->session_token_header);
}

static struct curl_slist *curl_set_s3_options(const HttpClient *client, struct curl_slist *headers) {
    curl_set_default_options(client);

    curl_easy_setopt(client->handle, CURLOPT_AWS_SIGV4, "aws:amz:eu-west-1:s3");
    curl_easy_setopt(client->handle, CURLOPT_USERPWD, client->userpwd);

    return curl_slist_append(headers, client->session_token_header);
}

// The memory for the returned struct is associated with the easy handle and
// subsequent calls to curl_easy_header clobber the struct used in the previous
// calls for the same easy handle.
static char *get_response_header(const HttpClient *client, const char *name) {
    struct curl_header *header;
    const CURLHcode code = curl_easy_header(client->handle, name, 0, CURLH_HEADER, -1, &header);

    if (code != CURLHE_OK) FATAL_ERROR("Failed to get %s header with code %d", name, code);

    return header->value;
}

static HttpClient init_http_client(Arena *arena, const Creds *env, const size_t response_data_buffer_size) {
    CURL *handle = curl_easy_init();

    Arena *curl_response = arena_alloc(arena, sizeof(Arena));
    *curl_response = arena_create(response_data_buffer_size, 1);

    const String userpwd = nts_create_formatted(arena, "%s:%s", env->access_key_id, env->secret_access_key);
    const String session_token_header = nts_create_formatted(arena, "x-amz-security-token: %s", env->session_token);
    return (HttpClient){handle, curl_response, userpwd.items, session_token_header.items};
}

static int perform_http(const HttpClient *client, struct curl_slist *headers) {
    if (headers) curl_easy_setopt(client->handle, CURLOPT_HTTPHEADER, headers);
    const CURLcode curl_code = curl_easy_perform(client->handle);

    curl_slist_free_all(headers);

    CHECK(curl_code != CURLE_OK, return 999, "curl failed with code: %d - %s", curl_code,
          curl_easy_strerror(curl_code));
    long http_code;
    curl_easy_getinfo(client->handle, CURLINFO_RESPONSE_CODE, &http_code);
    return (int)http_code;
}

#define AWS_REGION "eu-west-1"
static const char *DYNAMODB_ENDPOINT = "https://dynamodb." AWS_REGION ".amazonaws.com";
#define X_AMZ_TARGET_DYNAMODB X_AMZ_TARGET_PREFIX "DynamoDB_20120810."
static const char *DYNAMODB_GET_ITEM = X_AMZ_TARGET_DYNAMODB "GetItem";
static const char *DYNAMODB_QUERY = X_AMZ_TARGET_DYNAMODB "Query";

// ==================== DynamoDB client ====================

DDBValue ddb_string(const String string) { return (DDBValue){DDB_STRING, .string = string}; }
DDBValue ddb_cstr(const char *cstr) { return (DDBValue){DDB_STRING, .string = nts_on_cstr(cstr)}; }
DDBValue ddb_number(const double n) { return (DDBValue){DDB_NUMBER, .number = n}; }
DDBValue ddb_boolean(const bool b) { return (DDBValue){DDB_BOOLEAN, .boolean = b}; }
DDBValue ddb_null() { return (DDBValue){DDB_NULL}; }

String *ddb_get_string(const DDBItem item, const char *cstr) {
    DDBValue *val = MAP_GET(&item, cstr);
    if (!val || val->type != DDB_STRING) return NULL;
    return &val->string;
}
double *ddb_get_number(const DDBItem item, const char *cstr) {
    DDBValue *val = MAP_GET(&item, cstr);
    if (!val || val->type != DDB_NUMBER) return NULL;
    return &val->number;
}
bool *ddb_get_boolean(const DDBItem item, const char *cstr) {
    DDBValue *val = MAP_GET(&item, cstr);
    if (!val || val->type != DDB_BOOLEAN) return NULL;
    return &val->boolean;
}

JsonObject *perform_dynamodb(Arena *arena, const HttpClient *client, const char *operation, JsonObject request) {
    const JsonValue request_value = json_object(request);
    String request_json;
    const enum JsonError gen_err = json_generate(arena, &request_json, &request_value);
    CHECK(gen_err != JSON_OK, return NULL, "Failed to generate %s request JSON: %s", operation,
          json_error_get_message(gen_err));

    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, CONTENT_TYPE_JSON_HEADER);
    headers = curl_slist_append(headers, operation);

    headers = curl_set_aws_options(client, headers);

    curl_easy_setopt(client->handle, CURLOPT_URL, DYNAMODB_ENDPOINT);
    curl_easy_setopt(client->handle, CURLOPT_POSTFIELDS, request_json.items);
    curl_easy_setopt(client->handle, CURLOPT_POSTFIELDSIZE, request_json.count);

    const int http_code = perform_http(client, headers);
    const Arena response = *client->response_data;
    CHECK(http_code > 200, return NULL, "%s returned code %d: " SV_FMT, operation, http_code,
          SV_ARG(sv_on_arena(response)));

    JsonValue *root;
    String json_err_msg;
    const enum JsonError json_err =
        json_parse(arena, &root, &json_err_msg, (StringView){response.count, response.items});

    CHECK(json_err != JSON_OK, return NULL, "Failed to parse DynamoDB %s response: " SV_FMT, operation,
          SV_ARG(json_err_msg));

    CHECK(root->type != JSON_OBJECT, return NULL, "DynamoDB %s response was not a JSON object ", operation);

    return &root->object;
}

static int ddb_item_json_to_attributes(Arena *arena, JsonObject *obj, DDBAttributes *attributes) {
    CHECK(!obj, return 1, "JsonObject is null");
    *attributes = (DDBItem){0};

    for (int i = 0; i < obj->count; ++i) {
        const JsonMember att = obj->items[i];
        CHECK(att.value.type != JSON_OBJECT || att.value.object.count != 1, return 1,
              "Unexpected DDB AttributeValue JSON format");

        const JsonMember att_val = att.value.object.items[0];
        if (nts_equals(att_val.name, nts_on_cstr("S")) && att_val.value.type == JSON_STRING) {
            MAP_PUT_NTS(arena, attributes, att.name, ddb_string(att_val.value.string));
        } else if (nts_equals(att_val.name, nts_on_cstr("N")) && att_val.value.type == JSON_STRING) {
            MAP_PUT_NTS(arena, attributes, att.name, ddb_number(strtof(att_val.value.string.items, NULL)));
        } else if (nts_equals(att_val.name, nts_on_cstr("BOOL")) && att_val.value.type == JSON_BOOLEAN) {
            MAP_PUT_NTS(arena, attributes, att.name, ddb_boolean(att_val.value.boolean));
        } else if (nts_equals(att_val.name, nts_on_cstr("NULL")) && att_val.value.type == JSON_BOOLEAN) {
            MAP_PUT_NTS(arena, attributes, att.name, ddb_null());
        } else {
            LOG_ERROR("Cannot handle DDB attribute type " SV_FMT, SV_ARG(att_val.name));
            return 1;
        }
    }
    return 0;
}

static JsonValue ddb_attributes_to_json_value(Arena *arena, DDBAttributes attributes) {
    JsonObject obj = {0};
    for (int i = 0; i < attributes.count; ++i) {
        DDBAttribute att = attributes.items[i];
        JsonObject att_obj = {0};
        switch (att.value.type) {
            case DDB_STRING:
                MAP_PUT(arena, &att_obj, "S", json_string(att.value.string));
                break;
            case DDB_NUMBER: {
                // Write integers as integers. Works up to 2^53 for double exactly.
                const double n = att.value.number;
                const bool is_integer = n > -9007199254740992.0 && n < 9007199254740992.0 && n == (double)(i64)n;
                const String n_string =
                    is_integer ? nts_create_formatted(arena, "%ld", (i64)n) : nts_create_formatted(arena, "%.17g", n);
                MAP_PUT(arena, &att_obj, "N", json_string(n_string));
                break;
            }
            case DDB_BOOLEAN:
                MAP_PUT(arena, &att_obj, "BOOL", json_bool(att.value.boolean));
                break;
            case DDB_NULL:
                MAP_PUT(arena, &att_obj, "NULL", json_bool(true));
                break;
        }
        MAP_PUT_NTS(arena, &obj, att.name, json_object(att_obj));
    }
    return json_object(obj);
}

JsonValue ddb_get_item_request_to_json(Arena *arena, DDBGetItemRequest request) {
    JsonObject request_obj = {0};
    MAP_PUT(arena, &request_obj, "Key", ddb_attributes_to_json_value(arena, request.key));
    MAP_PUT(arena, &request_obj, "TableName", json_string(request.table_name));
    if (request.consistent_read.present) {
        MAP_PUT(arena, &request_obj, "ConsistentRead", json_bool(request.consistent_read.value));
    }
    if (request.expression_attribute_names.present) {
        MAP_PUT(arena, &request_obj, "ExpressionAttributeNames",
                json_value_from_string_map(arena, request.expression_attribute_names.value));
    }
    if (request.projection_expression.present) {
        MAP_PUT(arena, &request_obj, "ProjectionExpression", json_string(request.projection_expression.value));
    }
    if (request.return_consumed_capacity.present) {
        MAP_PUT(arena, &request_obj, "ReturnConsumedCapacity", json_string(request.return_consumed_capacity.value));
    }

    return json_object(request_obj);
}

int ddb_perform_get_item(Arena *arena, const HttpClient *client, const DDBGetItemRequest request, DDBItem *item) {
    *item = (DDBItem){0};

    JsonObject request_obj = {0};
    MAP_PUT(arena, &request_obj, "Key", ddb_attributes_to_json_value(arena, request.key));
    MAP_PUT(arena, &request_obj, "TableName", json_string(request.table_name));
    if (request.consistent_read.present) {
        MAP_PUT(arena, &request_obj, "ConsistentRead", json_bool(request.consistent_read.value));
    }
    if (request.expression_attribute_names.present) {
        MAP_PUT(arena, &request_obj, "ExpressionAttributeNames",
                json_value_from_string_map(arena, request.expression_attribute_names.value));
    }
    if (request.projection_expression.present) {
        MAP_PUT(arena, &request_obj, "ProjectionExpression", json_string(request.projection_expression.value));
    }
    if (request.return_consumed_capacity.present) {
        MAP_PUT(arena, &request_obj, "ReturnConsumedCapacity", json_string(request.return_consumed_capacity.value));
    }

    const JsonObject *response = perform_dynamodb(arena, client, DYNAMODB_GET_ITEM, request_obj);
    if (!response) return 1;
    return ddb_item_json_to_attributes(arena, jsonobj_get_object(response, sv_on_cstr("Item")), item);
}

int ddb_perform_query(Arena *arena, const HttpClient *client, DDBQueryRequest request, DDBQueryResponse *response) {
    *response = (DDBQueryResponse){0};

    JsonObject req_obj = {0};
    MAP_PUT(arena, &req_obj, "TableName", json_string(request.table_name));
    MAP_PUT(arena, &req_obj, "KeyConditionExpression", json_string(request.key_condition_expression));
    MAP_PUT(arena, &req_obj, "ExpressionAttributeValues",
            ddb_attributes_to_json_value(arena, request.expression_attribute_values));

    if (request.index_name.present) { MAP_PUT(arena, &req_obj, "IndexName", json_string(request.index_name.value)); }
    if (request.consistent_read.present) {
        MAP_PUT(arena, &req_obj, "ConsistentRead", json_bool(request.consistent_read.value));
    }
    if (request.exclusive_start_key.present) {
        MAP_PUT(arena, &req_obj, "ExclusiveStartKey",
                ddb_attributes_to_json_value(arena, request.exclusive_start_key.value));
    }
    if (request.expression_attribute_names.present) {
        MAP_PUT(arena, &req_obj, "ExpressionAttributeNames",
                json_value_from_string_map(arena, request.expression_attribute_names.value));
    }
    if (request.filter_expression.present) {
        MAP_PUT(arena, &req_obj, "FilterExpression", json_string(request.filter_expression.value));
    }
    if (request.limit.present) { MAP_PUT(arena, &req_obj, "Limit", json_number(request.limit.value)); }
    if (request.projection_expression.present) {
        MAP_PUT(arena, &req_obj, "ProjectionExpression", json_string(request.projection_expression.value));
    }
    if (request.return_consumed_capacity.present) {
        MAP_PUT(arena, &req_obj, "ReturnConsumedCapacity", json_string(request.return_consumed_capacity.value));
    }
    if (request.scan_index_forward.present) {
        MAP_PUT(arena, &req_obj, "ScanIndexForward", json_bool(request.scan_index_forward.value));
    }
    if (request.select.present) { MAP_PUT(arena, &req_obj, "Select", json_string(request.select.value)); }

    const JsonObject *result = perform_dynamodb(arena, client, DYNAMODB_QUERY, req_obj);
    if (!result) return 1;

    const JsonValue *count = jsonobj_get(result, sv_on_cstr("Count"));
    CHECK(!count || count->type != JSON_NUMBER, return 1, "Missing or invalid Count");

    response->count = (size_t)count->number;

    const JsonValue *scanned_count = jsonobj_get(result, sv_on_cstr("ScannedCount"));
    CHECK(!scanned_count || scanned_count->type != JSON_NUMBER, return 1, "Missing or invalid ScannedCount");
    response->scanned_count = (size_t)scanned_count->number;

    const JsonValue *items = jsonobj_get(result, sv_on_cstr("Items"));
    CHECK(!items || items->type != JSON_ARRAY, return 1, "Missing or invalid Items");

    if (response->count > 0) {
        for (int i = 0; i < items->array.count; ++i) {
            JsonValue v = items->array.items[i];
            DDBItem item;
            CHECK(v.type != JSON_OBJECT || ddb_item_json_to_attributes(arena, &v.object, &item) != 0, return 1,
                  "Invalid item");
            DA_APPEND(arena, &response->items, item);
        }
    }

    JsonValue *last_key = jsonobj_get(result, sv_on_cstr("LastEvaluatedKey"));
    if (last_key) {
        CHECK(last_key->type != JSON_OBJECT ||
                  ddb_item_json_to_attributes(arena, &last_key->object, &response->last_evaluated_key) != 0,
              return 1, "Invalid LastEvaluatedKey");
    }
    return 0;
}

// ==================== S3 client ====================

int s3_put_object(Arena *arena, const HttpClient *client, const S3PutObjectRequest request) {
    struct curl_slist *headers = NULL;
    if (request.storage_class.present) {
        headers = curl_slist_append(
            headers,
            nts_create_formatted(arena, "x-amz-storage-class: " SV_FMT, SV_ARG(request.storage_class.value)).items);
    }
    headers = curl_set_s3_options(client, headers);

    const String url = nts_create_formatted(arena, "https://" SV_FMT ".s3.eu-west-1.amazonaws.com/" SV_FMT,
                                            SV_ARG(request.bucket), SV_ARG(request.key));

    curl_easy_setopt(client->handle, CURLOPT_URL, url.items);
    curl_easy_setopt(client->handle, CURLOPT_POSTFIELDS, request.data);
    curl_easy_setopt(client->handle, CURLOPT_POSTFIELDSIZE, request.data_size);
    curl_easy_setopt(client->handle, CURLOPT_CUSTOMREQUEST, "PUT");

    const int http_code = perform_http(client, headers);
    const Arena response = *client->response_data;
    CHECK(http_code > 200, return 1, "PutObject returned code %d: " SV_FMT, http_code, SV_ARG(sv_on_arena(response)));
    return 0;
}

int s3_get_object(Arena *arena, const HttpClient *client, const String bucket, const String key) {
    struct curl_slist *headers = curl_set_s3_options(client, NULL);

    const String url = nts_create_formatted(arena, "https://" SV_FMT ".s3.eu-west-1.amazonaws.com/" SV_FMT,
                                            SV_ARG(bucket), SV_ARG(key));

    curl_easy_setopt(client->handle, CURLOPT_URL, url.items);

    const int http_code = perform_http(client, headers);
    const Arena response = *client->response_data;
    if (http_code == 404) {
        LOG_WARN("GetObject returned code %d: " SV_FMT, http_code, SV_ARG(sv_on_arena(response)));
        return http_code;
    }
    CHECK(http_code != 200, return http_code, "GetObject returned code %d: " SV_FMT, http_code,
          SV_ARG(sv_on_arena(response)));
    return 0;
}

#endif  // LAMBDA_RUNTIME_IMPLEMENTATION

// Baseline memory use seems to be about 25 MiB
#define LAMBDA_BASELINE_MEMORY_USE (26 * 1024 * 1024)

#ifdef LAMBDA_RUNTIME_MAIN

#ifndef LAMBDA_GLOBAL_ARENA_CAPACITY
// Default 1 MiB as often not used, can be increased if needed for caching between invocations etc.
#define LAMBDA_GLOBAL_ARENA_CAPACITY (1 * 1024 * 1024)
#endif  // LAMBDA_GLOBAL_ARENA_CAPACITY

#ifndef LAMBDA_INVOCATION_ARENA_CAPACITY
// Default 64 MiB
#define LAMBDA_INVOCATION_ARENA_CAPACITY (64 * 1024 * 1024)
#endif  // LAMBDA_INVOCATION_ARENA_CAPACITY

#ifndef LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE
// Default 8 MiB
#define LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE (8 * 1024 * 1024)
#endif  // LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE

// Returns true if the invocation succeeded, false if it failed.
// result.ok can still fail on JSON serialization error.
static bool create_response_data(Arena *arena, LambdaResponse result, String *response_data, int pretty) {
    JsonValue response_json;
    if (result.ok) {
        response_json = result.value;
    } else {
        JsonObject error_object = {0};
        MAP_PUT(arena, &error_object, "errorType", json_string(result.error_type));
        MAP_PUT(arena, &error_object, "errorMessage", json_string(result.error_message));
        response_json = json_object(error_object);
    }

    const enum JsonError generate_error = json_generate_pretty(arena, response_data, &response_json, pretty);
    if (generate_error != JSON_OK) {
        LOG_ERROR("Failed to serialize Lambda response to JSON: %s", json_error_get_message(generate_error));
        *response_data =
            nts_on_cstr(JSON_STR({"errorType" : "InternalServerError", "errorMessage" : "Internal Server Error"}));
        return false;
    }
    return result.ok;
}

static void send_lambda_response(Arena *arena, const HttpClient client, const char *lambda_runtime_endpoint,
                                 const String request_id, const String invocation_id, LambdaResponse result) {
    String response_data;
    const bool ok = create_response_data(arena, result, &response_data, 0);

    curl_set_default_options(&client);

    const String response_url =
        nts_create_formatted(arena, "http://%s/2018-06-01/runtime/invocation/" SV_FMT "/%s", lambda_runtime_endpoint,
                             SV_ARG(request_id), ok ? "response" : "error");
    curl_easy_setopt(client.handle, CURLOPT_URL, response_url.items);

    const String invocation_id_header =
        nts_create_formatted(arena, "%s: " SV_FMT, INVOCATION_ID_HEADER_NAME, SV_ARG(invocation_id));

    LOG_INFO("Response data: " SV_FMT, SV_ARG(response_data));
    curl_easy_setopt(client.handle, CURLOPT_POSTFIELDS, response_data.items);

    const int response_api_code = perform_http(&client, curl_slist_append(NULL, invocation_id_header.items));

    if (response_api_code >= 400) {
        FATAL_ERROR("Failed to post response with code %d: " SV_FMT, response_api_code,
                    SV_ARG(sv_on_arena(*client.response_data)));
    }
}

int main(int argc, char *argv[]) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const Creds env = load_creds();

    Arena global_arena = arena_create(LAMBDA_GLOBAL_ARENA_CAPACITY, 8);
    Arena invocation_arena = arena_create(LAMBDA_INVOCATION_ARENA_CAPACITY, 8);
    const HttpClient client = init_http_client(&global_arena, &env, LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE);

    // If running locally
    if (!getenv("_HANDLER")) {
        if (!argv[1]) FATAL_ERROR("Input path not specified");

        FILE *file = fopen(argv[1], "rb");
        if (!file) {
            perror("fopen");
            return 1;
        }

        char buffer[1 * 1024 * 1024];
        const size_t ret = fread(buffer, 1, sizeof(buffer), file);
        if (ferror(file)) {
            perror("fread");
            return 1;
        }

        const StringView event_data_sv = {ret, buffer};

        JsonValue *event_data;
        String error_message;
        const enum JsonError json_error = json_parse(&invocation_arena, &event_data, &error_message, event_data_sv);

        if (json_error != JSON_OK) FATAL_ERROR("Failed to parse Lambda event data: " SV_FMT, SV_ARG(error_message));

        const LambdaResponse result = handler(&global_arena, &invocation_arena, &client, event_data);

        String response_data;
        create_response_data(&invocation_arena, result, &response_data, 4);
        LOG_INFO(SV_FMT, SV_ARG(response_data));
        return 0;
    }

    const char *lambda_runtime_endpoint = get_env_or_fatal("AWS_LAMBDA_RUNTIME_API");
    const String next_api_url =
        nts_create_formatted(&global_arena, "http://%s/2018-06-01/runtime/invocation/next", lambda_runtime_endpoint);

    while (1) {
        arena_clear(&invocation_arena);

        curl_set_default_options(&client);

        curl_easy_setopt(client.handle, CURLOPT_URL, next_api_url.items);

        const int next_api_code = perform_http(&client, NULL);

        if (next_api_code >= 400) FATAL_ERROR("Failed to get next invocation with code %d", next_api_code);

        const String request_id =
            cstr_copy_to_arena(&invocation_arena, get_response_header(&client, REQUEST_ID_HEADER_NAME));

        const String invocation_id =
            cstr_copy_to_arena(&invocation_arena, get_response_header(&client, INVOCATION_ID_HEADER_NAME));

        const StringView event_data_sv = sv_on_arena(*client.response_data);
        LOG_INFO("Received event: " SV_FMT, SV_ARG(event_data_sv));

        JsonValue *event_data;
        String error_message;
        const enum JsonError json_error = json_parse(&invocation_arena, &event_data, &error_message, event_data_sv);

        if (json_error != JSON_OK) {
            // Lambda should only send JSON here
            FATAL_ERROR("Failed to parse Lambda event data: " SV_FMT, SV_ARG(error_message));
        }

        const LambdaResponse result = handler(&global_arena, &invocation_arena, &client, event_data);
        send_lambda_response(&invocation_arena, client, lambda_runtime_endpoint, request_id, invocation_id, result);
    }
}
#endif  // LAMBDA_RUNTIME_MAIN
#endif  // LAMBDA_RUNTIME_H
