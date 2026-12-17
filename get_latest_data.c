#define DS_IMPLEMENTATION
#include "ds.h"
#define JSON_IMPLEMENTATION
#include "json.h"
#define LAMBDA_RUNTIME_IMPLEMENTATION
#define LAMBDA_RUNTIME_MAIN
#include "lambda_runtime.h"

static const char *ACCESS_DENIED_RESPONSE = JSON_STR({"statusCode" : 403, "body" : "Access denied"});

// ICON
// <svg xmlns="http://www.w3.org/2000/svg" width="12" height="12">
//     <text x="0" y="10" font-size="12">気</text>
// </svg>

// clang-format off
static const char *BASE_HTML =
    "<!DOCTYPE html>"
    "<html>"
    "<head>"
    "<link rel=\"icon\" "
    "href=\"data:image/"
    "svg+xml;base64,PHN2ZyB4bWxucz0iaHR0cDovL3d3dy53My5vcmcvMjAwMC9zdmciIHdpZHRoPSIxMiIgaGVpZ2h0PSIxMiI+"
    "PHRleHQgeD0iMCIgeT0iMTAiIGZvbnQtc2l6ZT0iMTIiPuawlzwvdGV4dD48L3N2Zz4K\"/>"
    "</head>"
    "<body>"
    SV_FMT
    "</body>"
    "</html>";
// clang-format on

typedef struct {
    float humidity;
    float temperature;
    u64 timestamp_ms;
} Measurement;

int query(const HttpClient *client, Measurement *measurement) {
    char *input = JSON_STR({
        "TableName" : "MeasurementsTable",
        "Limit" : 1,
        "KeyConditionExpression" : "device_id = :d",
        "ExpressionAttributeValues" : {":d" : {"S" : "picotherm/1"}},
        "ScanIndexForward" : false
    });

    const int code = perform_dynamodb(client, DYNAMODB_QUERY, input);
    const CurlResponse response = *client->response_data;
    if (code > 200) {
        LOG_ERROR("Query returned code %d: %.*s", code, (int)response.length, response.data);
        return 1;
    }

    JsonArena json_arena = json_arena_create(2024, 1024);
    JsonValue *root;
    String json_err_msg;
    const enum JsonError json_err =
        json_parse(&json_arena, &root, &json_err_msg, (StringView){response.length, response.data});

    if (json_err != JSON_OK) {
        LOG_ERROR(SV_FMT, SV_ARG(json_err_msg));
        return 1;
    }

    const JsonObject item = json_get_array_s(&root->object, "Items")->items[0].object;
    // TODO make this lambda properly

    const String *humidity = json_get_string_s(json_get_object_s(&item, "humidity"), "N");
    const String *temperature = json_get_string_s(json_get_object_s(&item, "temperature"), "N");
    const String *timestamp = json_get_string_s(json_get_object_s(&item, "time"), "N");

    if (!humidity || !temperature || !timestamp) {
        LOG_ERROR("Found no data for device_id: picotherm/1");
        return 1;
    }

    measurement->humidity = strtof(humidity->chars, NULL);
    measurement->temperature = strtof(temperature->chars, NULL);
    measurement->timestamp_ms = strtol(timestamp->chars, NULL, 10);
    return 0;
}

String handler(Arena *arena, Arena *string_arena, const HttpClient client, const JsonValue *event) {
    const String *raw_path = json_get_string_s(&event->object, "rawPath");
    const JsonObject *query_string_params = json_get_object_s(&event->object, "queryStringParameters");
    const String *api_key = json_get_string_s(query_string_params, "api_key");

    if (!api_key || !nts_equals(*api_key, nts_on_cstr(get_env_or_fatal("API_KEY")))) {
        return cstr_copy_to_arena(string_arena, ACCESS_DENIED_RESPONSE);
    }

    Measurement measurement;
    query(&client, &measurement);
    const String measurement_string = nts_create_formatted(string_arena,
                                                           "Humidity: %.1f%%<p>"
                                                           "Temperature: %.1f °C",
                                                           measurement.humidity, measurement.temperature);

    const String html = nts_create_formatted(string_arena, BASE_HTML, SV_ARG(measurement_string));

    JsonArena json_arena = json_arena_create(64 * 1024, 64 * 1024);
    JsonObject response_object = {0};
    json_obj_add(&json_arena, &response_object, "statusCode", json_number(200));
    json_obj_add(&json_arena, &response_object, "body", json_string(html));

    JsonObject headers_object = {0};
    json_obj_add_string(&json_arena, &headers_object, "Content-Type", "text/html;charset=utf-8");
    json_obj_add(&json_arena, &response_object, "headers", json_object(headers_object));

    const JsonValue response_json = json_object(response_object);

    StringBuilder sb = sb_create_and_borrow_arena(string_arena);
    json_generate_pretty(&sb, &response_json, 4);
    const String response = sb_complete_as_nts_and_release_arena(&sb);
    json_arena_destroy(&json_arena);
    return response;
}

// TODO ability to use JsonArena with existing arenas. Since JsonArena holds subarenas by values doesn't work.