#define DS_IMPLEMENTATION
#include "ds.h"
#define JSON_IMPLEMENTATION
#include "json.h"
#define LAMBDA_RUNTIME_IMPLEMENTATION
#define LAMBDA_RUNTIME_MAIN
#include "lambda_runtime.h"

static const char *ACCESS_DENIED_RESPONSE = JSON_STR({"statusCode" : 403, "body" : "Access denied"});
static const char *USER_MISSING_RESPONSE = JSON_STR({"statusCode" : 400, "body" : "user must be specified"});
static const char *INTERNAL_ERROR_RESPONSE = JSON_STR({"statusCode" : 500, "body" : "Internal server error"});

// ICON
// <svg xmlns="http://www.w3.org/2000/svg" width="12" height="12">
//     <text x="0" y="10" font-size="12">気</text>
// </svg>

// clang-format off
static const char *BASE_HTML =
"<!DOCTYPE html>\n"
"<html>\n"
"<head>\n"
"   <title>kuukiを読む</title>\n"
"   <link rel=\"icon\" href=\"data:image/svg+xml;base64,PHN2ZyB4bWxucz0iaHR0cDovL3d3dy53My5vcmcvMjAwMC9zdmciIHdpZHRoPSIxMiIgaGVpZ2h0PSIxMiI+PHRleHQgeD0iMCIgeT0iMTAiIGZvbnQtc2l6ZT0iMTIiPuawlzwvdGV4dD48L3N2Zz4K\"/>\n"
"   <style>\n"
"       html, body, form, fieldset, table, tr, td, img {\n"
"           font: 100%%/150%% calibri,helvetica,sans-serif;\n"
"       }\n"
"       table {\n"
"           border:1px solid #b3adad;\n"
"           border-collapse:collapse;\n"
"           padding:5px;\n"
"       }\n"
"       table th {\n"
"           border:1px solid #b3adad;\n"
"           padding:5px;\n"
"           background: #f0f0f0;\n"
"           color: #313030;\n"
"         }\n"
"       table td {\n"
"           border:1px solid #b3adad;\n"
"           text-align:center;\n"
"           padding:5px;\n"
"           background: #ffffff;\n"
"           color: #313030;\n"
"         }\n"
"   </style>\n"
"</head>\n"
"<body>\n"
SV_FMT
"</body>\n"
"</html>\n";
// clang-format on

typedef struct {
    StringView device_id;
    StringView location;
} Device;

typedef struct {
    Device *items;
    size_t count;
    size_t capacity;
} Devices;

int get_devices_by_user(Arena *arena, const HttpClient *client, Devices *devices, const char *user_id) {
    const String input = nts_create_formatted(arena, JSON_STR({
                                                  "TableName" : "UserDevice",
                                                  "IndexName" : "by_user",
                                                  "KeyConditionExpression" : "user_id = :pk",
                                                  "ExpressionAttributeValues" : {":pk" : {"S" : "%s"}}
                                              }),
                                              user_id);

    const JsonObject *query_response = perform_dynamodb(arena, client, DYNAMODB_QUERY, input.chars);
    if (!query_response) {
        LOG_ERROR("DynamoDB Query failed");
        return 1;
    }

    const JsonArray *items = jsonobj_get_array_s(query_response, "Items");
    if (!items) {
        LOG_ERROR("DynamoDB Query missing Items");
        return 1;
    }

    for (int i = 0; i < items->count; ++i) {
        const JsonObject *device_obj = jsonarr_get_object(items, i);
        const String *device_id = jsonobj_get_string_s(jsonobj_get_object_s(device_obj, "PK"), "S");
        if (!device_id) {
            LOG_ERROR("Item missing PK.S");
            return 1;
        }

        StringView device_id_sv = sv_on_nts(*device_id);
        sv_chop_left(&device_id_sv, 7);

        if (device_id_sv.length < 1) {
            LOG_ERROR("invalid device_id, PK: " SV_FMT, SV_ARG((*device_id)));
            return 1;
        }

        const String *location = jsonobj_get_string_s(jsonobj_get_object_s(device_obj, "location"), "S");
        if (!location) {
            LOG_ERROR("no location found for device: " SV_FMT, SV_ARG(device_id_sv));
            return 1;
        }

        const Device device = {device_id_sv, sv_on_nts(*location)};
        DA_APPEND(arena, devices, device);
    }

    return 0;
}

typedef struct {
    float humidity;
    float temperature;
    u64 timestamp_ms;
    StringView location;
} Measurement;

typedef struct {
    Measurement *items;
    size_t count;
    size_t capacity;
} Measurements;

