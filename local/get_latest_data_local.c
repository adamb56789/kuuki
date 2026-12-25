#define DS_IMPLEMENTATION
#include "../ds.h"
#define JSON_IMPLEMENTATION
#include "../json.h"
#define LAMBDA_RUNTIME_IMPLEMENTATION
#include "../lambda_runtime.h"

// Comes after lambda_runtime.h so it doesn't create its own main()
#include "../get_latest_data.c"

int main(int argc, char *argv[]) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const Creds env = load_creds();

    Arena global_arena = arena_create(32 * 1024 * 1024, 8);
    Arena invocation_arena = arena_create(32 * 1024 * 1024, 8);
    const HttpClient http_client = init_http_client(&global_arena, &env, 8 * 1024 * 1024);

    const char *input = JSON_STR({"rawPath" : "/", "queryStringParameters" : {"user" : "adam", "api_key" : "key"}});
    JsonValue *event;
    json_parse(&invocation_arena, &event, NULL, sv_on_cstr(input));

    const LambdaResponse response = handler(&global_arena, &invocation_arena, &http_client, event);

    LOG_INFO(SV_FMT, SV_ARG(*jsonobj_get_string_s(&response.value.object, "body")));
}
