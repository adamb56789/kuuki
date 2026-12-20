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

#define ERROR_RET(return_val, fmt, ...) \
    do {                                \
        LOG_ERROR(fmt, ##__VA_ARGS__);  \
        return return_val;              \
    } while (0)

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} CurlResponse;

typedef struct {
    CURL *handle;
    CurlResponse *response_data;
    char *userpwd;               // AWS_ACCESS_KEY_ID:AWS_SECRET_ACCESS_KEY
    char *session_token_header;  // x-amz-security-token: AWS_SESSION_TOKEN
} HttpClient;

const char *get_env_or_fatal(const char *name);
// Returns null on failure
String handler(Arena *global_arena, Arena *arena, const HttpClient *client, const JsonValue *event);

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

JsonObject *perform_dynamodb(Arena *arena, const HttpClient *client, const char *operation, char *input);
int ddb_perform_get_item(Arena *arena, const HttpClient *client, DDBGetItemRequest request, DDBItem *item);
int ddb_perform_query(Arena *arena, const HttpClient *client, DDBQueryRequest request, DDBQueryResponse *response);

// TODO Scan, PutItem, UpdateItem, DeleteItem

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
    CurlResponse *resp = userdata;

    const size_t bytes = size * nmemb;

    const size_t new_length = resp->length + bytes;
    if (new_length > resp->capacity) {
        LOG_ERROR("Response size %zu exceeded buffer capacity of %zu", new_length, resp->capacity);
        // Fill the buffer with what we can to aid with debugging
        memcpy(resp->data + resp->length, ptr, resp->capacity - resp->length);
        resp->length = resp->capacity;
        return CURL_WRITEFUNC_ERROR;
    }

    memcpy(resp->data + resp->length, ptr, bytes);
    resp->length += bytes;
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

    client->response_data->length = 0;  // Reset response buffer

#ifdef CURL_DEBUG
    curl_easy_setopt(client->handle, CURLOPT_VERBOSE, 1L);
    curl_easy_setopt(client->handle, CURLOPT_DEBUGFUNCTION, curl_print_debug_callback);
#endif
}

static void curl_set_aws_options(const HttpClient *client, struct curl_slist *headers) {
    curl_set_default_options(client);

    curl_easy_setopt(client->handle, CURLOPT_AWS_SIGV4, "aws:amz");
    curl_easy_setopt(client->handle, CURLOPT_USERPWD, client->userpwd);

    headers = curl_slist_append(headers, client->session_token_header);
    curl_easy_setopt(client->handle, CURLOPT_HTTPHEADER, headers);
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

    CurlResponse *curl_response = arena_alloc(arena, sizeof(*curl_response));
    void *response_data = arena_alloc(arena, response_data_buffer_size);
    *curl_response = (CurlResponse){response_data, 0, response_data_buffer_size};

    const String userpwd = nts_create_formatted(arena, "%s:%s", env->access_key_id, env->secret_access_key);
    const String session_token_header = nts_create_formatted(arena, "x-amz-security-token: %s", env->session_token);
    return (HttpClient){handle, curl_response, userpwd.chars, session_token_header.chars};
}

static int perform_http(const HttpClient *client, struct curl_slist *headers) {
    const CURLcode curl_code = curl_easy_perform(client->handle);

    curl_slist_free_all(headers);

    if (curl_code != CURLE_OK) {
        ERROR_RET(999, "curl failed with code: %d - %s", curl_code, curl_easy_strerror(curl_code));
    }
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

JsonObject *perform_dynamodb(Arena *arena, const HttpClient *client, const char *operation, char *input) {
    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, CONTENT_TYPE_JSON_HEADER);
    headers = curl_slist_append(headers, operation);

    curl_set_aws_options(client, headers);

    curl_easy_setopt(client->handle, CURLOPT_URL, DYNAMODB_ENDPOINT);
    curl_easy_setopt(client->handle, CURLOPT_POSTFIELDS, input);

    const int http_code = perform_http(client, headers);
    const CurlResponse response = *client->response_data;
    if (http_code > 200) {
        ERROR_RET(NULL, "DynamoDB %s returned code %d: %.*s", operation, http_code, (int)response.length,
                  response.data);
    }

    JsonValue *root;
    String json_err_msg;
    const enum JsonError json_err =
        json_parse(arena, &root, &json_err_msg, (StringView){response.length, response.data});

    if (json_err != JSON_OK) {
        ERROR_RET(NULL, "Failed to parse DynamoDB %s response: " SV_FMT, operation, SV_ARG(json_err_msg));
    }

    if (root->type != JSON_OBJECT) ERROR_RET(NULL, "DynamoDB %s response was not a JSON object ", operation);

    return &root->object;
}

