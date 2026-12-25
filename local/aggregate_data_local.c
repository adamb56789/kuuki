#define DS_IMPLEMENTATION
#include "../ds.h"
#define JSON_IMPLEMENTATION
#include "../json.h"

#define LAMBDA_RUN_LOCAL
#include "../aggregate_data.c"

int main(int argc, char *argv[]) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const Creds env = load_creds();

    Arena global_arena = arena_create(1 * 1024 * 1024, 8);
    Arena invocation_arena = arena_create(64 * 1024 * 1024, 8);
    const HttpClient http_client = init_http_client(&global_arena, &env, 8 * 1024 * 1024);

    const char *input = JSON_STR({"frequency" : "yearly", "scheduledTime": "2027-01-01T12:00:00Z"});
    JsonValue *event;
    json_parse(&invocation_arena, &event, NULL, sv_on_cstr(input));

    const LambdaResponse response = handler(&global_arena, &invocation_arena, &http_client, event);

    String str;
    if (response.ok) {
        json_generate_pretty(&invocation_arena, &str, &response.value, 4);
    } else {
        str = response.error_message;
    }
    LOG_INFO("Lambda response: "SV_FMT, SV_ARG(str));
}
