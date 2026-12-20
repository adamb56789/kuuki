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
    String device_id;
    String location;
} Device;

typedef struct {
    Device *items;
    size_t count;
    size_t capacity;
} Devices;

int get_devices_by_user(Arena *arena, const HttpClient *client, Devices *devices, const char *user_id) {
    DDBAttributes expression_attribute_values = {0};
    MAP_PUT(arena, &expression_attribute_values, ":pk", ddb_cstr(user_id));
    DDBQueryRequest request = {
        .table_name = nts_on_cstr("UserDevice"),
        .key_condition_expression = nts_on_cstr("user_id = :pk"),
        .expression_attribute_values = expression_attribute_values,
        .index_name = OPTIONAL(nts_on_cstr("by_user")),
    };
    DDBQueryResponse response;
    if (ddb_perform_query(arena, client, request, &response) != 0) ERROR_RET(1, "DDB Query failed");

    for (int i = 0; i < response.items.count; ++i) {
        DDBItem item = response.items.items[i];

        String *pk = ddb_get_string(item, "PK");
        if (!pk) ERROR_RET(1, "Device item missing PK");
        String device_id = *pk;
        nts_chop_left(&device_id, 7);

        if (device_id.length < 1) {
            LOG_ERROR("invalid device_id, PK: " SV_FMT, SV_ARG((*pk)));
            return 1;
        }

        const String *location = ddb_get_string(item, "location");
        if (!location) { ERROR_RET(1, "Missing location for device: " SV_FMT, SV_ARG(device_id)); }

        const Device device = {device_id, *location};
        DA_APPEND(arena, devices, device);
    }

    return 0;
}

typedef struct {
    double humidity;
    double temperature;
    u64 timestamp_ms;
    String location;
} Measurement;

typedef struct {
    Measurement *items;
    size_t count;
    size_t capacity;
} Measurements;

int get_latest_measurement(Arena *arena, const HttpClient *client, Measurement *measurement, const String device_id) {
    DDBAttributes expression_attribute_values = {0};
    MAP_PUT(arena, &expression_attribute_values, ":d", ddb_string(device_id));
    DDBQueryRequest request = {
        .table_name = nts_on_cstr("MeasurementsTable"),
        .key_condition_expression = nts_on_cstr("device_id = :d"),
        .expression_attribute_values = expression_attribute_values,
        .limit = OPTIONAL(1),
        .scan_index_forward = OPTIONAL(false),
    };
    DDBQueryResponse response;
    if (ddb_perform_query(arena, client, request, &response) != 0) ERROR_RET(1, "DDB Query failed");

    if (response.items.count != 1) {
        LOG_WARN("Found no data for device_id: " SV_FMT, SV_ARG(device_id));
        return -1;
    }

    DDBItem item = response.items.items[0];

    const double *humidity = ddb_get_number(item, "humidity");
    const double *temperature = ddb_get_number(item, "temperature");
    const double *timestamp = ddb_get_number(item, "time");

    if (!humidity || !temperature || !timestamp) {
        LOG_WARN("Missing data for device_id: " SV_FMT, SV_ARG(device_id));
        return -1;
    }

    measurement->humidity = *humidity;
    measurement->temperature = *temperature;
    measurement->timestamp_ms = (u64)*timestamp;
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
    MAP_PUT(arena, &response_object, "statusCode", json_number(200));
    MAP_PUT(arena, &response_object, "body", json_string(html));

    JsonObject headers_object = {0};
    jsonobj_add_string(arena, &headers_object, "Content-Type", "text/html;charset=utf-8");
    MAP_PUT(arena, &response_object, "headers", json_object(headers_object));

    JsonValue response_json = json_object(response_object);

    StringBuilder sb_response = sb_create_and_borrow_arena(arena);
    json_generate_pretty(&sb_response, &response_json, 4);
    const String response = sb_complete_as_nts_and_release_arena(&sb_response);
    return response;
}
