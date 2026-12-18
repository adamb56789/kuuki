#define DS_IMPLEMENTATION
#include "../ds.h"
#define JSON_IMPLEMENTATION
#include "../json.h"
#define LAMBDA_RUNTIME_IMPLEMENTATION
#include "../lambda_runtime.h"

#include "../get_latest_data.c"

int main(int argc, char *argv[]) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const Creds env = load_creds();

    Arena global_arena = arena_create(32 * 1024 * 1024, 8);
    Arena arena = arena_create(32 * 1024 * 1024, 8);
    const HttpClient client = init_http_client(&global_arena, &env, 8 * 1024 * 1024);

    const char *input =
        JSON_STR({"rawPath" : "/", "rawQueryString" : "api_key=key", "queryStringParameters" : {"api_key" : "key"}});
    JsonValue *event;
    json_parse(&arena, &event, NULL, sv_on_cstr(input));

    const String response = handler(&global_arena, &arena, client, event);

    LOG_INFO(SV_FMT, SV_ARG(response));
}