int get_latest_measurement(Arena *arena, const HttpClient *client, Measurement *measurement,
                           const StringView device_id) {
    const String input = nts_create_formatted(arena, JSON_STR({
                                                  "TableName" : "MeasurementsTable",
                                                  "Limit" : 1,
                                                  "KeyConditionExpression" : "device_id = :d",
                                                  "ExpressionAttributeValues" : {":d" : {"S" : "%.*s"}},
                                                  "ScanIndexForward" : false
                                              }),
                                              SV_ARG(device_id));

    const JsonObject *query_response = perform_dynamodb(arena, client, DYNAMODB_QUERY, input.chars);
    if (!query_response) {
        LOG_ERROR("DynamoDB Query failed");
        return 1;
    }

    const JsonArray *items = jsonobj_get_array_s(query_response, "Items");
    const JsonObject *item = jsonarr_get_object(items, 0);
    if (!item) {
        LOG_WARN("Found no data for device_id: " SV_FMT, SV_ARG(device_id));
        return -1;
    }

    const String *humidity = jsonobj_get_string_s(jsonobj_get_object_s(item, "humidity"), "N");
    const String *temperature = jsonobj_get_string_s(jsonobj_get_object_s(item, "temperature"), "N");
    const String *timestamp = jsonobj_get_string_s(jsonobj_get_object_s(item, "time"), "N");

    if (!humidity || !temperature || !timestamp) {
        LOG_WARN("Found no data for device_id: " SV_FMT, SV_ARG(device_id));
        return -1;
    }

    measurement->humidity = strtof(humidity->chars, NULL);
    measurement->temperature = strtof(temperature->chars, NULL);
    measurement->timestamp_ms = strtol(timestamp->chars, NULL, 10);
    return 0;
}

int render_html(Arena *arena, const Measurements measurements, String *html) {
    StringBuilder sb = sb_create_and_borrow_arena(arena);
    sb_append_cstr(&sb, "<h1 align=\"center\">Reading the air...</h1>\n");
    sb_append_cstr(&sb, "<table align=\"center\">\n");
    {
        sb_append_cstr(&sb,
                       "<thead>\n"
                       "<tr>\n"
                       "    <th>Location</th>\n"
                       "    <th>Temperature °C</th>\n"
                       "    <th>Humidity %</th>\n"
                       "    <th>Time</th>\n"
                       "</tr>\n"
                       "</thead>\n");

        sb_append_cstr(&sb, "<tbody>\n");
        {
            for (int i = 0; i < measurements.count; ++i) {
                const Measurement m = measurements.items[i];

                sb_append_formatted(&sb,
                                    "<tr>\n"
                                    "	<td>" SV_FMT
                                    "</td>\n"
                                    "	<td>%.1f</td>\n"
                                    "	<td>%.0f</td>\n"
                                    "	<td>",
                                    SV_ARG(m.location), m.temperature, m.humidity);

                time_t seconds = (time_t)(m.timestamp_ms / 1000);

                const struct tm *tm = localtime(&seconds);
                if (!tm) {
                    LOG_ERROR("localtime() failed");
                    return 1;
                }

                sb_append_strftime(&sb, "%Y-%m-%d, %H:%M:%S", tm);
                sb_append_cstr(&sb,
                               "</td>\n"
                               "</tr>\n");
            }
        }
        sb_append_cstr(&sb, "</tbody>\n");
    }
    sb_append_cstr(&sb, "</table>\n");
    const String body = sb_complete_as_nts_and_release_arena(&sb);

    *html = nts_create_formatted(arena, BASE_HTML, SV_ARG(body));
    return 0;
}

bool cold_start = true;

String handler(Arena *global_arena, Arena *arena, const HttpClient *client, const JsonValue *event) {
    if (cold_start) {
        setenv("TZ", "Europe/London", 1);
        tzset();
        cold_start = false;
    }

    const JsonObject *query_string_params = jsonobj_get_object_s(&event->object, "queryStringParameters");
    const String *api_key = jsonobj_get_string_s(query_string_params, "api_key");

    if (!api_key || !nts_equals(*api_key, nts_on_cstr(get_env_or_fatal("API_KEY")))) {
        return cstr_copy_to_arena(arena, ACCESS_DENIED_RESPONSE);
    }

    const String *user_id = jsonobj_get_string_s(query_string_params, "user");
    if (!user_id || user_id->length < 1) return cstr_copy_to_arena(arena, USER_MISSING_RESPONSE);

    Devices devices = {0};
    if (get_devices_by_user(arena, client, &devices, user_id->chars) != 0) {
        return cstr_copy_to_arena(arena, INTERNAL_ERROR_RESPONSE);
    }

    Measurements measurements = {0};
    for (int i = 0; i < devices.count; ++i) {
        Measurement measurement;
        const Device device = devices.items[i];
        const int err = get_latest_measurement(arena, client, &measurement, device.device_id);
        if (err == 0) {
            measurement.location = device.location;
            DA_APPEND(arena, &measurements, measurement);
        } else if (err != -1) {
            return cstr_copy_to_arena(arena, INTERNAL_ERROR_RESPONSE);
        }
    }

    String html;
    if (render_html(arena, measurements, &html)) return cstr_copy_to_arena(arena, INTERNAL_ERROR_RESPONSE);

    JsonObject response_object = {0};
    jsonobj_add(arena, &response_object, "statusCode", json_number(200));
    jsonobj_add(arena, &response_object, "body", json_string(html));

    JsonObject headers_object = {0};
    jsonobj_add_string(arena, &headers_object, "Content-Type", "text/html;charset=utf-8");
    jsonobj_add(arena, &response_object, "headers", json_object(headers_object));

    const JsonValue response_json = json_object(response_object);

    StringBuilder sb_response = sb_create_and_borrow_arena(arena);
    json_generate_pretty(&sb_response, &response_json, 4);
    const String response = sb_complete_as_nts_and_release_arena(&sb_response);
    return response;
}