static int ddb_item_json_to_attributes(Arena *arena, JsonObject *obj, DDBAttributes *attributes) {
    if (!obj) ERROR_RET(1, "JsonObject is null");
    *attributes = (DDBItem){0};

    for (int i = 0; i < obj->count; ++i) {
        const JsonMember att = obj->items[i];
        if (att.value.type != JSON_OBJECT || att.value.object.count != 1) {
            ERROR_RET(1, "Unexpected DDB AttributeValue JSON format");
        }

        const JsonMember att_val = att.value.object.items[0];
        if (nts_equals(att_val.name, nts_on_cstr("S")) && att_val.value.type == JSON_STRING) {
            MAP_PUT_NTS(arena, attributes, att.name, ddb_string(att_val.value.string));
        } else if (nts_equals(att_val.name, nts_on_cstr("N")) && att_val.value.type == JSON_STRING) {
            MAP_PUT_NTS(arena, attributes, att.name, ddb_number(strtof(att_val.value.string.chars, NULL)));
        } else if (nts_equals(att_val.name, nts_on_cstr("BOOL")) && att_val.value.type == JSON_BOOLEAN) {
            MAP_PUT_NTS(arena, attributes, att.name, ddb_boolean(att_val.value.boolean));
        } else if (nts_equals(att_val.name, nts_on_cstr("NULL")) && att_val.value.type == JSON_BOOLEAN) {
            MAP_PUT_NTS(arena, attributes, att.name, ddb_null());
        } else {
            ERROR_RET(1, "Cannot handle DDB attribute type " SV_FMT, SV_ARG(att_val.name));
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
            case DDB_NUMBER:
                MAP_PUT(arena, &att_obj, "N", json_string(nts_create_formatted(arena, "%f", att.value.number)));
                break;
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

    JsonValue request_json_value = json_object(request_obj);

    StringBuilder sb = sb_create_and_borrow_arena(arena);
    json_generate_pretty(&sb, &request_json_value, 4);
    const String request_json = sb_complete_as_nts_and_release_arena(&sb);
    LOG_INFO(SV_FMT, SV_ARG(request_json));

    const JsonObject *response = perform_dynamodb(arena, client, DYNAMODB_GET_ITEM, request_json.chars);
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

    JsonValue request_json_value = json_object(req_obj);

    StringBuilder sb = sb_create_and_borrow_arena(arena);
    json_generate_pretty(&sb, &request_json_value, 4);

    const String request_json = sb_complete_as_nts_and_release_arena(&sb);

    const JsonObject *result = perform_dynamodb(arena, client, DYNAMODB_QUERY, request_json.chars);
    if (!result) return 1;

    const JsonValue *count = jsonobj_get(result, sv_on_cstr("Count"));
    if (!count || count->type != JSON_NUMBER) ERROR_RET(1, "Missing or invalid Count");

    response->count = (size_t)count->number;

    const JsonValue *scanned_count = jsonobj_get(result, sv_on_cstr("ScannedCount"));
    if (!scanned_count || scanned_count->type != JSON_NUMBER) ERROR_RET(1, "Missing or invalid ScannedCount");
    response->scanned_count = (size_t)scanned_count->number;

    const JsonValue *items = jsonobj_get(result, sv_on_cstr("Items"));
    if (!items || items->type != JSON_ARRAY) ERROR_RET(1, "Missing or invalid Items");
    response->count = items->array.count;

    if (response->count > 0) {
        for (int i = 0; i < items->array.count; ++i) {
            JsonValue v = items->array.items[i];
            DDBItem item;
            if (v.type != JSON_OBJECT || ddb_item_json_to_attributes(arena, &v.object, &item) != 0) {
                ERROR_RET(1, "Invalid item");
            }
            DA_APPEND(arena, &response->items, item);
        }
    }

    JsonValue *last_key = jsonobj_get(result, sv_on_cstr("LastEvaluatedKey"));
    if (last_key) {
        if (last_key->type != JSON_OBJECT ||
            ddb_item_json_to_attributes(arena, &last_key->object, &response->last_evaluated_key) != 0) {
            ERROR_RET(1, "Invalid LastEvaluatedKey");
        }
    }
    return 0;
}

#endif  // LAMBDA_RUNTIME_IMPLEMENTATION

#ifdef LAMBDA_RUNTIME_MAIN

#ifndef LAMBDA_GLOBAL_ARENA_CAPACITY
// Default 32 MiB
#define LAMBDA_GLOBAL_ARENA_CAPACITY 32 * 1024 * 1024
#endif  // LAMBDA_GLOBAL_ARENA_CAPACITY

#ifndef LAMBDA_INVOCATION_ARENA_CAPACITY
// Default 32 MiB
#define LAMBDA_INVOCATION_ARENA_CAPACITY 32 * 1024 * 1024
#endif  // LAMBDA_INVOCATION_ARENA_CAPACITY

#ifndef LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE
// Default 8 MiB
#define LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE 8 * 1024 * 1024
#endif  // LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE

static void send_lambda_response(Arena *arena, const HttpClient client, const char *lambda_runtime_endpoint,
                                 const String request_id, const String invocation_id, const String response_data) {
    curl_set_default_options(&client);
    curl_easy_setopt(client.handle, CURLOPT_POSTFIELDS, response_data.chars);

    const String response_url =
        nts_create_formatted(arena, "http://%s/2018-06-01/runtime/invocation/" SV_FMT "/response",
                             lambda_runtime_endpoint, SV_ARG(request_id));
    curl_easy_setopt(client.handle, CURLOPT_URL, response_url.chars);

    const String invocation_id_header =
        nts_create_formatted(arena, "%s: " SV_FMT, INVOCATION_ID_HEADER_NAME, SV_ARG(invocation_id));
    curl_easy_setopt(client.handle, CURLOPT_HTTPHEADER, curl_slist_append(NULL, invocation_id_header.chars));

    LOG_INFO("POST to " SV_FMT ". Response data: " SV_FMT, SV_ARG(response_url), SV_ARG(response_data));
    const int response_api_code = perform_http(&client, NULL);

    if (response_api_code >= 400) {
        FATAL_ERROR("Failed to post response with code %d: %.*s", response_api_code, (int)client.response_data->length,
                    client.response_data->data);
    }
}

int main(int argc, char *argv[]) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const Creds env = load_creds();

    Arena global_arena = arena_create(LAMBDA_GLOBAL_ARENA_CAPACITY, 8);
    Arena handler_arena = arena_create(LAMBDA_INVOCATION_ARENA_CAPACITY, 8);
    HttpClient client = init_http_client(&global_arena, &env, LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE);

    const char *lambda_runtime_endpoint = get_env_or_fatal("AWS_LAMBDA_RUNTIME_API");
    const String next_api_url =
        nts_create_formatted(&global_arena, "http://%s/2018-06-01/runtime/invocation/next", lambda_runtime_endpoint);

    while (1) {
        arena_clear(&handler_arena);

        curl_set_default_options(&client);

        curl_easy_setopt(client.handle, CURLOPT_URL, next_api_url.chars);

        LOG_INFO("GET from " SV_FMT, SV_ARG(next_api_url));
        const int next_api_code = perform_http(&client, NULL);

        if (next_api_code >= 400) FATAL_ERROR("Failed to get next invocation with code %d", next_api_code);

        const String request_id =
            cstr_copy_to_arena(&handler_arena, get_response_header(&client, REQUEST_ID_HEADER_NAME));

        const String invocation_id =
            cstr_copy_to_arena(&handler_arena, get_response_header(&client, INVOCATION_ID_HEADER_NAME));

        const StringView event_data_sv = (StringView){client.response_data->length, client.response_data->data};
        LOG_INFO("Received event: " SV_FMT, SV_ARG(event_data_sv));

        JsonValue *event_data;
        String error_message;
        const enum JsonError json_error = json_parse(&handler_arena, &event_data, &error_message, event_data_sv);

        if (json_error != JSON_OK) {
            // Lambda should only send JSON here
            FATAL_ERROR("Failed to parse Lambda event data: " SV_FMT, SV_ARG(error_message));
        }

        const String response = handler(&global_arena, &handler_arena, &client, event_data);
        send_lambda_response(&handler_arena, client, lambda_runtime_endpoint, request_id, invocation_id, response);
    }
}
#endif  // LAMBDA_RUNTIME_MAIN
#endif  // LAMBDA_RUNTIME_H
