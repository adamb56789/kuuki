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
JsonObject *perform_dynamodb(Arena *arena, const HttpClient *client, const char *operation, char *input);
String handler(Arena *global_arena, Arena *arena, const HttpClient *client, const JsonValue *event);

#ifdef LAMBDA_RUNTIME_IMPLEMENTATION

static const char *REQUEST_ID_HEADER_NAME = "Lambda-Runtime-Aws-Request-Id";
static const char *INVOCATION_ID_HEADER_NAME = "Lambda-Runtime-Invocation-Id";

static const char *CONTENT_TYPE_JSON_HEADER = "Content-Type: application/x-amz-json-1.0";

#define AWS_REGION "eu-west-1"
static const char *DYNAMODB_ENDPOINT = "https://dynamodb." AWS_REGION ".amazonaws.com";

#define X_AMZ_TARGET_PREFIX "X-Amz-Target: "
#define X_AMZ_TARGET_DYNAMODB X_AMZ_TARGET_PREFIX "DynamoDB_20120810."
static const char *DYNAMODB_QUERY = X_AMZ_TARGET_DYNAMODB "Query";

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
        LOG_ERROR("curl failed with code: %d - %s", curl_code, curl_easy_strerror(curl_code));
        return 999;
    }
    long http_code;
    curl_easy_getinfo(client->handle, CURLINFO_RESPONSE_CODE, &http_code);
    return (int)http_code;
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
        LOG_ERROR("DynamoDB %s returned code %d: %.*s", operation, http_code, (int)response.length, response.data);
        return NULL;
    }

    JsonValue *root;
    String json_err_msg;
    const enum JsonError json_err =
        json_parse(arena, &root, &json_err_msg, (StringView){response.length, response.data});

    if (json_err != JSON_OK) {
        LOG_ERROR("Failed to parse DynamoDB %s response: " SV_FMT, operation, SV_ARG(json_err_msg));
        return NULL;
    }

    if (root->type != JSON_OBJECT) {
        LOG_ERROR("DynamoDB %s response was not a JSON object ", operation);
        return NULL;
    }

    return &root->object;
}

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
